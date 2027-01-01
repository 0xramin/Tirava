#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef COBJMACROS
#define COBJMACROS
#endif
#ifndef CINTERFACE
#define CINTERFACE
#endif
#include <windows.h>

#pragma warning(push, 0)
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#pragma warning(pop)

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tirava_internal.h"

struct tirava_mf_decoder {
    IMFSourceReader *reader;
    bool co_uninit;
    bool mf_init;
    bool eof;
    bool direct_16k_mono;

    uint32_t src_rate;
    uint32_t src_channels;
    uint32_t src_bits;
    bool src_is_float;

    /* Linear resampler state (when MF returns native rate/channels) */
    bool has_prev;
    float prev_sample;
    double resample_pos;

    /* Output FIFO of 16 kHz mono float samples */
    float *buf;
    size_t buf_pos;
    size_t buf_len;
    size_t buf_cap;
};

static void set_mf_err(char *err, size_t err_len, const char *msg) {
    if (!err || err_len == 0) return;
    snprintf(err, err_len, "%s", msg ? msg : "Media Foundation error");
}

static bool mf_buf_push(tirava_mf_decoder_t *dec, const float *samples, size_t count) {
    if (count == 0) return true;
    if (dec->buf_pos > 0) {
        size_t rem = dec->buf_len - dec->buf_pos;
        if (rem > 0) {
            memmove(dec->buf, dec->buf + dec->buf_pos, rem * sizeof(float));
        }
        dec->buf_pos = 0;
        dec->buf_len = rem;
    }
    size_t needed = dec->buf_len + count;
    if (needed > dec->buf_cap) {
        size_t ncap = (dec->buf_cap > 0) ? dec->buf_cap : 16384u;
        while (ncap < needed) {
            if (ncap > (SIZE_MAX / 2u) / sizeof(float)) return false;
            ncap *= 2u;
        }
        float *nb = (float *)realloc(dec->buf, ncap * sizeof(float));
        if (!nb) return false;
        dec->buf = nb;
        dec->buf_cap = ncap;
    }
    memcpy(dec->buf + dec->buf_len, samples, count * sizeof(float));
    dec->buf_len += count;
    return true;
}

static bool mf_push_sample_bytes(tirava_mf_decoder_t *dec, const BYTE *data, DWORD cb) {
    if (!data || cb == 0) return true;
    uint32_t ch = dec->src_channels > 0 ? dec->src_channels : 1u;
    uint32_t bps = dec->src_bits > 0 ? (dec->src_bits / 8u) : 4u;
    size_t frame_bytes = (size_t)ch * (size_t)bps;
    if (frame_bytes == 0) return true;
    size_t frames = (size_t)cb / frame_bytes;
    if (frames == 0) return true;

    if (dec->direct_16k_mono && dec->src_is_float && bps == 4u && ch == 1u) {
        return mf_buf_push(dec, (const float *)data, frames);
    }

    float *mono = (float *)malloc(frames * sizeof(float));
    if (!mono) return false;

    for (size_t i = 0; i < frames; i++) {
        const BYTE *fp = data + i * frame_bytes;
        float sum = 0.0f;
        for (uint32_t c = 0; c < ch; c++) {
            float v = 0.0f;
            if (dec->src_is_float && bps == 4u) {
                memcpy(&v, fp + c * 4u, sizeof(float));
            } else if (!dec->src_is_float && bps == 2u) {
                int16_t s16 = 0;
                memcpy(&s16, fp + c * 2u, sizeof(int16_t));
                v = (float)s16 / 32768.0f;
            } else if (!dec->src_is_float && bps == 4u) {
                int32_t s32 = 0;
                memcpy(&s32, fp + c * 4u, sizeof(int32_t));
                v = (float)((double)s32 / 2147483648.0);
            }
            sum += v;
        }
        mono[i] = sum / (float)ch;
    }

    if (dec->src_rate == TIRAVA_SAMPLE_RATE || dec->src_rate == 0) {
        bool ok = mf_buf_push(dec, mono, frames);
        free(mono);
        return ok;
    }

    double step = (double)dec->src_rate / (double)TIRAVA_SAMPLE_RATE;
    size_t est_out = (size_t)((double)frames / step) + 8u;
    float *out = (float *)malloc(est_out * sizeof(float));
    if (!out) {
        free(mono);
        return false;
    }

    size_t out_n = 0;
    double pos = dec->resample_pos;
    if (!dec->has_prev) {
        dec->prev_sample = mono[0];
        dec->has_prev = true;
    }

    while (pos < (double)frames) {
        float val = 0.0f;
        if (pos < 0.0) {
            double t = pos + 1.0;
            val = (float)((1.0 - t) * (double)dec->prev_sample + t * (double)mono[0]);
        } else {
            size_t i0 = (size_t)pos;
            double frac = pos - (double)i0;
            float s0 = mono[i0];
            float s1 = (i0 + 1u < frames) ? mono[i0 + 1u] : s0;
            val = (float)((1.0 - frac) * (double)s0 + frac * (double)s1);
        }
        if (out_n < est_out) {
            out[out_n++] = val;
        }
        pos += step;
    }

    dec->prev_sample = mono[frames - 1u];
    dec->resample_pos = pos - (double)frames;
    free(mono);

    bool ok = mf_buf_push(dec, out, out_n);
    free(out);
    return ok;
}

tirava_mf_decoder_t *tirava_mf_decoder_open(const wchar_t *wpath, char *err, size_t err_len) {
    if (!wpath || !wpath[0]) {
        set_mf_err(err, err_len, "Empty media path");
        return NULL;
    }

    tirava_mf_decoder_t *dec = (tirava_mf_decoder_t *)calloc(1, sizeof(tirava_mf_decoder_t));
    if (!dec) {
        set_mf_err(err, err_len, "Out of memory allocating Media Foundation decoder");
        return NULL;
    }

    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (hr == S_OK || hr == S_FALSE) {
        dec->co_uninit = true;
    } else if (hr != RPC_E_CHANGED_MODE) {
        set_mf_err(err, err_len, "CoInitializeEx failed for Media Foundation");
        free(dec);
        return NULL;
    }

    hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(hr)) {
        set_mf_err(err, err_len, "MFStartup failed");
        if (dec->co_uninit) CoUninitialize();
        free(dec);
        return NULL;
    }
    dec->mf_init = true;

    hr = MFCreateSourceReaderFromURL(wpath, NULL, &dec->reader);
    if (FAILED(hr) || !dec->reader) {
        set_mf_err(err, err_len, "Could not open media file via Windows Media Foundation");
        tirava_mf_decoder_close(dec);
        return NULL;
    }

    (void)IMFSourceReader_SetStreamSelection(dec->reader, (DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
    hr = IMFSourceReader_SetStreamSelection(dec->reader, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);
    if (FAILED(hr)) {
        set_mf_err(err, err_len, "Media file has no playable audio stream");
        tirava_mf_decoder_close(dec);
        return NULL;
    }

    IMFMediaType *req = NULL;
    hr = MFCreateMediaType(&req);
    if (FAILED(hr) || !req) {
        set_mf_err(err, err_len, "MFCreateMediaType failed");
        tirava_mf_decoder_close(dec);
        return NULL;
    }

    (void)IMFMediaType_SetGUID(req, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
    (void)IMFMediaType_SetGUID(req, &MF_MT_SUBTYPE, &MFAudioFormat_Float);
    (void)IMFMediaType_SetUINT32(req, &MF_MT_AUDIO_NUM_CHANNELS, 1u);
    (void)IMFMediaType_SetUINT32(req, &MF_MT_AUDIO_SAMPLES_PER_SECOND, TIRAVA_SAMPLE_RATE);
    (void)IMFMediaType_SetUINT32(req, &MF_MT_AUDIO_BITS_PER_SAMPLE, 32u);
    (void)IMFMediaType_SetUINT32(req, &MF_MT_AUDIO_BLOCK_ALIGNMENT, 4u);
    (void)IMFMediaType_SetUINT32(req, &MF_MT_AUDIO_AVG_BYTES_PER_SECOND, TIRAVA_SAMPLE_RATE * 4u);

    hr = IMFSourceReader_SetCurrentMediaType(dec->reader, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, NULL, req);
    IMFMediaType_Release(req);

    if (SUCCEEDED(hr)) {
        dec->direct_16k_mono = true;
        dec->src_rate = TIRAVA_SAMPLE_RATE;
        dec->src_channels = 1u;
        dec->src_bits = 32u;
        dec->src_is_float = true;
    } else {
        /* Fallback: request float PCM at native sample rate/channels and resample in C */
        IMFMediaType *fb = NULL;
        if (FAILED(MFCreateMediaType(&fb)) || !fb) {
            set_mf_err(err, err_len, "Failed to configure Media Foundation audio type");
            tirava_mf_decoder_close(dec);
            return NULL;
        }
        (void)IMFMediaType_SetGUID(fb, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
        (void)IMFMediaType_SetGUID(fb, &MF_MT_SUBTYPE, &MFAudioFormat_Float);
        hr = IMFSourceReader_SetCurrentMediaType(dec->reader, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, NULL, fb);
        IMFMediaType_Release(fb);
        if (FAILED(hr)) {
            set_mf_err(err, err_len, "Media Foundation decoder cannot decode audio stream");
            tirava_mf_decoder_close(dec);
            return NULL;
        }
        dec->src_is_float = true;
        dec->src_bits = 32u;
    }

    IMFMediaType *actual = NULL;
    if (SUCCEEDED(IMFSourceReader_GetCurrentMediaType(dec->reader, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, &actual)) && actual) {
        UINT32 rate = 0, ch = 0, bits = 0;
        GUID sub;
        memset(&sub, 0, sizeof sub);
        if (SUCCEEDED(IMFMediaType_GetUINT32(actual, &MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate)) && rate > 0) {
            dec->src_rate = rate;
        }
        if (SUCCEEDED(IMFMediaType_GetUINT32(actual, &MF_MT_AUDIO_NUM_CHANNELS, &ch)) && ch > 0) {
            dec->src_channels = ch;
        }
        if (SUCCEEDED(IMFMediaType_GetUINT32(actual, &MF_MT_AUDIO_BITS_PER_SAMPLE, &bits)) && bits > 0) {
            dec->src_bits = bits;
        }
        if (SUCCEEDED(IMFMediaType_GetGUID(actual, &MF_MT_SUBTYPE, &sub))) {
            dec->src_is_float = IsEqualGUID(&sub, &MFAudioFormat_Float) != FALSE;
        }
        IMFMediaType_Release(actual);
    }

    if (dec->src_channels == 0) dec->src_channels = 1u;
    if (dec->src_rate == 0) dec->src_rate = TIRAVA_SAMPLE_RATE;
    if (dec->src_bits == 0) dec->src_bits = 32u;
    dec->direct_16k_mono = (dec->src_is_float && dec->src_bits == 32u &&
                            dec->src_channels == 1u && dec->src_rate == TIRAVA_SAMPLE_RATE);
    return dec;
}

size_t tirava_mf_decoder_read(tirava_mf_decoder_t *dec, float *dst, size_t max_frames, bool *out_err) {
    if (out_err) *out_err = false;
    if (!dec || !dec->reader || !dst || max_frames == 0) return 0;

    size_t written = 0;
    while (written < max_frames) {
        if (dec->buf_pos < dec->buf_len) {
            size_t avail = dec->buf_len - dec->buf_pos;
            size_t take = max_frames - written;
            if (take > avail) take = avail;
            memcpy(dst + written, dec->buf + dec->buf_pos, take * sizeof(float));
            dec->buf_pos += take;
            written += take;
            if (dec->buf_pos == dec->buf_len) {
                dec->buf_pos = 0;
                dec->buf_len = 0;
            }
            continue;
        }

        if (dec->eof) break;

        DWORD flags = 0;
        IMFSample *sample = NULL;
        HRESULT hr = IMFSourceReader_ReadSample(
            dec->reader,
            (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM,
            0, NULL, &flags, NULL, &sample);
        if (FAILED(hr) || (flags & MF_SOURCE_READERF_ERROR) != 0) {
            if (sample) IMFSample_Release(sample);
            if (out_err) *out_err = true;
            return written;
        }
        if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0) {
            dec->eof = true;
        }
        if (!sample) {
            if (dec->eof) break;
            continue;
        }

        IMFMediaBuffer *buf = NULL;
        hr = IMFSample_ConvertToContiguousBuffer(sample, &buf);
        if (SUCCEEDED(hr) && buf) {
            BYTE *raw = NULL;
            DWORD cb = 0;
            if (SUCCEEDED(IMFMediaBuffer_Lock(buf, &raw, NULL, &cb)) && raw && cb > 0) {
                if (!mf_push_sample_bytes(dec, raw, cb)) {
                    (void)IMFMediaBuffer_Unlock(buf);
                    IMFMediaBuffer_Release(buf);
                    IMFSample_Release(sample);
                    if (out_err) *out_err = true;
                    return written;
                }
                (void)IMFMediaBuffer_Unlock(buf);
            }
            IMFMediaBuffer_Release(buf);
        }
        IMFSample_Release(sample);
    }

    return written;
}

void tirava_mf_decoder_close(tirava_mf_decoder_t *dec) {
    if (!dec) return;
    if (dec->reader) {
        IMFSourceReader_Release(dec->reader);
        dec->reader = NULL;
    }
    free(dec->buf);
    dec->buf = NULL;
    dec->buf_pos = 0;
    dec->buf_len = 0;
    dec->buf_cap = 0;
    if (dec->mf_init) {
        MFShutdown();
        dec->mf_init = false;
    }
    if (dec->co_uninit) {
        CoUninitialize();
        dec->co_uninit = false;
    }
    free(dec);
}
