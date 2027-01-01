#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_ENGINE
#define MA_NO_NODE_GRAPH
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tirava_engine.h"
#include "tirava_internal.h"
#include "tirava_ringbuf.h"

#define TIRAVA_CAPTURE_RB_CAPACITY (1u << 18) /* 262,144 floats ~= 16.4 sec at 16 kHz */

static void set_err(char *err, size_t err_len, const char *msg) {
    if (!err || err_len == 0) return;
    snprintf(err, err_len, "%s", msg ? msg : "unknown error");
}

size_t tirava_audio_list_capture_devices(tirava_audio_device_t *out, size_t max_count) {
    ma_context ctx;
    ma_context_config ctx_cfg = ma_context_config_init();
    if (ma_context_init(NULL, 0, &ctx_cfg, &ctx) != MA_SUCCESS) {
        return 0;
    }

    ma_device_info *playback_infos = NULL;
    ma_uint32 playback_count = 0;
    ma_device_info *capture_infos = NULL;
    ma_uint32 capture_count = 0;

    ma_result res = ma_context_get_devices(&ctx, &playback_infos, &playback_count,
                                           &capture_infos, &capture_count);
    size_t total = 0;
    if (res == MA_SUCCESS) {
        total = (size_t)capture_count;
        if (out && max_count > 0) {
            size_t n = (total < max_count) ? total : max_count;
            for (size_t i = 0; i < n; i++) {
                out[i].index = (uint32_t)i;
                snprintf(out[i].name, sizeof(out[i].name), "%s", capture_infos[i].name);
                out[i].is_default = (capture_infos[i].isDefault != MA_FALSE);
            }
        }
    }

    ma_context_uninit(&ctx);
    return total;
}

struct tirava_capture {
    ma_context ctx;
    ma_device dev;
    tirava_ringbuf_t rb;
    HANDLE data_event;
    volatile LONG rms_bits;
    bool ctx_init;
    bool dev_init;
};

static void capture_data_callback(ma_device *dev, void *output, const void *input, ma_uint32 frame_count) {
    (void)output;
    tirava_capture_t *cap = (tirava_capture_t *)dev->pUserData;
    if (!cap || !input || frame_count == 0) return;

    const float *pcm = (const float *)input;

    double sum_sq = 0.0;
    for (ma_uint32 i = 0; i < frame_count; i++) {
        double s = (double)pcm[i];
        sum_sq += s * s;
    }
    float rms = (float)sqrt(sum_sq / (double)frame_count);
    LONG bits = 0;
    memcpy(&bits, &rms, sizeof(bits));
    InterlockedExchange(&cap->rms_bits, bits);

    tirava_rb_write(&cap->rb, pcm, (size_t)frame_count);
    if (cap->data_event) {
        SetEvent(cap->data_event);
    }
}

tirava_capture_t *tirava_capture_open(int32_t device_index, bool loopback, char *err, size_t err_len) {
    tirava_capture_t *cap = (tirava_capture_t *)calloc(1, sizeof(tirava_capture_t));
    if (!cap) {
        set_err(err, err_len, "out of memory allocating capture state");
        return NULL;
    }

    if (!tirava_rb_init(&cap->rb, TIRAVA_CAPTURE_RB_CAPACITY)) {
        set_err(err, err_len, "out of memory allocating audio ring buffer");
        free(cap);
        return NULL;
    }

    cap->data_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!cap->data_event) {
        set_err(err, err_len, "CreateEventW failed for audio capture");
        tirava_rb_free(&cap->rb);
        free(cap);
        return NULL;
    }

    ma_context_config ctx_cfg = ma_context_config_init();
    static const ma_backend kWasapiOnly[1] = { ma_backend_wasapi };
    if (ma_context_init(loopback ? kWasapiOnly : NULL, loopback ? 1u : 0u, &ctx_cfg, &cap->ctx) != MA_SUCCESS) {
        set_err(err, err_len, loopback ? "failed to initialize WASAPI loopback context" : "failed to initialize WASAPI audio context");
        tirava_capture_close(cap);
        return NULL;
    }
    cap->ctx_init = true;

    ma_device_config dev_cfg = ma_device_config_init(loopback ? ma_device_type_loopback : ma_device_type_capture);
    dev_cfg.capture.format = ma_format_f32;
    dev_cfg.capture.channels = 1;
    dev_cfg.sampleRate = TIRAVA_SAMPLE_RATE;
    dev_cfg.periodSizeInMilliseconds = 20;
    dev_cfg.dataCallback = capture_data_callback;
    dev_cfg.pUserData = cap;

    if (!loopback && device_index >= 0) {
        ma_device_info *playback_infos = NULL;
        ma_uint32 playback_count = 0;
        ma_device_info *capture_infos = NULL;
        ma_uint32 capture_count = 0;
        if (ma_context_get_devices(&cap->ctx, &playback_infos, &playback_count,
                                   &capture_infos, &capture_count) != MA_SUCCESS) {
            set_err(err, err_len, "failed to enumerate capture devices");
            tirava_capture_close(cap);
            return NULL;
        }
        if ((ma_uint32)device_index >= capture_count) {
            set_err(err, err_len, "requested capture device index out of range");
            tirava_capture_close(cap);
            return NULL;
        }
        dev_cfg.capture.pDeviceID = &capture_infos[device_index].id;
    }

    if (ma_device_init(&cap->ctx, &dev_cfg, &cap->dev) != MA_SUCCESS) {
        set_err(err, err_len, loopback ? "failed to open WASAPI system loopback device" : "failed to open WASAPI capture device");
        tirava_capture_close(cap);
        return NULL;
    }
    cap->dev_init = true;
    return cap;
}

bool tirava_capture_start(tirava_capture_t *cap, char *err, size_t err_len) {
    if (!cap || !cap->dev_init) {
        set_err(err, err_len, "capture device not initialized");
        return false;
    }
    tirava_rb_reset(&cap->rb);
    InterlockedExchange(&cap->rms_bits, 0);
    if (ma_device_start(&cap->dev) != MA_SUCCESS) {
        set_err(err, err_len, "failed to start WASAPI capture stream");
        return false;
    }
    return true;
}

void tirava_capture_stop(tirava_capture_t *cap) {
    if (!cap || !cap->dev_init) return;
    ma_device_stop(&cap->dev);
    InterlockedExchange(&cap->rms_bits, 0);
}

void tirava_capture_close(tirava_capture_t *cap) {
    if (!cap) return;
    if (cap->dev_init) {
        ma_device_uninit(&cap->dev);
        cap->dev_init = false;
    }
    if (cap->ctx_init) {
        ma_context_uninit(&cap->ctx);
        cap->ctx_init = false;
    }
    if (cap->data_event) {
        CloseHandle(cap->data_event);
        cap->data_event = NULL;
    }
    tirava_rb_free(&cap->rb);
    free(cap);
}

HANDLE tirava_capture_event(const tirava_capture_t *cap) {
    return cap ? cap->data_event : NULL;
}

size_t tirava_capture_read(tirava_capture_t *cap, float *dst, size_t max_samples) {
    if (!cap) return 0;
    return tirava_rb_read(&cap->rb, dst, max_samples);
}

float tirava_capture_rms(const tirava_capture_t *cap) {
    if (!cap) return 0.0f;
    LONG bits = InterlockedCompareExchange((volatile LONG *)&cap->rms_bits, 0, 0);
    float rms = 0.0f;
    memcpy(&rms, &bits, sizeof(rms));
    return rms;
}

struct tirava_file_decoder {
    ma_decoder decoder;
    tirava_mf_decoder_t *mf;
    bool initialized;
    bool use_mf;
};

tirava_file_decoder_t *tirava_file_decoder_open(const char *utf8_path, char *err, size_t err_len) {
    if (!utf8_path || utf8_path[0] == '\0') {
        set_err(err, err_len, "audio file path is empty");
        return NULL;
    }

    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8_path, -1, NULL, 0);
    if (wlen <= 0) {
        set_err(err, err_len, "invalid UTF-8 audio file path");
        return NULL;
    }

    wchar_t *wpath = (wchar_t *)malloc((size_t)wlen * sizeof(wchar_t));
    if (!wpath) {
        set_err(err, err_len, "out of memory converting audio path");
        return NULL;
    }
    MultiByteToWideChar(CP_UTF8, 0, utf8_path, -1, wpath, wlen);

    tirava_file_decoder_t *dec = (tirava_file_decoder_t *)calloc(1, sizeof(tirava_file_decoder_t));
    if (!dec) {
        free(wpath);
        set_err(err, err_len, "out of memory allocating decoder");
        return NULL;
    }

    ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, 1, TIRAVA_SAMPLE_RATE);
    ma_result res = ma_decoder_init_file_w(wpath, &cfg, &dec->decoder);
    if (res == MA_SUCCESS) {
        free(wpath);
        dec->initialized = true;
        dec->use_mf = false;
        return dec;
    }

    char mf_err[256];
    mf_err[0] = '\0';
    tirava_mf_decoder_t *mf = tirava_mf_decoder_open(wpath, mf_err, sizeof mf_err);
    free(wpath);
    if (mf) {
        dec->mf = mf;
        dec->use_mf = true;
        dec->initialized = true;
        return dec;
    }

    set_err(err, err_len, mf_err[0]
        ? mf_err
        : "failed to open/decode media file (supported: WAV, MP3, FLAC, M4A, MP4, MKV, MOV, WEBM, AAC, WMA, OGG)");
    free(dec);
    return NULL;
}

size_t tirava_file_decoder_read(tirava_file_decoder_t *dec, float *dst, size_t max_frames, bool *out_err) {
    if (out_err) *out_err = false;
    if (!dec || !dec->initialized || !dst || max_frames == 0) return 0;
    if (dec->use_mf) {
        return tirava_mf_decoder_read(dec->mf, dst, max_frames, out_err);
    }
    ma_uint64 frames_read = 0;
    ma_result res = ma_decoder_read_pcm_frames(&dec->decoder, dst, (ma_uint64)max_frames, &frames_read);
    if (res != MA_SUCCESS && res != MA_AT_END) {
        if (out_err) *out_err = true;
        return 0;
    }
    return (size_t)frames_read;
}

void tirava_file_decoder_close(tirava_file_decoder_t *dec) {
    if (!dec) return;
    if (dec->use_mf) {
        tirava_mf_decoder_close(dec->mf);
        dec->mf = NULL;
        dec->use_mf = false;
        dec->initialized = false;
    } else if (dec->initialized) {
        ma_decoder_uninit(&dec->decoder);
        dec->initialized = false;
    }
    free(dec);
}
