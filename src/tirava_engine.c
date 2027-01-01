#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tinyasr.h"
#include "tirava_engine.h"
#include "tirava_internal.h"
#include "tirava_sys.h"

typedef struct event_node {
    tirava_event_t ev;
    struct event_node *next;
} event_node_t;

typedef enum job_kind {
    JOB_NONE = 0,
    JOB_LIVE,
    JOB_FILE,
    JOB_BATCH
} job_kind_t;

typedef struct job_params {
    job_kind_t kind;
    char lang[64];
    char audio_path[2048];
    int32_t device_index;
    uint32_t beam;
    bool low_cpu;
    bool loopback;
    char **batch_paths;
    int batch_count;
    int batch_export_fmt;
    int batch_max_workers;
} job_params_t;

struct tirava_engine {
    tinyasr_models *models;
    tirava_cpu_info_t cpu;
    uint32_t threads;
    bool pin_pcores;
    void (*on_event_ready)(void *user);
    void *on_event_user;

    CRITICAL_SECTION q_lock;
    CONDITION_VARIABLE q_cv;
    event_node_t *q_head;
    event_node_t *q_tail;

    CRITICAL_SECTION job_lock;
    HANDLE worker_thread;
    volatile LONG busy;
    volatile LONG stop_requested;
    volatile LONG cancel_requested;
    volatile LONG input_rms_bits;

    job_params_t active_job;
};

static void write_err(char *err, size_t err_len, const char *msg) {
    if (!err || err_len == 0) return;
    snprintf(err, err_len, "%s", msg ? msg : "unknown error");
}

static char *dup_cstr(const char *s) {
    if (!s) s = "";
    size_t n = strlen(s);
    char *copy = (char *)malloc(n + 1);
    if (!copy) return NULL;
    memcpy(copy, s, n + 1);
    return copy;
}

static void queue_push(tirava_engine_t *eng, tirava_event_t *ev) {
    event_node_t *node = (event_node_t *)calloc(1, sizeof(event_node_t));
    if (!node) {
        tirava_event_free(ev);
        return;
    }
    node->ev = *ev;

    EnterCriticalSection(&eng->q_lock);
    if (eng->q_tail) {
        eng->q_tail->next = node;
    } else {
        eng->q_head = node;
    }
    eng->q_tail = node;
    WakeConditionVariable(&eng->q_cv);
    LeaveCriticalSection(&eng->q_lock);

    if (eng->on_event_ready) {
        eng->on_event_ready(eng->on_event_user);
    }
}

static void queue_push_error(tirava_engine_t *eng, const char *msg) {
    tirava_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = TIRAVA_EVENT_ERROR;
    ev.message = dup_cstr(msg ? msg : "unknown engine error");
    queue_push(eng, &ev);
}

static void queue_clear(tirava_engine_t *eng) {
    EnterCriticalSection(&eng->q_lock);
    event_node_t *n = eng->q_head;
    eng->q_head = NULL;
    eng->q_tail = NULL;
    LeaveCriticalSection(&eng->q_lock);

    while (n) {
        event_node_t *next = n->next;
        tirava_event_free(&n->ev);
        free(n);
        n = next;
    }
}

static void push_session_json(tirava_engine_t *eng, const char *json) {
    if (!json || json[0] == '\0') return;
    tirava_event_t *events = NULL;
    size_t count = 0;
    if (!tirava_parse_session_events(json, &events, &count)) {
        queue_push_error(eng, "failed to parse session JSON event");
        return;
    }
    for (size_t i = 0; i < count; i++) {
        queue_push(eng, &events[i]);
    }
    free(events);
}

static void set_live_rms(tirava_engine_t *eng, float rms) {
    LONG bits = 0;
    memcpy(&bits, &rms, sizeof(bits));
    InterlockedExchange(&eng->input_rms_bits, bits);
}

static void run_live_job(tirava_engine_t *eng, const job_params_t *job) {
    char err[512];
    err[0] = '\0';

    tinyasr_session *sess = tinyasr_session_new(
        eng->models,
        job->lang,
        tirava_sys_monotonic_sec,
        job->beam,
        job->low_cpu ? 1 : 0,
        err,
        sizeof(err));
    if (!sess) {
        InterlockedExchange(&eng->busy, 0);
        queue_push_error(eng, err[0] ? err : "session initialization failed");
        return;
    }

    tirava_capture_t *cap = tirava_capture_open(job->device_index, job->loopback, err, sizeof(err));
    if (!cap) {
        tinyasr_session_free(sess);
        InterlockedExchange(&eng->busy, 0);
        queue_push_error(eng, err[0] ? err : "failed to open capture device");
        return;
    }

    if (!tirava_capture_start(cap, err, sizeof(err))) {
        tirava_capture_close(cap);
        tinyasr_session_free(sess);
        InterlockedExchange(&eng->busy, 0);
        queue_push_error(eng, err[0] ? err : "failed to start capture stream");
        return;
    }

    uint32_t chunk_ms = tinyasr_chunk_ms(eng->models);
    size_t chunk_samples = (chunk_ms > 0) ? ((size_t)chunk_ms * TIRAVA_SAMPLE_RATE / 1000u) : 1600u;
    if (chunk_samples < 320u) chunk_samples = 320u;

    float *buf = (float *)malloc(chunk_samples * sizeof(float));
    if (!buf) {
        tirava_capture_stop(cap);
        tirava_capture_close(cap);
        tinyasr_session_free(sess);
        InterlockedExchange(&eng->busy, 0);
        queue_push_error(eng, "out of memory allocating live PCM buffer");
        return;
    }

    tirava_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = TIRAVA_EVENT_LIVE_STARTED;
    queue_push(eng, &ev);

    HANDLE audio_ev = tirava_capture_event(cap);
    while (!InterlockedCompareExchange(&eng->stop_requested, 0, 0) &&
           !InterlockedCompareExchange(&eng->cancel_requested, 0, 0)) {
        WaitForSingleObject(audio_ev, 20);
        set_live_rms(eng, tirava_capture_rms(cap));

        for (;;) {
            size_t got = tirava_capture_read(cap, buf, chunk_samples);
            if (got == 0) break;
            const char *json = tinyasr_session_push(sess, buf, got);
            push_session_json(eng, json);
            if (InterlockedCompareExchange(&eng->cancel_requested, 0, 0)) break;
        }
    }

    tirava_capture_stop(cap);
    set_live_rms(eng, 0.0f);

    if (!InterlockedCompareExchange(&eng->cancel_requested, 0, 0)) {
        /* Drain any remaining samples buffered before stop. */
        for (;;) {
            if (InterlockedCompareExchange(&eng->cancel_requested, 0, 0)) break;
            size_t got = tirava_capture_read(cap, buf, chunk_samples);
            if (got == 0) break;
            const char *json = tinyasr_session_push(sess, buf, got);
            push_session_json(eng, json);
        }
        if (!InterlockedCompareExchange(&eng->cancel_requested, 0, 0)) {
            const char *final_json = tinyasr_session_finish(sess);
            push_session_json(eng, final_json);
        }
    }

    free(buf);
    tirava_capture_close(cap);
    tinyasr_session_free(sess);

    InterlockedExchange(&eng->busy, 0);
    memset(&ev, 0, sizeof(ev));
    ev.type = TIRAVA_EVENT_LIVE_STOPPED;
    queue_push(eng, &ev);
}

static void drain_file_chunks(tirava_engine_t *eng, tinyasr_file *tf) {
    for (;;) {
        if (InterlockedCompareExchange(&eng->cancel_requested, 0, 0)) break;
        const char *json = tinyasr_file_next(tf);
        if (!json) break;

        tirava_event_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = TIRAVA_EVENT_FILE_CHUNK;
        ev.progress = tinyasr_file_progress(tf);
        ev.position_sec = tinyasr_file_position(tf);

        if (!tirava_parse_file_words(json, &ev.words)) {
            queue_push_error(eng, "failed to parse file chunk JSON");
            continue;
        }
        queue_push(eng, &ev);
    }
}

static void run_file_job(tirava_engine_t *eng, const job_params_t *job) {
    char err[512];
    err[0] = '\0';

    tirava_file_decoder_t *dec = tirava_file_decoder_open(job->audio_path, err, sizeof(err));
    if (!dec) {
        InterlockedExchange(&eng->busy, 0);
        queue_push_error(eng, err[0] ? err : "failed to open audio file");
        return;
    }

    tinyasr_file *tf = tinyasr_file_new(eng->models, job->lang, job->beam, err, sizeof(err));
    if (!tf) {
        tirava_file_decoder_close(dec);
        InterlockedExchange(&eng->busy, 0);
        queue_push_error(eng, err[0] ? err : "file decoder initialization failed");
        return;
    }

    const size_t chunk_frames = TIRAVA_SAMPLE_RATE; /* 1 second per feed chunk */
    float *pcm = (float *)malloc(chunk_frames * sizeof(float));
    if (!pcm) {
        tinyasr_file_free(tf);
        tirava_file_decoder_close(dec);
        InterlockedExchange(&eng->busy, 0);
        queue_push_error(eng, "out of memory allocating file decode buffer");
        return;
    }

    double t0 = tirava_sys_monotonic_sec();
    uint64_t total_frames = 0;
    bool read_err = false;

    while (!InterlockedCompareExchange(&eng->cancel_requested, 0, 0)) {
        size_t got = tirava_file_decoder_read(dec, pcm, chunk_frames, &read_err);
        if (read_err || got == 0) break;
        total_frames += (uint64_t)got;
        tinyasr_file_push(tf, pcm, got);
        drain_file_chunks(eng, tf);
    }

    if (read_err) {
        free(pcm);
        tinyasr_file_free(tf);
        tirava_file_decoder_close(dec);
        InterlockedExchange(&eng->busy, 0);
        queue_push_error(eng, "failed while decoding audio file");
        return;
    }

    bool canceled = (InterlockedCompareExchange(&eng->cancel_requested, 0, 0) != 0);
    if (!canceled) {
        tinyasr_file_finish(tf);
        drain_file_chunks(eng, tf);
    }

    double elapsed = tirava_sys_monotonic_sec() - t0;
    double audio_sec = (double)total_frames / (double)TIRAVA_SAMPLE_RATE;

    free(pcm);
    tinyasr_file_free(tf);
    tirava_file_decoder_close(dec);

    InterlockedExchange(&eng->busy, 0);

    tirava_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = TIRAVA_EVENT_FILE_DONE;
    ev.elapsed_sec = elapsed;
    ev.audio_sec = audio_sec;
    queue_push(eng, &ev);
}

/* ------------------------------------------------------------------------ */
/* Parallel multi-core batch transcription                                  */
/* ------------------------------------------------------------------------ */

typedef struct batch_seg {
    char *text;
    float start;
    float end;
} batch_seg_t;

typedef struct batch_ctx {
    tirava_engine_t *eng;
    const job_params_t *job;
    volatile LONG next_idx;
    volatile LONG done_count;
    volatile LONG ok_count;
    CRITICAL_SECTION stats_lock;
    double total_audio_sec;
} batch_ctx_t;

static void batch_fmt_time(char *out, size_t cap, float sec, char sep) {
    if (sec < 0.0f) sec = 0.0f;
    unsigned long long ms = (unsigned long long)(sec * 1000.0f + 0.5f);
    unsigned long long hh = ms / 3600000ULL;
    ms %= 3600000ULL;
    unsigned long long mm = ms / 60000ULL;
    ms %= 60000ULL;
    unsigned long long ss = ms / 1000ULL;
    ms %= 1000ULL;
    snprintf(out, cap, "%02llu:%02llu:%02llu%c%03llu", hh, mm, ss, sep, ms);
}

static char *batch_join_words(const tirava_word_list_t *wl) {
    if (!wl || wl->count == 0) return NULL;
    size_t cap = 1;
    for (size_t i = 0; i < wl->count; i++) {
        if (wl->items[i].text) cap += strlen(wl->items[i].text) + 1;
    }
    char *buf = (char *)malloc(cap);
    if (!buf) return NULL;
    size_t pos = 0;
    for (size_t i = 0; i < wl->count; i++) {
        const char *w = wl->items[i].text;
        if (!w || !w[0]) continue;
        if (pos > 0 && !wl->items[i].join && w[0] != '\n' && buf[pos - 1] != '\n') {
            buf[pos++] = ' ';
        }
        size_t len = strlen(w);
        memcpy(buf + pos, w, len);
        pos += len;
    }
    buf[pos] = '\0';
    return buf;
}

static void batch_build_sidecar(const char *src, const char *ext, char *out, size_t cap) {
    snprintf(out, cap, "%s", src ? src : "");
    size_t len = strlen(out);
    size_t slash = 0;
    size_t dot = (size_t)-1;
    for (size_t i = 0; i < len; i++) {
        if (out[i] == '\\' || out[i] == '/') slash = i + 1;
        else if (out[i] == '.') dot = i;
    }
    size_t base_end = (dot != (size_t)-1 && dot >= slash) ? dot : len;
    snprintf(out + base_end, (cap > base_end) ? (cap - base_end) : 0, ".%s", ext);
}

static bool batch_write_one_sidecar(const char *out_utf8, const batch_seg_t *segs, size_t seg_count, int fmt) {
    int wlen = MultiByteToWideChar(CP_UTF8, 0, out_utf8, -1, NULL, 0);
    if (wlen <= 0) return false;
    wchar_t *wpath = (wchar_t *)malloc((size_t)wlen * sizeof(wchar_t));
    if (!wpath) return false;
    if (MultiByteToWideChar(CP_UTF8, 0, out_utf8, -1, wpath, wlen) <= 0) {
        free(wpath);
        return false;
    }
    FILE *f = _wfopen(wpath, L"wb");
    free(wpath);
    if (!f) return false;

    const unsigned char bom[3] = { 0xEF, 0xBB, 0xBF };
    fwrite(bom, 1, 3, f);

    if (fmt == 2) {
        fputs("WEBVTT\n\n", f);
        for (size_t i = 0; i < seg_count; i++) {
            char t0[32], t1[32];
            batch_fmt_time(t0, sizeof t0, segs[i].start, '.');
            batch_fmt_time(t1, sizeof t1, segs[i].end > segs[i].start ? segs[i].end : segs[i].start + 0.5f, '.');
            fprintf(f, "%s --> %s\n%s\n\n", t0, t1, segs[i].text ? segs[i].text : "");
        }
    } else if (fmt == 1) {
        for (size_t i = 0; i < seg_count; i++) {
            char t0[32], t1[32];
            batch_fmt_time(t0, sizeof t0, segs[i].start, ',');
            batch_fmt_time(t1, sizeof t1, segs[i].end > segs[i].start ? segs[i].end : segs[i].start + 0.5f, ',');
            fprintf(f, "%zu\n%s --> %s\n%s\n\n", i + 1, t0, t1, segs[i].text ? segs[i].text : "");
        }
    } else {
        for (size_t i = 0; i < seg_count; i++) {
            if (segs[i].text && segs[i].text[0]) {
                fputs(segs[i].text, f);
                fputc('\n', f);
            }
        }
    }

    fclose(f);
    return true;
}

static void batch_write_sidecars(const char *src_path, const batch_seg_t *segs, size_t seg_count, int export_fmt) {
    if (seg_count == 0) return;
    char out_path[2100];
    if (export_fmt == 0 || export_fmt == 3) {
        batch_build_sidecar(src_path, "txt", out_path, sizeof out_path);
        batch_write_one_sidecar(out_path, segs, seg_count, 0);
    }
    if (export_fmt == 1 || export_fmt == 3) {
        batch_build_sidecar(src_path, "srt", out_path, sizeof out_path);
        batch_write_one_sidecar(out_path, segs, seg_count, 1);
    }
    if (export_fmt == 2) {
        batch_build_sidecar(src_path, "vtt", out_path, sizeof out_path);
        batch_write_one_sidecar(out_path, segs, seg_count, 2);
    }
}

static void batch_append_seg(batch_seg_t **segs, size_t *count, size_t *cap,
                             const tirava_word_list_t *wl, uint64_t *io_words) {
    if (!wl || wl->count == 0) return;
    char *txt = batch_join_words(wl);
    if (!txt || !txt[0]) {
        free(txt);
        return;
    }
    if (*count == *cap) {
        size_t ncap = (*cap > 0) ? (*cap * 2) : 32;
        batch_seg_t *nb = (batch_seg_t *)realloc(*segs, ncap * sizeof(batch_seg_t));
        if (!nb) {
            free(txt);
            return;
        }
        *segs = nb;
        *cap = ncap;
    }
    batch_seg_t *s = &(*segs)[(*count)++];
    s->text = txt;
    s->start = wl->items[0].start;
    s->end = wl->items[wl->count - 1].end;
    *io_words += (uint64_t)wl->count;
}

static DWORD WINAPI batch_worker_proc(LPVOID param) {
    batch_ctx_t *ctx = (batch_ctx_t *)param;
    tirava_engine_t *eng = ctx->eng;
    const job_params_t *job = ctx->job;

    if (eng->pin_pcores) {
        tirava_sys_pin_current_thread_pcores(&eng->cpu);
    }

    const size_t chunk_frames = TIRAVA_SAMPLE_RATE;
    float *pcm = (float *)malloc(chunk_frames * sizeof(float));
    if (!pcm) return 0;

    for (;;) {
        if (InterlockedCompareExchange(&eng->cancel_requested, 0, 0)) break;
        LONG idx_l = InterlockedIncrement(&ctx->next_idx) - 1;
        if (idx_l >= (LONG)job->batch_count) break;
        int idx = (int)idx_l;
        const char *path = job->batch_paths[idx];

        char err[512];
        err[0] = '\0';
        bool item_ok = false;
        uint64_t words = 0;
        double audio_sec = 0.0;
        batch_seg_t *segs = NULL;
        size_t seg_count = 0, seg_cap = 0;

        tirava_file_decoder_t *dec = tirava_file_decoder_open(path, err, sizeof err);
        if (dec) {
            tinyasr_file *tf = tinyasr_file_new(eng->models, job->lang, job->beam, err, sizeof err);
            if (tf) {
                uint64_t total_frames = 0;
                bool read_err = false;
                while (!InterlockedCompareExchange(&eng->cancel_requested, 0, 0)) {
                    size_t got = tirava_file_decoder_read(dec, pcm, chunk_frames, &read_err);
                    if (read_err || got == 0) break;
                    total_frames += (uint64_t)got;
                    tinyasr_file_push(tf, pcm, got);
                    for (;;) {
                        if (InterlockedCompareExchange(&eng->cancel_requested, 0, 0)) break;
                        const char *json = tinyasr_file_next(tf);
                        if (!json) break;
                        tirava_word_list_t wl;
                        memset(&wl, 0, sizeof wl);
                        if (tirava_parse_file_words(json, &wl)) {
                            batch_append_seg(&segs, &seg_count, &seg_cap, &wl, &words);
                        }
                        tirava_word_list_free(&wl);
                    }
                }

                if (!read_err && !InterlockedCompareExchange(&eng->cancel_requested, 0, 0)) {
                    tinyasr_file_finish(tf);
                    for (;;) {
                        if (InterlockedCompareExchange(&eng->cancel_requested, 0, 0)) break;
                        const char *json = tinyasr_file_next(tf);
                        if (!json) break;
                        tirava_word_list_t wl;
                        memset(&wl, 0, sizeof wl);
                        if (tirava_parse_file_words(json, &wl)) {
                            batch_append_seg(&segs, &seg_count, &seg_cap, &wl, &words);
                        }
                        tirava_word_list_free(&wl);
                    }
                    audio_sec = (double)total_frames / (double)TIRAVA_SAMPLE_RATE;
                    if (!InterlockedCompareExchange(&eng->cancel_requested, 0, 0)) {
                        batch_write_sidecars(path, segs, seg_count, job->batch_export_fmt);
                        item_ok = true;
                    }
                } else if (read_err) {
                    write_err(err, sizeof err, "failed while decoding media file");
                }
                tinyasr_file_free(tf);
            }
            tirava_file_decoder_close(dec);
        }

        for (size_t i = 0; i < seg_count; i++) free(segs[i].text);
        free(segs);

        if (InterlockedCompareExchange(&eng->cancel_requested, 0, 0)) {
            break;
        }

        LONG done = InterlockedIncrement(&ctx->done_count);
        if (item_ok) {
            InterlockedIncrement(&ctx->ok_count);
            EnterCriticalSection(&ctx->stats_lock);
            ctx->total_audio_sec += audio_sec;
            LeaveCriticalSection(&ctx->stats_lock);
        }

        tirava_event_t ev;
        memset(&ev, 0, sizeof ev);
        ev.type = TIRAVA_EVENT_BATCH_ITEM_DONE;
        ev.batch_index = idx;
        ev.batch_total = job->batch_count;
        ev.progress = (job->batch_count > 0) ? ((float)done / (float)job->batch_count) : 1.0f;
        ev.audio_sec = audio_sec;
        ev.batch_words = words;
        ev.batch_item_ok = item_ok;
        ev.batch_path = dup_cstr(path);
        if (!item_ok) {
            ev.message = dup_cstr(err[0] ? err : "failed to transcribe file");
        }
        queue_push(eng, &ev);
    }

    free(pcm);
    return 0;
}

static void free_job_batch_paths(job_params_t *job) {
    if (!job || !job->batch_paths) return;
    for (int i = 0; i < job->batch_count; i++) {
        free(job->batch_paths[i]);
    }
    free(job->batch_paths);
    job->batch_paths = NULL;
    job->batch_count = 0;
}

static void run_batch_job(tirava_engine_t *eng, job_params_t *job) {
    double t0 = tirava_sys_monotonic_sec();

    int workers = (job->batch_max_workers > 0)
                  ? job->batch_max_workers
                  : (int)eng->cpu.physical_pcores;
    if (workers < 1) workers = 1;
    if (workers > 4) workers = 4;
    if (workers > job->batch_count) workers = job->batch_count;

    if (workers > 1) {
        tinyasr_set_threads(eng->models, 1u);
    }

    batch_ctx_t ctx;
    memset(&ctx, 0, sizeof ctx);
    ctx.eng = eng;
    ctx.job = job;
    InitializeCriticalSection(&ctx.stats_lock);

    HANDLE threads[4];
    int started = 0;
    for (int i = 0; i < workers; i++) {
        threads[started] = CreateThread(NULL, 0, batch_worker_proc, &ctx, 0, NULL);
        if (threads[started]) {
            started++;
        }
    }
    if (started > 0) {
        WaitForMultipleObjects((DWORD)started, threads, TRUE, INFINITE);
        for (int i = 0; i < started; i++) {
            CloseHandle(threads[i]);
        }
    } else {
        batch_worker_proc(&ctx);
    }

    if (workers > 1) {
        tinyasr_set_threads(eng->models, eng->threads);
    }

    double elapsed = tirava_sys_monotonic_sec() - t0;
    double total_audio = ctx.total_audio_sec;
    int ok_count = (int)ctx.ok_count;
    int total_count = job->batch_count;
    DeleteCriticalSection(&ctx.stats_lock);
    free_job_batch_paths(job);

    InterlockedExchange(&eng->busy, 0);

    tirava_event_t ev;
    memset(&ev, 0, sizeof ev);
    ev.type = TIRAVA_EVENT_BATCH_DONE;
    ev.elapsed_sec = elapsed;
    ev.audio_sec = total_audio;
    ev.batch_ok_count = ok_count;
    ev.batch_total = total_count;
    queue_push(eng, &ev);
}

static DWORD WINAPI worker_proc(LPVOID param) {
    tirava_engine_t *eng = (tirava_engine_t *)param;
    if (eng->pin_pcores && eng->active_job.kind != JOB_BATCH) {
        tirava_sys_pin_current_thread_pcores(&eng->cpu);
    }

    job_params_t job = eng->active_job;
    eng->active_job.batch_paths = NULL;
    eng->active_job.batch_count = 0;
    if (job.kind == JOB_LIVE) {
        run_live_job(eng, &job);
    } else if (job.kind == JOB_FILE) {
        run_file_job(eng, &job);
    } else if (job.kind == JOB_BATCH) {
        run_batch_job(eng, &job);
    } else {
        InterlockedExchange(&eng->busy, 0);
    }
    return 0;
}

static void join_finished_worker(tirava_engine_t *eng) {
    if (eng->worker_thread) {
        WaitForSingleObject(eng->worker_thread, INFINITE);
        CloseHandle(eng->worker_thread);
        eng->worker_thread = NULL;
    }
}

uint32_t tirava_engine_backend_version(void) {
    return tinyasr_version();
}

tirava_engine_t *tirava_engine_create(const tirava_config_t *cfg, char *err, size_t err_len) {
    if (err && err_len > 0) err[0] = '\0';
    if (!cfg || !cfg->tirava_model_path || !cfg->vad_model_path) {
        write_err(err, err_len, "model_path and vad_model_path are required");
        return NULL;
    }

    tirava_engine_t *eng = (tirava_engine_t *)calloc(1, sizeof(tirava_engine_t));
    if (!eng) {
        write_err(err, err_len, "out of memory allocating engine");
        return NULL;
    }

    InitializeCriticalSection(&eng->q_lock);
    InitializeConditionVariable(&eng->q_cv);
    InitializeCriticalSection(&eng->job_lock);

    tirava_sys_detect_cpu(&eng->cpu);
    eng->pin_pcores = cfg->pin_pcores;
    eng->on_event_ready = cfg->on_event_ready;
    eng->on_event_user = cfg->on_event_user;

    if (eng->pin_pcores && eng->cpu.is_hybrid) {
        tirava_sys_pin_process_pcores(&eng->cpu);
    }

    uint32_t threads = (cfg->threads > 0) ? cfg->threads : eng->cpu.recommended_threads;
    if (threads < 1u) threads = 1u;
    if (threads > 64u) threads = 64u;
    eng->threads = threads;

    eng->models = tinyasr_load_file(cfg->tirava_model_path, cfg->vad_model_path, err, err_len);
    if (!eng->models) {
        if (err && err_len > 0 && err[0] == '\0') {
            write_err(err, err_len, "model loading failed");
        }
        DeleteCriticalSection(&eng->job_lock);
        DeleteCriticalSection(&eng->q_lock);
        free(eng);
        return NULL;
    }

    if (cfg->para_model_path && cfg->para_model_path[0] != '\0') {
        if (!tinyasr_set_para_file(eng->models, cfg->para_model_path, err, err_len)) {
            if (err && err_len > 0 && err[0] == '\0') {
                write_err(err, err_len, "paragraph model loading failed");
            }
            tinyasr_free(eng->models);
            DeleteCriticalSection(&eng->job_lock);
            DeleteCriticalSection(&eng->q_lock);
            free(eng);
            return NULL;
        }
    }

    tinyasr_set_threads(eng->models, eng->threads);
    return eng;
}

void tirava_engine_destroy(tirava_engine_t *eng) {
    if (!eng) return;

    EnterCriticalSection(&eng->job_lock);
    tirava_engine_cancel(eng);
    join_finished_worker(eng);
    LeaveCriticalSection(&eng->job_lock);

    queue_clear(eng);
    if (eng->models) {
        tinyasr_free(eng->models);
        eng->models = NULL;
    }
    DeleteCriticalSection(&eng->job_lock);
    DeleteCriticalSection(&eng->q_lock);
    free(eng);
}

uint32_t tirava_engine_lang_count(const tirava_engine_t *eng) {
    return (eng && eng->models) ? tinyasr_lang_count(eng->models) : 0u;
}

const char *tirava_engine_lang(const tirava_engine_t *eng, uint32_t index) {
    return (eng && eng->models) ? tinyasr_lang(eng->models, index) : NULL;
}

uint32_t tirava_engine_chunk_ms(const tirava_engine_t *eng) {
    return (eng && eng->models) ? tinyasr_chunk_ms(eng->models) : 0u;
}

const tirava_cpu_info_t *tirava_engine_cpu_info(const tirava_engine_t *eng) {
    return eng ? &eng->cpu : NULL;
}

bool tirava_engine_is_busy(const tirava_engine_t *eng) {
    if (!eng) return false;
    return InterlockedCompareExchange((volatile LONG *)&eng->busy, 0, 0) != 0;
}

float tirava_engine_get_input_rms(const tirava_engine_t *eng) {
    if (!eng) return 0.0f;
    LONG bits = InterlockedCompareExchange((volatile LONG *)&eng->input_rms_bits, 0, 0);
    float rms = 0.0f;
    memcpy(&rms, &bits, sizeof(rms));
    return rms;
}

bool tirava_engine_start_live(tirava_engine_t *eng, const tirava_live_opts_t *opts, char *err, size_t err_len) {
    if (!eng || !opts || !opts->lang || opts->lang[0] == '\0') {
        write_err(err, err_len, "engine and single language code are required");
        return false;
    }
    EnterCriticalSection(&eng->job_lock);
    if (tirava_engine_is_busy(eng)) {
        LeaveCriticalSection(&eng->job_lock);
        write_err(err, err_len, "engine is already running a job");
        return false;
    }
    join_finished_worker(eng);

    memset(&eng->active_job, 0, sizeof(eng->active_job));
    eng->active_job.kind = JOB_LIVE;
    snprintf(eng->active_job.lang, sizeof(eng->active_job.lang), "%s", opts->lang);
    eng->active_job.device_index = opts->device_index;
    eng->active_job.beam = opts->beam;
    eng->active_job.low_cpu = opts->low_cpu;
    eng->active_job.loopback = opts->loopback;

    InterlockedExchange(&eng->stop_requested, 0);
    InterlockedExchange(&eng->cancel_requested, 0);
    InterlockedExchange(&eng->busy, 1);

    eng->worker_thread = CreateThread(NULL, 0, worker_proc, eng, 0, NULL);
    if (!eng->worker_thread) {
        InterlockedExchange(&eng->busy, 0);
        LeaveCriticalSection(&eng->job_lock);
        write_err(err, err_len, "CreateThread failed for live ASR worker");
        return false;
    }
    LeaveCriticalSection(&eng->job_lock);
    return true;
}

void tirava_engine_stop_live(tirava_engine_t *eng) {
    if (!eng) return;
    InterlockedExchange(&eng->stop_requested, 1);
}

bool tirava_engine_transcribe_file(tirava_engine_t *eng, const tirava_file_opts_t *opts, char *err, size_t err_len) {
    if (!eng || !opts || !opts->audio_path || opts->audio_path[0] == '\0' || !opts->lang || opts->lang[0] == '\0') {
        write_err(err, err_len, "engine, audio_path, and single language code are required");
        return false;
    }
    EnterCriticalSection(&eng->job_lock);
    if (tirava_engine_is_busy(eng)) {
        LeaveCriticalSection(&eng->job_lock);
        write_err(err, err_len, "engine is already running a job");
        return false;
    }
    join_finished_worker(eng);

    memset(&eng->active_job, 0, sizeof(eng->active_job));
    eng->active_job.kind = JOB_FILE;
    int path_n = snprintf(eng->active_job.audio_path, sizeof(eng->active_job.audio_path), "%s", opts->audio_path);
    if (path_n < 0 || (size_t)path_n >= sizeof(eng->active_job.audio_path)) {
        LeaveCriticalSection(&eng->job_lock);
        write_err(err, err_len, "audio_path is too long");
        return false;
    }
    snprintf(eng->active_job.lang, sizeof(eng->active_job.lang), "%s", opts->lang);
    eng->active_job.beam = opts->beam;

    InterlockedExchange(&eng->stop_requested, 0);
    InterlockedExchange(&eng->cancel_requested, 0);
    InterlockedExchange(&eng->busy, 1);

    eng->worker_thread = CreateThread(NULL, 0, worker_proc, eng, 0, NULL);
    if (!eng->worker_thread) {
        InterlockedExchange(&eng->busy, 0);
        LeaveCriticalSection(&eng->job_lock);
        write_err(err, err_len, "CreateThread failed for file ASR worker");
        return false;
    }
    LeaveCriticalSection(&eng->job_lock);
    return true;
}

bool tirava_engine_transcribe_batch(tirava_engine_t *eng, const tirava_batch_opts_t *opts, char *err, size_t err_len) {
    if (!eng || !opts || !opts->audio_paths || opts->file_count <= 0 || !opts->lang || opts->lang[0] == '\0') {
        write_err(err, err_len, "engine, audio_paths, file_count, and language are required");
        return false;
    }
    EnterCriticalSection(&eng->job_lock);
    if (tirava_engine_is_busy(eng)) {
        LeaveCriticalSection(&eng->job_lock);
        write_err(err, err_len, "engine is already running a job");
        return false;
    }
    join_finished_worker(eng);

    char **paths = (char **)calloc((size_t)opts->file_count, sizeof(char *));
    if (!paths) {
        LeaveCriticalSection(&eng->job_lock);
        write_err(err, err_len, "out of memory allocating batch path list");
        return false;
    }
    for (int i = 0; i < opts->file_count; i++) {
        paths[i] = dup_cstr(opts->audio_paths[i] ? opts->audio_paths[i] : "");
        if (!paths[i]) {
            for (int j = 0; j < i; j++) free(paths[j]);
            free(paths);
            LeaveCriticalSection(&eng->job_lock);
            write_err(err, err_len, "out of memory copying batch path");
            return false;
        }
    }

    memset(&eng->active_job, 0, sizeof(eng->active_job));
    eng->active_job.kind = JOB_BATCH;
    snprintf(eng->active_job.lang, sizeof(eng->active_job.lang), "%s", opts->lang);
    eng->active_job.beam = opts->beam;
    eng->active_job.batch_paths = paths;
    eng->active_job.batch_count = opts->file_count;
    eng->active_job.batch_export_fmt = opts->export_fmt;
    eng->active_job.batch_max_workers = opts->max_workers;

    InterlockedExchange(&eng->stop_requested, 0);
    InterlockedExchange(&eng->cancel_requested, 0);
    InterlockedExchange(&eng->busy, 1);

    eng->worker_thread = CreateThread(NULL, 0, worker_proc, eng, 0, NULL);
    if (!eng->worker_thread) {
        free_job_batch_paths(&eng->active_job);
        InterlockedExchange(&eng->busy, 0);
        LeaveCriticalSection(&eng->job_lock);
        write_err(err, err_len, "CreateThread failed for parallel batch worker");
        return false;
    }
    LeaveCriticalSection(&eng->job_lock);
    return true;
}

void tirava_engine_cancel(tirava_engine_t *eng) {
    if (!eng) return;
    InterlockedExchange(&eng->cancel_requested, 1);
    InterlockedExchange(&eng->stop_requested, 1);
}

bool tirava_engine_poll_event(tirava_engine_t *eng, tirava_event_t *out) {
    if (!eng || !out) return false;
    memset(out, 0, sizeof(*out));

    EnterCriticalSection(&eng->q_lock);
    event_node_t *node = eng->q_head;
    if (node) {
        eng->q_head = node->next;
        if (!eng->q_head) eng->q_tail = NULL;
    }
    LeaveCriticalSection(&eng->q_lock);

    if (!node) return false;
    *out = node->ev;
    free(node);
    return true;
}

bool tirava_engine_wait_event(tirava_engine_t *eng, tirava_event_t *out, uint32_t timeout_ms) {
    if (!eng || !out) return false;
    memset(out, 0, sizeof(*out));

    EnterCriticalSection(&eng->q_lock);
    ULONGLONG deadline = (timeout_ms == INFINITE) ? 0 : (GetTickCount64() + (ULONGLONG)timeout_ms);
    while (!eng->q_head) {
        DWORD rem = INFINITE;
        if (timeout_ms != INFINITE) {
            ULONGLONG now = GetTickCount64();
            if (now >= deadline) {
                LeaveCriticalSection(&eng->q_lock);
                return false;
            }
            rem = (DWORD)(deadline - now);
        }
        if (!SleepConditionVariableCS(&eng->q_cv, &eng->q_lock, rem)) {
            LeaveCriticalSection(&eng->q_lock);
            return false;
        }
    }
    event_node_t *node = eng->q_head;
    eng->q_head = node->next;
    if (!eng->q_head) eng->q_tail = NULL;
    LeaveCriticalSection(&eng->q_lock);

    *out = node->ev;
    free(node);
    return true;
}
