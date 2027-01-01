#ifndef TIRAVA_MODELS_H
#define TIRAVA_MODELS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct tirava_model_entry {
    const char *id;         /* e.g. "fa", "en-fa", "en-es-it-pt" */
    const char *filename;   /* e.g. "fa.tzf", "tinypar.tpar" */
    const char *title;      /* e.g. "English & Persian" */
    const char *languages;  /* searchable keywords & language codes */
    float approx_mib;       /* approximate gzipped download size (MiB) */
    bool is_extra;          /* true for optional non-ASR packs (e.g. tinypar.tpar) */
} tirava_model_entry_t;

typedef enum tirava_dl_stage {
    TIRAVA_DL_IDLE = 0,
    TIRAVA_DL_DOWNLOADING,
    TIRAVA_DL_EXTRACTING,
    TIRAVA_DL_DONE,
    TIRAVA_DL_CANCELED,
    TIRAVA_DL_ERROR
} tirava_dl_stage_t;

typedef struct tirava_dl_status {
    tirava_dl_stage_t stage;
    char id[64];
    char filename[128];
    char dest_path[1024];
    uint64_t bytes_done;
    uint64_t bytes_total;
    float progress;      /* 0..1 */
    char error[256];
    uint32_t seq;        /* increments each time a job reaches DONE/CANCELED/ERROR */
} tirava_dl_status_t;

typedef struct tirava_downloader tirava_downloader_t;

/* Built-in catalog of all 38 speech language packs (75 languages) + optional extras. */
size_t tirava_model_catalog_count(void);
const tirava_model_entry_t *tirava_model_catalog_get(size_t index);
const tirava_model_entry_t *tirava_model_catalog_find(const char *id_or_filename);

/* Background HTTPS downloader + RFC 1952/1951 gzip extractor (WinHTTP, pure C99). */
tirava_downloader_t *tirava_downloader_create(void (*on_update)(void *user), void *user);
void tirava_downloader_destroy(tirava_downloader_t *dl);

bool tirava_downloader_start(tirava_downloader_t *dl, const char *models_dir,
                          const tirava_model_entry_t *entry, bool also_fetch_vad,
                          char *err, size_t err_len);
void tirava_downloader_cancel(tirava_downloader_t *dl);
void tirava_downloader_status(tirava_downloader_t *dl, tirava_dl_status_t *out);
bool tirava_downloader_is_busy(const tirava_downloader_t *dl);

/* Delete a downloaded model file (UTF-8 path). */
bool tirava_model_delete_file(const char *utf8_path);

#ifdef __cplusplus
}
#endif

#endif /* TIRAVA_MODELS_H */
