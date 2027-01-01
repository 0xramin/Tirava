#ifndef TIRAVA_TYPES_H
#define TIRAVA_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TIRAVA_SAMPLE_RATE 16000u
#define TIRAVA_MAX_PCORE_SETS 64u

typedef struct tirava_word {
    char *text;
    float start;
    float end;
    bool join; /* true when written without a leading space (e.g. CJK, Khmer, "\n") */
} tirava_word_t;

typedef struct tirava_word_list {
    tirava_word_t *items;
    size_t count;
} tirava_word_list_t;

typedef enum tirava_event_type {
    TIRAVA_EVENT_PARTIAL = 0,
    TIRAVA_EVENT_COMMIT,
    TIRAVA_EVENT_REPLACE,
    TIRAVA_EVENT_EOU,
    TIRAVA_EVENT_LIVE_STARTED,
    TIRAVA_EVENT_LIVE_STOPPED,
    TIRAVA_EVENT_FILE_CHUNK,
    TIRAVA_EVENT_FILE_DONE,
    TIRAVA_EVENT_BATCH_ITEM_DONE,
    TIRAVA_EVENT_BATCH_DONE,
    TIRAVA_EVENT_ERROR
} tirava_event_type_t;

typedef struct tirava_event {
    tirava_event_type_t type;
    tirava_word_list_t words;    /* COMMIT, REPLACE, FILE_CHUNK */
    tirava_word_list_t open;     /* PARTIAL (full-context re-decode) */
    tirava_word_list_t tail;     /* PARTIAL (live streaming tail) */
    float at;                 /* EOU timestamp (sec) */
    float prob;               /* EOU probability [0, 1] */
    float progress;           /* FILE_CHUNK / BATCH_ITEM_DONE progress [0, 1] */
    float position_sec;       /* FILE_CHUNK decoded position (sec) */
    double elapsed_sec;       /* FILE_DONE / BATCH_DONE wall time (sec) */
    double audio_sec;         /* FILE_DONE / BATCH_ITEM_DONE / BATCH_DONE total audio duration (sec) */
    int batch_index;          /* BATCH_ITEM_DONE index */
    int batch_total;          /* BATCH_ITEM_DONE / BATCH_DONE total files */
    int batch_ok_count;       /* BATCH_DONE succeeded file count */
    uint64_t batch_words;     /* BATCH_ITEM_DONE word count */
    bool batch_item_ok;       /* BATCH_ITEM_DONE success flag */
    char *batch_path;         /* BATCH_ITEM_DONE completed UTF-8 file path */
    char *message;            /* ERROR / BATCH_ITEM_DONE error message (UTF-8) */
} tirava_event_t;

void tirava_word_list_free(tirava_word_list_t *list);
void tirava_event_free(tirava_event_t *ev);

typedef struct tirava_audio_device {
    uint32_t index;
    char name[256];
    bool is_default;
} tirava_audio_device_t;

typedef struct tirava_cpu_info {
    uint32_t logical_cpus;
    uint32_t physical_pcores;
    uint32_t recommended_threads;
    bool is_hybrid;
    uint32_t pcore_cpu_set_ids[TIRAVA_MAX_PCORE_SETS];
    uint32_t pcore_cpu_set_count;
} tirava_cpu_info_t;

typedef struct tirava_config {
    const char *tirava_model_path;   /* UTF-8 path to uncompressed .tzf model */
    const char *vad_model_path;   /* UTF-8 path to silero_vad.onnx */
    const char *para_model_path;  /* Optional UTF-8 path to .tpar (NULL to disable) */
    const char *lid_model_path;   /* Optional UTF-8 path to tinylid.bin (NULL to disable) */
    uint32_t threads;             /* 0 = auto (recommended_threads, clamped 1..6) */
    bool pin_pcores;              /* Pin worker/process to P-cores on hybrid CPUs */
    void (*on_event_ready)(void *user); /* Optional UI wakeup hook (e.g. PostMessage) */
    void *on_event_user;
} tirava_config_t;

typedef struct tirava_live_opts {
    const char *lang;     /* Required single language code (e.g. "fa", "en") */
    int32_t device_index; /* -1 for system default capture device */
    uint32_t beam;        /* 0 = default (4), 1 = greedy (fastest) */
    bool low_cpu;         /* Reduce periodic re-decode & EOU CPU usage */
    bool loopback;        /* true = WASAPI system output loopback capture */
} tirava_live_opts_t;

typedef struct tirava_file_opts {
    const char *audio_path; /* UTF-8 path to audio/video file */
    const char *lang;       /* Required single language code (e.g. "fa", "en") */
    uint32_t beam;          /* 0 = default (4), 1 = greedy (fastest) */
} tirava_file_opts_t;

typedef struct tirava_batch_opts {
    const char *const *audio_paths;
    int file_count;
    const char *lang;
    uint32_t beam;
    int export_fmt;  /* 0 = TXT, 1 = SRT, 2 = VTT, 3 = TXT+SRT */
    int max_workers; /* 0 = auto (min(file_count, physical_pcores), clamped 1..4) */
} tirava_batch_opts_t;

#ifdef __cplusplus
}
#endif

#endif /* TIRAVA_TYPES_H */
