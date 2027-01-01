#ifndef TIRAVA_INTERNAL_H
#define TIRAVA_INTERNAL_H

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "tirava_types.h"

/* JSON parsers (src/tirava_json.c, powered by yyjson) */
bool tirava_parse_session_events(const char *json, tirava_event_t **out_events, size_t *out_count);
bool tirava_parse_file_words(const char *json, tirava_word_list_t *out_words);

/* Live WASAPI microphone capture (src/tirava_audio.c, powered by miniaudio) */
typedef struct tirava_capture tirava_capture_t;

tirava_capture_t *tirava_capture_open(int32_t device_index, bool loopback, char *err, size_t err_len);
bool tirava_capture_start(tirava_capture_t *cap, char *err, size_t err_len);
void tirava_capture_stop(tirava_capture_t *cap);
void tirava_capture_close(tirava_capture_t *cap);
HANDLE tirava_capture_event(const tirava_capture_t *cap);
size_t tirava_capture_read(tirava_capture_t *cap, float *dst, size_t max_samples);
float tirava_capture_rms(const tirava_capture_t *cap);

/* Windows Media Foundation audio/video decoder (MP4/MKV/MOV/M4A/WEBM/AAC/WMA/OGG -> 16 kHz mono f32) */
typedef struct tirava_mf_decoder tirava_mf_decoder_t;

tirava_mf_decoder_t *tirava_mf_decoder_open(const wchar_t *wpath, char *err, size_t err_len);
size_t tirava_mf_decoder_read(tirava_mf_decoder_t *dec, float *dst, size_t max_frames, bool *out_err);
void tirava_mf_decoder_close(tirava_mf_decoder_t *dec);

/* Unified audio/video file decoder (miniaudio + Media Foundation fallback -> 16 kHz mono f32) */
typedef struct tirava_file_decoder tirava_file_decoder_t;

tirava_file_decoder_t *tirava_file_decoder_open(const char *utf8_path, char *err, size_t err_len);
size_t tirava_file_decoder_read(tirava_file_decoder_t *dec, float *dst, size_t max_frames, bool *out_err);
void tirava_file_decoder_close(tirava_file_decoder_t *dec);

#endif /* TIRAVA_INTERNAL_H */
