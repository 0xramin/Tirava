#ifndef TIRAVA_ENGINE_H
#define TIRAVA_ENGINE_H

#include "tirava_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct tirava_engine tirava_engine_t;

/* Underlying speech recognition C API version. */
uint32_t tirava_engine_backend_version(void);

/* Enumerate WASAPI audio capture devices (microphones). Returns total devices found. */
size_t tirava_audio_list_capture_devices(tirava_audio_device_t *out, size_t max_count);

/* Create engine and load models from disk (streams .tzf directly to save RAM). */
tirava_engine_t *tirava_engine_create(const tirava_config_t *cfg, char *err, size_t err_len);

/* Stop any active job, free worker thread, event queue, and loaded models. */
void tirava_engine_destroy(tirava_engine_t *eng);

/* Model metadata queries (safe while idle or running). */
uint32_t tirava_engine_lang_count(const tirava_engine_t *eng);
const char *tirava_engine_lang(const tirava_engine_t *eng, uint32_t index);
uint32_t tirava_engine_chunk_ms(const tirava_engine_t *eng);
const tirava_cpu_info_t *tirava_engine_cpu_info(const tirava_engine_t *eng);

/* Start live microphone streaming session on background worker thread. */
bool tirava_engine_start_live(tirava_engine_t *eng, const tirava_live_opts_t *opts, char *err, size_t err_len);

/* Request clean stop of live session (flushes remaining buffered audio and emits LIVE_STOPPED). */
void tirava_engine_stop_live(tirava_engine_t *eng);

/* Start recorded audio/video file transcription on background worker thread. */
bool tirava_engine_transcribe_file(tirava_engine_t *eng, const tirava_file_opts_t *opts, char *err, size_t err_len);

/* Start parallel multi-core batch transcription with sidecar export. */
bool tirava_engine_transcribe_batch(tirava_engine_t *eng, const tirava_batch_opts_t *opts, char *err, size_t err_len);

/* Cancel active live session or file transcription (non-blocking signal). */
void tirava_engine_cancel(tirava_engine_t *eng);

/* True while a live session or file transcription worker is active. */
bool tirava_engine_is_busy(const tirava_engine_t *eng);

/* Current live microphone input RMS level in [0, 1] for VU meters (lock-free). */
float tirava_engine_get_input_rms(const tirava_engine_t *eng);

/* Non-blocking pop from the engine event queue (for UI frame/message loops). */
bool tirava_engine_poll_event(tirava_engine_t *eng, tirava_event_t *out);

/* Blocking pop with timeout (for CLI / headless loops). timeout_ms = INFINITE supported. */
bool tirava_engine_wait_event(tirava_engine_t *eng, tirava_event_t *out, uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif

#endif /* TIRAVA_ENGINE_H */
