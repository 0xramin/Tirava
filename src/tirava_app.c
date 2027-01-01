#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cui/cui.h>
#include <cui/cui_app.h>

#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tirava_dictation.h"
#include "tirava_engine.h"
#include "tirava_models.h"
#include "tirava_sys.h"
#include "tirava_tray.h"
#include "tirava_win_extras.h"

#define MAX_MODELS 32
#define MAX_LANGS 32
#define MAX_DEVICES 32
#define MAX_BATCH_FILES 32
#define WAVE_COUNT 64
#define WM_TIRAVA_WAKE (WM_APP + 1)

typedef struct segment {
    char *text;
    float start;
    float end;
} segment_t;

typedef struct tirava_app {
    bool initialized;
    HWND hwnd;

    /* Engine & paths */
    tirava_engine_t *engine;
    char model_path[1024];
    char vad_path[1024];
    char para_path[1024];
    double model_load_ms;
    char status_error[512];

    /* Discovered models */
    char discovered_models[MAX_MODELS][1024];
    char discovered_names[MAX_MODELS][128];
    const char *discovered_labels[MAX_MODELS];
    int discovered_count;
    int selected_model_idx;

    /* Languages from loaded model */
    char langs[MAX_LANGS][32];
    const char *lang_ptrs[MAX_LANGS];
    int lang_count;
    int selected_lang;

    /* Audio devices */
    tirava_audio_device_t devices[MAX_DEVICES];
    const char *device_names[MAX_DEVICES];
    int device_count;
    int selected_device;

    /* Mode & options */
    int active_mode;   /* 0 = Live, 1 = File, 2 = Models, 3 = Settings */
    int prev_active_mode;
    int quality_idx;   /* 0 = Fast (beam 1), 1 = Accurate (beam 4) */
    bool low_cpu;
    bool show_timestamps;
    bool auto_scroll;
    uint32_t threads;  /* 0 = auto */
    bool pin_pcores;
    bool dark_theme;
    int accent_color;  /* cui_accent 0..7 (default CUI_ACCENT_BLUE) */
    int surface_style; /* 0 = Standard, 1 = Tinted, 2 = Contrast / OLED */

    /* CPU info snapshot */
    tirava_cpu_info_t cpu;

    /* Live capture state */
    bool live_active;
    bool live_stopping;
    double live_start_sec;
    float last_eou_prob;
    float last_eou_at;
    bool has_eou;
    float wave_peaks[WAVE_COUNT];
    double last_wave_tick;

    /* File transcription & batch queue state */
    char file_path[1024];
    bool file_active;
    float file_progress;
    float file_pos_sec;
    double last_file_audio_sec;
    double last_file_elapsed_sec;
    bool has_file_stats;
    char batch_files[MAX_BATCH_FILES][1024];
    int batch_count;
    int batch_idx;
    int batch_done_count;
    bool batch_active;
    int batch_export_fmt; /* 0 = TXT, 1 = SRT, 2 = VTT, 3 = TXT+SRT */

    /* Transcript & History state */
    int transcript_tab; /* 0 = Live, 1 = History */
    char history_search[64];
    char *pending_paste_text;
    double pending_paste_at;
    HWND prev_fg_hwnd;
    tirava_history_t history;
    tirava_voice_cmd_list_t voice_cmds;
    bool vc_editor_open;
    char vc_search[64];
    char vc_new_phrase[96];
    char vc_new_replace[96];
    int vc_new_kind;   /* 0 = Insert text, 1 = Delete word, 2 = Delete sentence */
    int vc_edit_index; /* -1 when adding a new command */
    size_t session_start_seg;
    uint64_t total_words_all_time;
    double cached_ram_mib;
    double last_ram_tick;
    segment_t *segments;
    size_t seg_count;
    size_t seg_cap;
    char *partial_open;
    char *partial_tail;
    char *plain_text;
    size_t total_words;
    bool scroll_to_bottom_pending;

    /* Settings tab drafts (engine reload fields) */
    bool settings_draft_synced;
    char draft_model[1024];
    char draft_vad[1024];
    char draft_para[1024];
    float draft_threads;
    bool draft_pin_pcores;

    /* Global system-wide dictation (dual slot + Push-to-Talk) */
    tirava_dictation_t *dictation;
    volatile LONG hk_events;
    tirava_hotkey_t hotkey;
    bool hotkey_registered;
    char hotkey_err[256];
    tirava_hotkey_t hotkey2;
    bool hotkey2_registered;
    char hotkey2_err[256];
    char hotkey2_lang[32];
    int trigger_mode;  /* 0 = Toggle, 1 = Push-to-Talk, 2 = Smart (Tap/Hold) */
    bool ptt_active;
    int ptt_slot;
    uint32_t ptt_vk;
    bool smart_hk_holding;
    int smart_hk_slot;
    uint32_t smart_hk_vk;
    double smart_hk_press_sec;
    bool esc_was_down;
    bool live_canceled;
    int live_source_mode;  /* 0 = Microphone, 1 = System Audio (WASAPI Loopback) */
    bool live_is_loopback;
    bool show_caption_bar;
    char active_live_lang[32];
    double last_pill_tick;
    tirava_duck_mode_t duck_mode;
    tirava_pill_pos_t pill_pos;
    bool run_at_startup;
    bool capturing_hotkey;
    int capturing_slot;
    uint8_t capture_prev_keys[256];
    uint32_t capture_held_mods;
    bool capture_need_modifier;
    int capture_cooldown_frames;
    tirava_type_mode_t type_mode;
    bool sound_cue;
    bool show_overlay;
    bool live_type;
    bool auto_type_on_hotkey;
    bool voice_commands;
    bool check_text_field;
    bool dictation_typing_active;
    bool dictation_clipboard_fallback;
    bool dictation_need_space;
    wchar_t *dict_typed_w;
    int dict_typed_len;
    int dict_typed_cap;
    HWND dict_target_hwnd;

    /* Saved engine selections for restore */
    char saved_lang[32];
    char saved_device[128];

    /* Hands-free Wake Phrase (VAD-gated standby) */
    bool wake_enabled;
    char wake_phrases[256];
    int wake_silence_mode;       /* 0 = 2s, 1 = 3s, 2 = 5s, 3 = Manual */
    bool wake_standby;           /* live engine running silently waiting for trigger */
    bool wake_triggered;         /* active dictation was started by wake phrase */
    bool wake_strip_active;      /* strip wake prefix from triggering utterance until COMMIT */
    bool wake_heard_speech;      /* true once non-empty speech arrived after wake trigger */
    bool wake_rearm_pending;     /* re-enter standby once engine is idle */
    double wake_last_activity_sec;

    /* Deferred start when interrupting wake standby */
    bool pending_live_start;
    bool pending_live_via_hotkey;
    bool pending_live_ptt;
    bool pending_live_loopback;
    int pending_live_slot;
    char pending_live_lang[32];
    bool pending_file_start;

    /* Models & Languages manager */
    tirava_downloader_t *downloader;
    uint32_t last_dl_seq;
    bool dl_busy_prev;
    bool pending_engine_reload;
    bool file_canceling;
    char models_dir[1024];
    char model_search[64];
    int model_filter;  /* 0 = All, 1 = Installed */

    /* System Tray popover state */
    void *single_inst_mutex;
    tirava_tray_t *tray;
    bool tray_dirty;
    bool window_visible;
    bool started_hidden;
    bool pinned;
    bool in_file_dialog;
    ULONGLONG last_deactivated_ms;
    WNDPROC orig_wndproc;
    bool screenshot_mode;
    bool quitting;

    /* One-shot font status */
    bool has_persian_font;
    char loaded_font_name[128];
} tirava_app_t;

static HWND app_get_hwnd(const tirava_app_t *app) {
    if (!app) return NULL;
    return (HWND)InterlockedCompareExchangePointer((PVOID volatile *)&app->hwnd, NULL, NULL);
}

static void app_set_hwnd(tirava_app_t *app, HWND hwnd) {
    if (!app) return;
    InterlockedExchangePointer((PVOID volatile *)&app->hwnd, hwnd);
}

/* ------------------------------------------------------------------------ */
/* String / path / UTF-8 helpers                                            */
/* ------------------------------------------------------------------------ */

static void apply_dwm_popover_chrome(HWND hwnd, bool dark_theme);

static char *dup_str(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *out = (char *)malloc(n + 1);
    if (!out) return NULL;
    memcpy(out, s, n + 1);
    return out;
}

static bool utf8_to_wide(const char *utf8, wchar_t *out, int cap) {
    if (!utf8 || !out || cap <= 0) return false;
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out, cap);
    return n > 0;
}

static bool wide_to_utf8(const wchar_t *wide, char *out, int cap) {
    if (!wide || !out || cap <= 0) return false;
    int n = WideCharToMultiByte(CP_UTF8, 0, wide, -1, out, cap, NULL, NULL);
    return n > 0;
}

static bool file_exists_utf8(const char *utf8_path) {
    if (!utf8_path || !utf8_path[0]) return false;
    wchar_t wpath[1024];
    if (!utf8_to_wide(utf8_path, wpath, 1024)) return false;
    DWORD attr = GetFileAttributesW(wpath);
    return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) == 0);
}

static bool dir_exists_utf8(const char *utf8_path) {
    if (!utf8_path || !utf8_path[0]) return false;
    wchar_t wpath[1024];
    if (!utf8_to_wide(utf8_path, wpath, 1024)) return false;
    DWORD attr = GetFileAttributesW(wpath);
    return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) != 0);
}

static const char *path_basename(const char *p) {
    if (!p) return "";
    const char *s1 = strrchr(p, '\\');
    const char *s2 = strrchr(p, '/');
    const char *s = s1;
    if (s2 && (!s || s2 > s)) s = s2;
    return s ? (s + 1) : p;
}

static void get_exe_dir_utf8(char *out, size_t cap) {
    wchar_t wbuf[1024];
    DWORD len = GetModuleFileNameW(NULL, wbuf, 1024);
    if (len == 0 || len >= 1024) {
        out[0] = '.';
        out[1] = '\0';
        return;
    }
    wbuf[len] = L'\0';
    wchar_t *slash = wcsrchr(wbuf, L'\\');
    if (slash) *slash = L'\0';
    if (!wide_to_utf8(wbuf, out, (int)cap)) {
        out[0] = '.';
        out[1] = '\0';
    }
}

static bool resolve_models_dir(char *out, size_t cap) {
    char exe_dir[1024];
    get_exe_dir_utf8(exe_dir, sizeof exe_dir);

    char candidates[4][1024];
    snprintf(candidates[0], sizeof candidates[0], "models");
    snprintf(candidates[1], sizeof candidates[1], "..\\models");
    snprintf(candidates[2], sizeof candidates[2], "%s\\models", exe_dir);
    snprintf(candidates[3], sizeof candidates[3], "%s\\..\\models", exe_dir);

    for (int i = 0; i < 4; i++) {
        if (dir_exists_utf8(candidates[i])) {
            snprintf(out, cap, "%s", candidates[i]);
            return true;
        }
    }
    snprintf(out, cap, "models");
    return false;
}

static bool resolve_asset_path(const char *filename, char *out, size_t cap) {
    char exe_dir[1024];
    get_exe_dir_utf8(exe_dir, sizeof exe_dir);

    char candidates[4][1024];
    snprintf(candidates[0], sizeof candidates[0], "models\\%s", filename);
    snprintf(candidates[1], sizeof candidates[1], "..\\models\\%s", filename);
    snprintf(candidates[2], sizeof candidates[2], "%s\\models\\%s", exe_dir, filename);
    snprintf(candidates[3], sizeof candidates[3], "%s\\..\\models\\%s", exe_dir, filename);

    for (int i = 0; i < 4; i++) {
        if (file_exists_utf8(candidates[i])) {
            snprintf(out, cap, "%s", candidates[i]);
            return true;
        }
    }
    snprintf(out, cap, "models\\%s", filename);
    return false;
}

static void fmt_mmss(char *out, size_t cap, float sec, bool with_centi) {
    if (sec < 0.0f) sec = 0.0f;
    int total_ms = (int)(sec * 1000.0f + 0.5f);
    int mins = total_ms / 60000;
    int secs = (total_ms / 1000) % 60;
    if (with_centi) {
        int centi = (total_ms / 10) % 100;
        snprintf(out, cap, "%02d:%02d.%02d", mins, secs, centi);
    } else {
        snprintf(out, cap, "%02d:%02d", mins, secs);
    }
}

static void fmt_srt_time(char *out, size_t cap, float sec) {
    if (sec < 0.0f) sec = 0.0f;
    int total_ms = (int)(sec * 1000.0f + 0.5f);
    int hrs = total_ms / 3600000;
    int mins = (total_ms / 60000) % 60;
    int secs = (total_ms / 1000) % 60;
    int ms = total_ms % 1000;
    snprintf(out, cap, "%02d:%02d:%02d,%03d", hrs, mins, secs, ms);
}

static void fmt_vtt_time(char *out, size_t cap, float sec) {
    if (sec < 0.0f) sec = 0.0f;
    int total_ms = (int)(sec * 1000.0f + 0.5f);
    int hrs = total_ms / 3600000;
    int mins = (total_ms / 60000) % 60;
    int secs = (total_ms / 1000) % 60;
    int ms = total_ms % 1000;
    snprintf(out, cap, "%02d:%02d:%02d.%03d", hrs, mins, secs, ms);
}

#define TIRAVA_MEDIA_EXTS "wav;mp3;flac;m4a;mp4;mkv;mov;webm;aac;wma;ogg"

static char *join_word_list(const tirava_word_list_t *wl) {
    if (!wl || wl->count == 0) return NULL;
    size_t cap = 1;
    for (size_t i = 0; i < wl->count; i++) {
        if (wl->items[i].text) cap += strlen(wl->items[i].text) + 1;
    }
    char *buf = (char *)malloc(cap);
    if (!buf) return NULL;
    size_t pos = 0;
    for (size_t i = 0; i < wl->count; i++) {
        const tirava_word_t *w = &wl->items[i];
        if (pos > 0 && !w->join && w->text && w->text[0] != '\n') {
            buf[pos++] = ' ';
        }
        if (w->text) {
            size_t len = strlen(w->text);
            memcpy(buf + pos, w->text, len);
            pos += len;
        }
    }
    buf[pos] = '\0';
    return buf;
}

/* ------------------------------------------------------------------------ */
/* Transcript management                                                    */
/* ------------------------------------------------------------------------ */

static void rebuild_plain_text(tirava_app_t *app) {
    free(app->plain_text);
    app->plain_text = NULL;
    if (app->seg_count == 0) return;

    size_t cap = 1;
    for (size_t i = 0; i < app->seg_count; i++) {
        if (app->segments[i].text) cap += strlen(app->segments[i].text) + 1;
    }
    char *buf = (char *)malloc(cap);
    if (!buf) return;
    size_t pos = 0;
    for (size_t i = 0; i < app->seg_count; i++) {
        const char *t = app->segments[i].text;
        if (!t || !t[0]) continue;
        if (pos > 0) buf[pos++] = '\n';
        size_t len = strlen(t);
        memcpy(buf + pos, t, len);
        pos += len;
    }
    buf[pos] = '\0';
    app->plain_text = buf;
}

static void clear_transcript(tirava_app_t *app) {
    for (size_t i = 0; i < app->seg_count; i++) {
        free(app->segments[i].text);
    }
    app->seg_count = 0;
    free(app->partial_open);
    app->partial_open = NULL;
    free(app->partial_tail);
    app->partial_tail = NULL;
    free(app->plain_text);
    app->plain_text = NULL;
    app->total_words = 0;
    app->session_start_seg = 0;
    app->has_eou = false;
    app->has_file_stats = false;
}

static void free_transcript_storage(tirava_app_t *app) {
    clear_transcript(app);
    free(app->segments);
    app->segments = NULL;
    app->seg_cap = 0;
}

static uint64_t count_words_utf8(const char *s) {
    if (!s) return 0;
    uint64_t count = 0;
    bool in_word = false;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        bool ws = (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n');
        if (ws) {
            in_word = false;
        } else if (!in_word) {
            in_word = true;
            count++;
        }
    }
    return count;
}

static void append_segment_text(tirava_app_t *app, const char *text, float start, float end) {
    if (!text || !text[0]) return;
    char *txt = dup_str(text);
    if (!txt) return;

    if (app->seg_count == app->seg_cap) {
        size_t new_cap = app->seg_cap ? app->seg_cap * 2 : 32;
        segment_t *next = (segment_t *)realloc(app->segments, new_cap * sizeof(segment_t));
        if (!next) {
            free(txt);
            return;
        }
        app->segments = next;
        app->seg_cap = new_cap;
    }

    segment_t *seg = &app->segments[app->seg_count++];
    seg->text = txt;
    seg->start = start;
    seg->end = end;
    app->total_words += (size_t)count_words_utf8(txt);
    rebuild_plain_text(app);
    app->scroll_to_bottom_pending = true;
}

static void append_segment(tirava_app_t *app, const tirava_word_list_t *wl) {
    if (!wl || wl->count == 0) return;
    char *txt = join_word_list(wl);
    if (!txt || !txt[0]) {
        free(txt);
        return;
    }

    if (app->seg_count == app->seg_cap) {
        size_t new_cap = app->seg_cap ? app->seg_cap * 2 : 32;
        segment_t *next = (segment_t *)realloc(app->segments, new_cap * sizeof(segment_t));
        if (!next) {
            free(txt);
            return;
        }
        app->segments = next;
        app->seg_cap = new_cap;
    }

    segment_t *seg = &app->segments[app->seg_count++];
    seg->text = txt;
    seg->start = wl->items[0].start;
    seg->end = wl->items[wl->count - 1].end;
    app->total_words += wl->count;
    rebuild_plain_text(app);
    app->scroll_to_bottom_pending = true;
}

/* ------------------------------------------------------------------------ */
/* Hands-free Wake Phrase normalization & word-boundary matcher             */
/* ------------------------------------------------------------------------ */

static uint32_t utf8_decode_next(const char *s, size_t *io_pos) {
    const unsigned char *p = (const unsigned char *)s + *io_pos;
    unsigned char b0 = p[0];
    if (b0 == 0) return 0;
    if (b0 < 0x80u) {
        (*io_pos) += 1;
        return (uint32_t)b0;
    }
    if ((b0 & 0xE0u) == 0xC0u && (p[1] & 0xC0u) == 0x80u) {
        (*io_pos) += 2;
        return (((uint32_t)(b0 & 0x1Fu)) << 6) | (uint32_t)(p[1] & 0x3Fu);
    }
    if ((b0 & 0xF0u) == 0xE0u && (p[1] & 0xC0u) == 0x80u && (p[2] & 0xC0u) == 0x80u) {
        (*io_pos) += 3;
        return (((uint32_t)(b0 & 0x0Fu)) << 12) |
               (((uint32_t)(p[1] & 0x3Fu)) << 6) |
               (uint32_t)(p[2] & 0x3Fu);
    }
    if ((b0 & 0xF8u) == 0xF0u && (p[1] & 0xC0u) == 0x80u && (p[2] & 0xC0u) == 0x80u && (p[3] & 0xC0u) == 0x80u) {
        (*io_pos) += 4;
        return (((uint32_t)(b0 & 0x07u)) << 18) |
               (((uint32_t)(p[1] & 0x3Fu)) << 12) |
               (((uint32_t)(p[2] & 0x3Fu)) << 6) |
               (uint32_t)(p[3] & 0x3Fu);
    }
    (*io_pos) += 1;
    return (uint32_t)b0;
}

static bool is_wake_sep_cp(uint32_t cp) {
    if (cp == ' ' || cp == '\t' || cp == '\r' || cp == '\n' ||
        cp == 0x00A0u || cp == 0x200Cu || cp == 0x200Du || cp == 0x200Eu || cp == 0x200Fu) {
        return true;
    }
    if (cp == '.' || cp == ',' || cp == '!' || cp == '?' || cp == ';' || cp == ':' ||
        cp == '-' || cp == '_' || cp == '"' || cp == '\'' || cp == '(' || cp == ')' ||
        cp == '[' || cp == ']' || cp == '{' || cp == '}' || cp == '/' || cp == '\\' ||
        cp == 0x060Cu /* ، */ || cp == 0x061Bu /* ؛ */ || cp == 0x061Fu /* ؟ */ ||
        cp == 0x2026u /* … */) {
        return true;
    }
    return false;
}

static uint32_t normalize_wake_cp(uint32_t cp) {
    if (cp >= 'A' && cp <= 'Z') return cp + 32u;
    if (cp == 0x0640u) return 0; /* tatweel */
    if ((cp >= 0x064Bu && cp <= 0x065Fu) || cp == 0x0670u) return 0; /* diacritics */
    if (cp == 0x064Au || cp == 0x0649u) return 0x06CCu; /* Arabic yeh -> Persian yeh */
    if (cp == 0x0643u) return 0x06A9u;                  /* Arabic kaf -> Persian kaf */
    if (cp == 0x0622u || cp == 0x0623u || cp == 0x0625u) return 0x0627u; /* آ/أ/إ -> ا */
    if (cp == 0x0629u) return 0x0647u;                  /* ة -> ه */
    return cp;
}

static size_t normalize_wake_str(const char *src, size_t max_bytes, uint32_t *out_cp, size_t *out_end, size_t cap) {
    if (!src || !out_cp || cap == 0) return 0;
    size_t pos = 0;
    size_t n = 0;
    bool prev_space = true;
    while (pos < max_bytes && src[pos] != '\0' && n < cap) {
        uint32_t cp = utf8_decode_next(src, &pos);
        if (cp == 0) break;
        if (pos > max_bytes) break;
        if (is_wake_sep_cp(cp)) {
            if (!prev_space) {
                out_cp[n] = ' ';
                if (out_end) out_end[n] = pos;
                n++;
                prev_space = true;
            }
            continue;
        }
        uint32_t norm = normalize_wake_cp(cp);
        if (norm == 0) continue;
        out_cp[n] = norm;
        if (out_end) out_end[n] = pos;
        n++;
        prev_space = false;
    }
    while (n > 0 && out_cp[n - 1] == ' ') n--;
    return n;
}

static bool match_wake_phrase(const char *utf8_text, const char *phrases_csv, const char **out_after) {
    if (out_after) *out_after = NULL;
    if (!utf8_text || !utf8_text[0] || !phrases_csv || !phrases_csv[0]) return false;

    uint32_t tnorm[512];
    size_t tend[512];
    size_t tn = normalize_wake_str(utf8_text, strlen(utf8_text), tnorm, tend, 512);
    if (tn == 0) return false;

    const char *p = phrases_csv;
    while (*p) {
        size_t pos = 0;
        const char *seg_start = p;
        size_t seg_len = 0;
        while (p[pos]) {
            size_t next_pos = pos;
            uint32_t cp = utf8_decode_next(p, &next_pos);
            if (cp == ',' || cp == ';' || cp == 0x060Cu /* ، */ || cp == 0x061Bu /* ؛ */) {
                seg_len = pos;
                p += next_pos;
                break;
            }
            pos = next_pos;
            seg_len = pos;
        }
        if (p == seg_start) {
            p += pos;
        }

        uint32_t pnorm[128];
        size_t pn = normalize_wake_str(seg_start, seg_len, pnorm, NULL, 128);
        if (pn == 0 || pn > tn) continue;

        for (size_t i = 0; i + pn <= tn; i++) {
            bool left_ok = (i == 0 || tnorm[i - 1] == ' ');
            bool right_ok = (i + pn == tn || tnorm[i + pn] == ' ');
            if (!left_ok || !right_ok) continue;

            bool eq = true;
            for (size_t k = 0; k < pn; k++) {
                if (tnorm[i + k] != pnorm[k]) {
                    eq = false;
                    break;
                }
            }
            if (!eq) continue;

            if (out_after) {
                size_t after_pos = tend[i + pn - 1];
                while (utf8_text[after_pos] != '\0') {
                    size_t np = after_pos;
                    uint32_t cp = utf8_decode_next(utf8_text, &np);
                    if (is_wake_sep_cp(cp)) {
                        after_pos = np;
                    } else {
                        break;
                    }
                }
                *out_after = utf8_text + after_pos;
            }
            return true;
        }
    }
    return false;
}

static double wake_silence_timeout_sec(int mode) {
    if (mode == 0) return 2.0;
    if (mode == 1) return 3.0;
    if (mode == 2) return 5.0;
    return 0.0; /* Manual */
}

static bool write_text_export(const tirava_app_t *app, const char *utf8_path, int fmt) {
    wchar_t wpath[1024];
    if (!utf8_to_wide(utf8_path, wpath, 1024)) return false;
    FILE *f = _wfopen(wpath, L"wb");
    if (!f) return false;

    /* UTF-8 BOM helps Windows Notepad/players detect Persian text properly. */
    const unsigned char bom[3] = { 0xEF, 0xBB, 0xBF };
    fwrite(bom, 1, 3, f);

    if (fmt == 2) {
        fputs("WEBVTT\n\n", f);
        for (size_t i = 0; i < app->seg_count; i++) {
            const segment_t *s = &app->segments[i];
            char t0[32], t1[32];
            fmt_vtt_time(t0, sizeof t0, s->start);
            fmt_vtt_time(t1, sizeof t1, s->end > s->start ? s->end : s->start + 0.5f);
            fprintf(f, "%s --> %s\n%s\n\n", t0, t1, s->text ? s->text : "");
        }
    } else if (fmt == 1) {
        for (size_t i = 0; i < app->seg_count; i++) {
            const segment_t *s = &app->segments[i];
            char t0[32], t1[32];
            fmt_srt_time(t0, sizeof t0, s->start);
            fmt_srt_time(t1, sizeof t1, s->end > s->start ? s->end : s->start + 0.5f);
            fprintf(f, "%zu\n%s --> %s\n%s\n\n", i + 1, t0, t1, s->text ? s->text : "");
        }
    } else if (app->plain_text) {
        fputs(app->plain_text, f);
        fputc('\n', f);
    }

    fclose(f);
    return true;
}

/* ------------------------------------------------------------------------ */
/* Font loading, model discovery, engine lifecycle                          */
/* ------------------------------------------------------------------------ */

static void load_persian_fallback_font(cui_ctx *ui, tirava_app_t *app) {
    wchar_t wlocal[512];
    char local_app[1024];
    local_app[0] = '\0';
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", wlocal, 512);
    bool has_local = (n > 0 && n < 512 && wide_to_utf8(wlocal, local_app, sizeof local_app));

    char paths[5][1024];
    int count = 0;
    if (has_local) {
        snprintf(paths[count++], sizeof paths[0], "%s\\Microsoft\\Windows\\Fonts\\Vazir.ttf", local_app);
        snprintf(paths[count++], sizeof paths[0], "%s\\Microsoft\\Windows\\Fonts\\IRANYekanX-Regular.ttf", local_app);
        snprintf(paths[count++], sizeof paths[0], "%s\\Microsoft\\Windows\\Fonts\\Shabnam.ttf", local_app);
    }
    snprintf(paths[count++], sizeof paths[0], "C:\\Windows\\Fonts\\tahoma.ttf");
    snprintf(paths[count++], sizeof paths[0], "C:\\Windows\\Fonts\\segoeui.ttf");

    for (int i = 0; i < count; i++) {
        if (!file_exists_utf8(paths[i])) continue;
        cui_font font = cui_font_load_file(ui, paths[i]);
        if (font != 0) {
            cui_font_add_fallback(ui, CUI_FONT_BODY, font);
            cui_font_add_fallback(ui, CUI_FONT_MEDIUM, font);
            cui_font_add_fallback(ui, CUI_FONT_DISPLAY, font);
            app->has_persian_font = true;
            snprintf(app->loaded_font_name, sizeof app->loaded_font_name, "%s", path_basename(paths[i]));
            return;
        }
    }
}

static void wake_ui_cb(void *user) {
    tirava_app_t *app = (tirava_app_t *)user;
    HWND hwnd = app_get_hwnd(app);
    if (hwnd) {
        PostMessageW(hwnd, WM_TIRAVA_WAKE, 0, 0);
    }
}

static void scan_models(tirava_app_t *app) {
    app->discovered_count = 0;
    app->selected_model_idx = 0;

    char models_dir[1024];
    resolve_models_dir(models_dir, sizeof models_dir);

    char pattern[1080];
    snprintf(pattern, sizeof pattern, "%s\\*.tzf", models_dir);

    wchar_t wpattern[1080];
    if (!utf8_to_wide(pattern, wpattern, 1080)) return;

    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(wpattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;

    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (app->discovered_count >= MAX_MODELS) break;

        char fname[256];
        if (!wide_to_utf8(fd.cFileName, fname, sizeof fname)) continue;

        int idx = app->discovered_count++;
        snprintf(app->discovered_models[idx], sizeof app->discovered_models[idx], "%s\\%s", models_dir, fname);
        snprintf(app->discovered_names[idx], sizeof app->discovered_names[idx], "%s", fname);
        app->discovered_labels[idx] = app->discovered_names[idx];

        if (app->model_path[0] && _stricmp(app->discovered_models[idx], app->model_path) == 0) {
            app->selected_model_idx = idx;
        }
    } while (FindNextFileW(h, &fd));

    FindClose(h);
    app->tray_dirty = true;
}

static void refresh_devices(tirava_app_t *app) {
    size_t total = tirava_audio_list_capture_devices(app->devices, MAX_DEVICES);
    app->device_count = (total < MAX_DEVICES) ? (int)total : MAX_DEVICES;
    int default_idx = 0;
    int saved_idx = -1;
    for (int i = 0; i < app->device_count; i++) {
        app->device_names[i] = app->devices[i].name;
        if (app->devices[i].is_default) default_idx = i;
        if (app->saved_device[0] && _stricmp(app->devices[i].name, app->saved_device) == 0) {
            saved_idx = i;
        }
    }
    if (saved_idx >= 0) {
        app->selected_device = saved_idx;
    } else if (app->selected_device < 0 || app->selected_device >= app->device_count) {
        app->selected_device = default_idx;
    }
    app->tray_dirty = true;
}

static void sync_languages_from_engine(tirava_app_t *app) {
    app->lang_count = 0;
    app->selected_lang = 0;
    if (!app->engine) return;

    uint32_t n = tirava_engine_lang_count(app->engine);
    if (n > MAX_LANGS) n = MAX_LANGS;
    for (uint32_t i = 0; i < n; i++) {
        const char *code = tirava_engine_lang(app->engine, i);
        snprintf(app->langs[i], sizeof app->langs[i], "%s", code ? code : "");
        app->lang_ptrs[i] = app->langs[i];
        if (app->saved_lang[0] && _stricmp(app->langs[i], app->saved_lang) == 0) {
            app->selected_lang = (int)i;
        }
        app->lang_count++;
    }
}

static void dict_reset_live_buf(tirava_app_t *app);

static bool reload_engine(tirava_app_t *app, cui_ctx *ui, bool show_toast) {
    if (app->engine) {
        tirava_engine_destroy(app->engine);
        app->engine = NULL;
    }
    tirava_audio_duck_end();
    if (app->dictation) {
        tirava_dictation_set_overlay(app->dictation, false, NULL, false, 0.0f);
        tirava_dictation_set_caption_bar(app->dictation, false, NULL);
    }
    dict_reset_live_buf(app);
    free(app->partial_open);
    app->partial_open = NULL;
    free(app->partial_tail);
    app->partial_tail = NULL;
    app->live_active = false;
    app->live_stopping = false;
    app->live_is_loopback = false;
    app->live_canceled = false;
    app->smart_hk_holding = false;
    app->wake_standby = false;
    app->wake_triggered = false;
    app->wake_strip_active = false;
    app->wake_heard_speech = false;
    app->pending_live_start = false;
    app->pending_live_loopback = false;
    app->pending_file_start = false;
    app->ptt_active = false;
    app->dictation_typing_active = false;
    app->dictation_clipboard_fallback = false;
    app->dictation_need_space = false;
    app->file_active = false;
    app->file_canceling = false;
    app->batch_active = false;
    app->batch_count = 0;
    app->batch_idx = 0;
    app->batch_done_count = 0;
    app->pending_engine_reload = false;
    app->status_error[0] = '\0';
    app->lang_count = 0;

    if (!file_exists_utf8(app->model_path)) {
        snprintf(app->status_error, sizeof app->status_error, "Model not found: %s", app->model_path);
        if (ui && show_toast) cui_toast(ui, "Model file not found", .description = app->model_path, .tone = CUI_TONE_WARNING);
        app->tray_dirty = true;
        return false;
    }
    if (!file_exists_utf8(app->vad_path)) {
        snprintf(app->status_error, sizeof app->status_error, "VAD model not found: %s", app->vad_path);
        if (ui && show_toast) cui_toast(ui, "Silero VAD not found", .description = app->vad_path, .tone = CUI_TONE_WARNING);
        app->tray_dirty = true;
        return false;
    }

    tirava_config_t cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.tirava_model_path = app->model_path;
    cfg.vad_model_path = app->vad_path;
    cfg.para_model_path = app->para_path[0] ? app->para_path : NULL;
    cfg.threads = app->threads;
    cfg.pin_pcores = app->pin_pcores;
    cfg.on_event_ready = wake_ui_cb;
    cfg.on_event_user = app;

    double t0 = tirava_sys_monotonic_sec();
    char err[512];
    err[0] = '\0';
    app->engine = tirava_engine_create(&cfg, err, sizeof err);
    app->model_load_ms = (tirava_sys_monotonic_sec() - t0) * 1000.0;

    if (!app->engine) {
        snprintf(app->status_error, sizeof app->status_error, "%s", err[0] ? err : "Failed to load model");
        if (ui && show_toast) cui_toast(ui, "Engine load failed", .description = app->status_error, .tone = CUI_TONE_DANGER);
        app->tray_dirty = true;
        return false;
    }

    sync_languages_from_engine(app);
    for (int i = 0; i < app->discovered_count; i++) {
        if (_stricmp(app->discovered_models[i], app->model_path) == 0) {
            app->selected_model_idx = i;
            break;
        }
    }
    if (ui && show_toast) {
        char desc[160];
        snprintf(desc, sizeof desc, "%s loaded in %.0f ms", path_basename(app->model_path), app->model_load_ms);
        cui_toast(ui, "Engine ready", .description = desc, .tone = CUI_TONE_SUCCESS);
    }
    if (app->wake_enabled && !app->screenshot_mode) {
        app->wake_rearm_pending = true;
    }
    app->tray_dirty = true;
    return true;
}

static uint32_t current_beam(const tirava_app_t *app) {
    return (app->quality_idx == 0) ? 1u : 4u;
}

static const char *current_lang(const tirava_app_t *app) {
    if (app->lang_count > 0 && app->selected_lang >= 0 && app->selected_lang < app->lang_count) {
        return app->lang_ptrs[app->selected_lang];
    }
    return "fa";
}

static bool get_settings_ini_path(wchar_t *out, size_t cap, bool ensure_dir) {
    wchar_t appdata[512];
    DWORD n = GetEnvironmentVariableW(L"APPDATA", appdata, 512);
    if (n == 0 || n >= 512) return false;
    wchar_t dir[640];
    _snwprintf(dir, 640, L"%s\\Tirava", appdata);
    dir[639] = L'\0';
    if (ensure_dir) {
        CreateDirectoryW(dir, NULL);
    }
    _snwprintf(out, cap, L"%s\\settings.ini", dir);
    out[cap - 1] = L'\0';
    return true;
}

static void write_ini_utf8(const wchar_t *ini, const wchar_t *sec, const wchar_t *key, const char *val) {
    wchar_t wval[1024];
    wval[0] = L'\0';
    if (val && val[0]) {
        utf8_to_wide(val, wval, 1024);
    }
    WritePrivateProfileStringW(sec, key, wval, ini);
}

static void read_ini_utf8(const wchar_t *ini, const wchar_t *sec, const wchar_t *key,
                          const char *def, char *out, size_t cap) {
    wchar_t wdef[1024];
    wchar_t wbuf[1024];
    wdef[0] = L'\0';
    if (def && def[0]) {
        utf8_to_wide(def, wdef, 1024);
    }
    GetPrivateProfileStringW(sec, key, wdef, wbuf, 1024, ini);
    wbuf[1023] = L'\0';
    if (!wide_to_utf8(wbuf, out, (int)cap)) {
        out[0] = '\0';
    }
}

static bool load_dark_theme_setting(void) {
    wchar_t ini[768];
    if (!get_settings_ini_path(ini, 768, false)) return true;
    if (GetFileAttributesW(ini) == INVALID_FILE_ATTRIBUTES) return true;
    return GetPrivateProfileIntW(L"UI", L"DarkTheme", 1, ini) != 0;
}

static cui_accent load_accent_setting(void) {
    wchar_t ini[768];
    if (!get_settings_ini_path(ini, 768, false)) return CUI_ACCENT_BLUE;
    if (GetFileAttributesW(ini) == INVALID_FILE_ATTRIBUTES) return CUI_ACCENT_BLUE;
    int acc = GetPrivateProfileIntW(L"UI", L"Accent", (INT)CUI_ACCENT_BLUE, ini);
    if (acc < 0 || acc >= (int)CUI_ACCENT_COUNT) acc = (int)CUI_ACCENT_BLUE;
    return (cui_accent)acc;
}

static bool is_corrupted_ansi_qmarks(const char *s) {
    if (!s || !s[0]) return false;
    bool saw_q = false;
    for (const char *p = s; *p; p++) {
        char c = *p;
        if (c == '?') {
            saw_q = true;
        } else if (c != ' ' && c != '\t' && c != '\r' && c != '\n' && c != ',' && c != ';') {
            return false;
        }
    }
    return saw_q;
}

static void ensure_ini_utf16_bom(const wchar_t *ini) {
    static const unsigned char kBom[2] = { 0xFFu, 0xFEu };
    HANDLE hf = CreateFileW(ini, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
            HANDLE nf = CreateFileW(ini, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
            if (nf != INVALID_HANDLE_VALUE) {
                DWORD written = 0;
                (void)WriteFile(nf, kBom, 2, &written, NULL);
                CloseHandle(nf);
            }
        }
        return;
    }

    unsigned char hdr[2] = { 0, 0 };
    DWORD got = 0;
    BOOL ok_hdr = ReadFile(hf, hdr, 2, &got, NULL);
    if (ok_hdr && got == 2 && hdr[0] == 0xFFu && hdr[1] == 0xFEu) {
        CloseHandle(hf);
        return;
    }

    LARGE_INTEGER fsz;
    if (!GetFileSizeEx(hf, &fsz) || fsz.QuadPart < 0 || fsz.QuadPart > 256 * 1024) {
        CloseHandle(hf);
        return;
    }
    size_t raw_len = (size_t)fsz.QuadPart;
    char *raw = NULL;
    if (raw_len > 0) {
        SetFilePointer(hf, 0, NULL, FILE_BEGIN);
        raw = (char *)malloc(raw_len + 1);
        if (!raw) {
            CloseHandle(hf);
            return;
        }
        DWORD total = 0;
        while (total < (DWORD)raw_len) {
            DWORD chunk = 0;
            if (!ReadFile(hf, raw + total, (DWORD)raw_len - total, &chunk, NULL) || chunk == 0) {
                free(raw);
                CloseHandle(hf);
                return;
            }
            total += chunk;
        }
        raw[raw_len] = '\0';
    }
    CloseHandle(hf);

    WritePrivateProfileStringW(NULL, NULL, NULL, ini);

    int wlen = 0;
    wchar_t *wbuf = NULL;
    if (raw && raw_len > 0) {
        wlen = MultiByteToWideChar(CP_ACP, 0, raw, (int)raw_len, NULL, 0);
        if (wlen > 0) {
            wbuf = (wchar_t *)malloc((size_t)wlen * sizeof(wchar_t));
            if (!wbuf || MultiByteToWideChar(CP_ACP, 0, raw, (int)raw_len, wbuf, wlen) <= 0) {
                free(wbuf);
                free(raw);
                return;
            }
        }
    }
    free(raw);

    wchar_t wtmp[780];
    int tn = _snwprintf(wtmp, 780, L"%s.tmp", ini);
    if (tn <= 0 || tn >= 780) {
        free(wbuf);
        return;
    }

    HANDLE tf = CreateFileW(wtmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (tf == INVALID_HANDLE_VALUE) {
        free(wbuf);
        return;
    }

    DWORD written = 0;
    bool write_ok = WriteFile(tf, kBom, 2, &written, NULL) && written == 2;
    if (write_ok && wbuf && wlen > 0) {
        DWORD total_bytes = (DWORD)((size_t)wlen * sizeof(wchar_t));
        DWORD sent = 0;
        const unsigned char *bp = (const unsigned char *)wbuf;
        while (sent < total_bytes) {
            DWORD w = 0;
            if (!WriteFile(tf, bp + sent, total_bytes - sent, &w, NULL) || w == 0) {
                write_ok = false;
                break;
            }
            sent += w;
        }
    }
    CloseHandle(tf);
    free(wbuf);

    if (write_ok) {
        if (!MoveFileExW(wtmp, ini, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            DeleteFileW(wtmp);
        }
    } else {
        DeleteFileW(wtmp);
    }

    WritePrivateProfileStringW(NULL, NULL, NULL, ini);
}

static void save_user_settings(const tirava_app_t *app) {
    wchar_t ini[768];
    if (!get_settings_ini_path(ini, 768, true)) return;
    ensure_ini_utf16_bom(ini);

    wchar_t buf[64];
    _snwprintf(buf, 64, L"%u", (unsigned)app->hotkey.mods);
    WritePrivateProfileStringW(L"Dictation", L"Mods", buf, ini);
    _snwprintf(buf, 64, L"%u", (unsigned)app->hotkey.vk);
    WritePrivateProfileStringW(L"Dictation", L"Vk", buf, ini);
    WritePrivateProfileStringW(L"Dictation", L"Enabled", app->hotkey.enabled ? L"1" : L"0", ini);
    WritePrivateProfileStringW(L"Dictation", L"TypeMode", (app->type_mode == TIRAVA_TYPE_CLIPBOARD_PASTE) ? L"1" : L"0", ini);
    WritePrivateProfileStringW(L"Dictation", L"SoundCue", app->sound_cue ? L"1" : L"0", ini);
    WritePrivateProfileStringW(L"Dictation", L"ShowOverlay", app->show_overlay ? L"1" : L"0", ini);
    WritePrivateProfileStringW(L"Dictation", L"ShowCaptionBar", app->show_caption_bar ? L"1" : L"0", ini);
    WritePrivateProfileStringW(L"Dictation", L"LiveType", app->live_type ? L"1" : L"0", ini);
    WritePrivateProfileStringW(L"Dictation", L"VoiceCommands", app->voice_commands ? L"1" : L"0", ini);
    WritePrivateProfileStringW(L"Dictation", L"CheckTextField", app->check_text_field ? L"1" : L"0", ini);
    _snwprintf(buf, 64, L"%d", app->trigger_mode);
    WritePrivateProfileStringW(L"Dictation", L"TriggerMode", buf, ini);
    _snwprintf(buf, 64, L"%d", (int)app->duck_mode);
    WritePrivateProfileStringW(L"Dictation", L"AudioDuckMode", buf, ini);
    _snwprintf(buf, 64, L"%d", (int)app->pill_pos);
    WritePrivateProfileStringW(L"Dictation", L"PillPos", buf, ini);
    _snwprintf(buf, 64, L"%d", app->batch_export_fmt);
    WritePrivateProfileStringW(L"File", L"BatchExportFmt", buf, ini);
    _snwprintf(buf, 64, L"%llu", (unsigned long long)app->total_words_all_time);
    WritePrivateProfileStringW(L"Stats", L"TotalWords", buf, ini);

    _snwprintf(buf, 64, L"%u", (unsigned)app->hotkey2.mods);
    WritePrivateProfileStringW(L"Dictation2", L"Mods", buf, ini);
    _snwprintf(buf, 64, L"%u", (unsigned)app->hotkey2.vk);
    WritePrivateProfileStringW(L"Dictation2", L"Vk", buf, ini);
    WritePrivateProfileStringW(L"Dictation2", L"Enabled", app->hotkey2.enabled ? L"1" : L"0", ini);
    write_ini_utf8(ini, L"Dictation2", L"Lang", app->hotkey2_lang);

    write_ini_utf8(ini, L"Engine", L"ModelPath", app->model_path);
    write_ini_utf8(ini, L"Engine", L"VadPath", app->vad_path);
    write_ini_utf8(ini, L"Engine", L"ParaPath", app->para_path);
    const char *save_lang = (app->lang_count > 0) ? current_lang(app) : (app->saved_lang[0] ? app->saved_lang : "fa");
    write_ini_utf8(ini, L"Engine", L"Lang", save_lang);
    if (app->device_count > 0 && app->selected_device >= 0 && app->selected_device < app->device_count) {
        write_ini_utf8(ini, L"Engine", L"DeviceName", app->devices[app->selected_device].name);
    }
    _snwprintf(buf, 64, L"%d", app->quality_idx);
    WritePrivateProfileStringW(L"Engine", L"QualityIdx", buf, ini);
    WritePrivateProfileStringW(L"Engine", L"LowCpu", app->low_cpu ? L"1" : L"0", ini);
    _snwprintf(buf, 64, L"%u", (unsigned)app->threads);
    WritePrivateProfileStringW(L"Engine", L"Threads", buf, ini);
    WritePrivateProfileStringW(L"Engine", L"PinPcores", app->pin_pcores ? L"1" : L"0", ini);

    WritePrivateProfileStringW(L"Wake", L"Enabled", app->wake_enabled ? L"1" : L"0", ini);
    write_ini_utf8(ini, L"Wake", L"Phrases", app->wake_phrases);
    _snwprintf(buf, 64, L"%d", app->wake_silence_mode);
    WritePrivateProfileStringW(L"Wake", L"AutoStop", buf, ini);

    WritePrivateProfileStringW(L"UI", L"DarkTheme", app->dark_theme ? L"1" : L"0", ini);
    _snwprintf(buf, 64, L"%d", app->accent_color);
    WritePrivateProfileStringW(L"UI", L"Accent", buf, ini);
    _snwprintf(buf, 64, L"%d", app->surface_style);
    WritePrivateProfileStringW(L"UI", L"SurfaceStyle", buf, ini);
    WritePrivateProfileStringW(L"UI", L"ShowTimestamps", app->show_timestamps ? L"1" : L"0", ini);
    WritePrivateProfileStringW(L"UI", L"AutoScroll", app->auto_scroll ? L"1" : L"0", ini);
}

static void load_user_settings(tirava_app_t *app) {
    app->hotkey.mods = TIRAVA_MOD_CONTROL | TIRAVA_MOD_SHIFT;
    app->hotkey.vk = VK_SPACE;
    app->hotkey.enabled = true;
    app->hotkey2.mods = 0;
    app->hotkey2.vk = VK_XBUTTON2;
    app->hotkey2.enabled = false;
    snprintf(app->hotkey2_lang, sizeof app->hotkey2_lang, "en");
    app->trigger_mode = 0;
    app->duck_mode = TIRAVA_DUCK_LOWER;
    app->pill_pos = TIRAVA_PILL_BOTTOM_CENTER;
    app->batch_export_fmt = 0;
    app->type_mode = TIRAVA_TYPE_UNICODE;
    app->sound_cue = true;
    app->show_overlay = true;
    app->show_caption_bar = true;
    app->live_type = true;
    app->voice_commands = false;
    app->check_text_field = true;
    app->auto_type_on_hotkey = true;
    app->quality_idx = 1;
    app->low_cpu = false;
    app->threads = 0;
    app->pin_pcores = true;
    app->dark_theme = true;
    app->accent_color = (int)CUI_ACCENT_BLUE;
    app->surface_style = 0;
    app->show_timestamps = true;
    app->auto_scroll = true;

    wchar_t ini[768];
    if (!get_settings_ini_path(ini, 768, false)) return;
    if (GetFileAttributesW(ini) == INVALID_FILE_ATTRIBUTES) return;

    app->hotkey.mods = (uint32_t)GetPrivateProfileIntW(L"Dictation", L"Mods", (INT)app->hotkey.mods, ini);
    app->hotkey.vk = (uint32_t)GetPrivateProfileIntW(L"Dictation", L"Vk", (INT)app->hotkey.vk, ini);
    app->hotkey.enabled = GetPrivateProfileIntW(L"Dictation", L"Enabled", 1, ini) != 0;
    app->type_mode = (GetPrivateProfileIntW(L"Dictation", L"TypeMode", 0, ini) == 1)
                     ? TIRAVA_TYPE_CLIPBOARD_PASTE : TIRAVA_TYPE_UNICODE;
    app->sound_cue = GetPrivateProfileIntW(L"Dictation", L"SoundCue", 1, ini) != 0;
    app->show_overlay = GetPrivateProfileIntW(L"Dictation", L"ShowOverlay", 1, ini) != 0;
    app->show_caption_bar = GetPrivateProfileIntW(L"Dictation", L"ShowCaptionBar", 1, ini) != 0;
    app->live_type = GetPrivateProfileIntW(L"Dictation", L"LiveType", 1, ini) != 0;
    app->voice_commands = GetPrivateProfileIntW(L"Dictation", L"VoiceCommands", 0, ini) != 0;
    app->check_text_field = GetPrivateProfileIntW(L"Dictation", L"CheckTextField", 1, ini) != 0;
    int tm_raw = GetPrivateProfileIntW(L"Dictation", L"TriggerMode", 0, ini);
    if (tm_raw < 0 || tm_raw > 2) tm_raw = 0;
    app->trigger_mode = tm_raw;
    int dm = GetPrivateProfileIntW(L"Dictation", L"AudioDuckMode", (INT)TIRAVA_DUCK_LOWER, ini);
    if (dm < 0 || dm > 2) dm = (int)TIRAVA_DUCK_LOWER;
    app->duck_mode = (tirava_duck_mode_t)dm;
    int pp = GetPrivateProfileIntW(L"Dictation", L"PillPos", (INT)TIRAVA_PILL_BOTTOM_CENTER, ini);
    if (pp < 0 || pp > 2) pp = (int)TIRAVA_PILL_BOTTOM_CENTER;
    app->pill_pos = (tirava_pill_pos_t)pp;
    int bf = GetPrivateProfileIntW(L"File", L"BatchExportFmt", 0, ini);
    if (bf < 0 || bf > 3) bf = 0;
    app->batch_export_fmt = bf;
    wchar_t wwords[64];
    GetPrivateProfileStringW(L"Stats", L"TotalWords", L"0", wwords, 64, ini);
    app->total_words_all_time = (uint64_t)_wcstoui64(wwords, NULL, 10);

    app->hotkey2.mods = (uint32_t)GetPrivateProfileIntW(L"Dictation2", L"Mods", 0, ini);
    app->hotkey2.vk = (uint32_t)GetPrivateProfileIntW(L"Dictation2", L"Vk", VK_XBUTTON2, ini);
    app->hotkey2.enabled = GetPrivateProfileIntW(L"Dictation2", L"Enabled", 0, ini) != 0;
    read_ini_utf8(ini, L"Dictation2", L"Lang", "en", app->hotkey2_lang, sizeof app->hotkey2_lang);

    char tmp[1024];
    read_ini_utf8(ini, L"Engine", L"ModelPath", "", tmp, sizeof tmp);
    if (tmp[0] && file_exists_utf8(tmp)) {
        snprintf(app->model_path, sizeof app->model_path, "%s", tmp);
    }
    read_ini_utf8(ini, L"Engine", L"VadPath", "", tmp, sizeof tmp);
    if (tmp[0] && file_exists_utf8(tmp)) {
        snprintf(app->vad_path, sizeof app->vad_path, "%s", tmp);
    }
    read_ini_utf8(ini, L"Engine", L"ParaPath", "", tmp, sizeof tmp);
    if (tmp[0] && file_exists_utf8(tmp)) {
        snprintf(app->para_path, sizeof app->para_path, "%s", tmp);
    }
    read_ini_utf8(ini, L"Engine", L"Lang", "", app->saved_lang, sizeof app->saved_lang);
    read_ini_utf8(ini, L"Engine", L"DeviceName", "", app->saved_device, sizeof app->saved_device);
    app->quality_idx = GetPrivateProfileIntW(L"Engine", L"QualityIdx", 1, ini) == 0 ? 0 : 1;
    app->low_cpu = GetPrivateProfileIntW(L"Engine", L"LowCpu", 0, ini) != 0;
    int raw_threads = GetPrivateProfileIntW(L"Engine", L"Threads", 0, ini);
    if (raw_threads < 0) raw_threads = 0;
    if (raw_threads > 64) raw_threads = 64;
    app->threads = (uint32_t)raw_threads;
    app->pin_pcores = GetPrivateProfileIntW(L"Engine", L"PinPcores", 1, ini) != 0;

    app->wake_enabled = GetPrivateProfileIntW(L"Wake", L"Enabled", 0, ini) != 0;
    read_ini_utf8(ini, L"Wake", L"Phrases", "hey tirava, \xD8\xA8\xD9\x86\xD9\x88\xDB\x8C\xD8\xB3",
                  app->wake_phrases, sizeof app->wake_phrases);
    bool repaired_wake = false;
    if (is_corrupted_ansi_qmarks(app->wake_phrases)) {
        snprintf(app->wake_phrases, sizeof app->wake_phrases, "hey tirava, \xD8\xA8\xD9\x86\xD9\x88\xDB\x8C\xD8\xB3");
        repaired_wake = true;
    }
    int wsm = GetPrivateProfileIntW(L"Wake", L"AutoStop", 1, ini);
    if (wsm < 0 || wsm > 3) wsm = 1;
    app->wake_silence_mode = wsm;

    app->dark_theme = GetPrivateProfileIntW(L"UI", L"DarkTheme", 1, ini) != 0;
    int acc = GetPrivateProfileIntW(L"UI", L"Accent", (INT)CUI_ACCENT_BLUE, ini);
    if (acc < 0 || acc >= (int)CUI_ACCENT_COUNT) acc = (int)CUI_ACCENT_BLUE;
    app->accent_color = acc;
    int ss = GetPrivateProfileIntW(L"UI", L"SurfaceStyle", 0, ini);
    if (ss < 0 || ss > 2) ss = 0;
    app->surface_style = ss;
    app->show_timestamps = GetPrivateProfileIntW(L"UI", L"ShowTimestamps", 1, ini) != 0;
    app->auto_scroll = GetPrivateProfileIntW(L"UI", L"AutoScroll", 1, ini) != 0;

    if (repaired_wake) {
        save_user_settings(app);
    }
}

static void on_global_hotkey(int slot, bool is_release, void *user) {
    tirava_app_t *app = (tirava_app_t *)user;
    if (!app || slot < 0 || slot >= TIRAVA_HOTKEY_SLOTS) return;
    LONG bit = (slot == 1 ? 2 : 0) + (is_release ? 1 : 0);
    InterlockedOr(&app->hk_events, (LONG)(1u << bit));
    HWND hwnd = app_get_hwnd(app);
    if (hwnd) {
        PostMessageW(hwnd, WM_TIRAVA_WAKE, 0, 0);
    }
}

static void apply_dictation_slot(tirava_app_t *app, int slot, cui_ctx *ui, bool show_toast) {
    tirava_hotkey_t *hk = (slot == 1) ? &app->hotkey2 : &app->hotkey;
    bool *reg = (slot == 1) ? &app->hotkey2_registered : &app->hotkey_registered;
    char *err = (slot == 1) ? app->hotkey2_err : app->hotkey_err;
    size_t err_sz = (slot == 1) ? sizeof app->hotkey2_err : sizeof app->hotkey_err;

    err[0] = '\0';
    if (!app->dictation) {
        *reg = false;
        return;
    }
    bool ok = tirava_dictation_set_hotkey_slot(app->dictation, slot, hk, err, err_sz);
    *reg = tirava_dictation_is_slot_registered(app->dictation, slot);
    if (ui && show_toast) {
        if (!ok) {
            cui_toast(ui, "Shortcut conflict", .description = err[0] ? err : "Could not register hotkey.", .tone = CUI_TONE_DANGER);
        } else if (hk->enabled) {
            char label[96];
            tirava_dictation_format_hotkey(hk, label, sizeof label);
            cui_toast(ui, (slot == 1) ? "Secondary shortcut active" : "Global shortcut active",
                      .description = label, .tone = CUI_TONE_SUCCESS);
        } else {
            cui_toast(ui, (slot == 1) ? "Secondary shortcut disabled" : "Global dictation disabled",
                      .tone = CUI_TONE_INFO);
        }
    }
    app->tray_dirty = true;
}

static void apply_dictation_hotkey(tirava_app_t *app, cui_ctx *ui, bool show_toast) {
    apply_dictation_slot(app, 0, ui, show_toast);
}

static bool starts_with_no_space_punct(const char *s) {
    if (!s || !s[0]) return true;
    unsigned char c = (unsigned char)s[0];
    if (c == '\n' || c == '.' || c == ',' || c == '!' || c == '?' || c == ';' || c == ':' || c == ')') {
        return true;
    }
    /* UTF-8 Persian/Arabic comma (U+060C: D8 8C), semicolon (U+061B: D8 9B), question mark (U+061F: D8 9F) */
    if (c == 0xD8 && s[1] != '\0') {
        unsigned char c2 = (unsigned char)s[1];
        if (c2 == 0x8C || c2 == 0x9B || c2 == 0x9F) return true;
    }
    return false;
}

static void dict_reset_live_buf(tirava_app_t *app) {
    app->dict_typed_len = 0;
    app->dict_target_hwnd = NULL;
}

/* ------------------------------------------------------------------------ */
/* Voice Commands & Spoken Punctuation (Persian & English)                  */
/* ------------------------------------------------------------------------ */

typedef struct vc_token {
    size_t start;
    size_t end;
} vc_token_t;

static bool vc_is_rtl_punct_lang(const char *lang) {
    if (!lang || !lang[0]) return false;
    return (_strnicmp(lang, "fa", 2) == 0 || _strnicmp(lang, "ar", 2) == 0);
}

static bool vc_norm_equals(const uint32_t *a, size_t an, const uint32_t *b, size_t bn) {
    if (an != bn) return false;
    for (size_t i = 0; i < an; i++) {
        if (a[i] != b[i]) return false;
    }
    return true;
}

static bool vc_buf_reserve(char **buf, size_t *cap, size_t needed) {
    if (*cap >= needed) return true;
    size_t ncap = (*cap > 0) ? *cap : 128;
    while (ncap < needed) ncap *= 2;
    char *nb = (char *)realloc(*buf, ncap);
    if (!nb) return false;
    *buf = nb;
    *cap = ncap;
    return true;
}

static void vc_buf_append(char **buf, size_t *len, size_t *cap, const char *s, size_t n) {
    if (n == 0) return;
    if (!vc_buf_reserve(buf, cap, *len + n + 1)) return;
    memcpy(*buf + *len, s, n);
    *len += n;
    (*buf)[*len] = '\0';
}

static void vc_buf_trim_trailing_spaces(char *buf, size_t *len) {
    while (*len > 0 && (buf[*len - 1] == ' ' || buf[*len - 1] == '\t')) {
        (*len)--;
    }
    if (buf) buf[*len] = '\0';
}

static bool vc_buf_pop_last_word(char *buf, size_t *len) {
    if (!buf || *len == 0) return false;
    size_t p = *len;
    while (p > 0 && (buf[p - 1] == ' ' || buf[p - 1] == '\t' || buf[p - 1] == '\n' || buf[p - 1] == '\r')) {
        p--;
    }
    if (p == 0) {
        *len = 0;
        buf[0] = '\0';
        return false;
    }
    while (p > 0 && buf[p - 1] != ' ' && buf[p - 1] != '\t' && buf[p - 1] != '\n' && buf[p - 1] != '\r') {
        p--;
    }
    while (p > 0 && (buf[p - 1] == ' ' || buf[p - 1] == '\t')) {
        p--;
    }
    *len = p;
    buf[p] = '\0';
    return true;
}

static const tirava_voice_cmd_t *vc_match_tokens(const tirava_voice_cmd_list_t *cmds,
                                             const char *src, const vc_token_t *toks, size_t span_n) {
    if (!cmds || cmds->count <= 0) return NULL;
    uint32_t norm_buf[128];
    size_t span_bytes = toks[span_n - 1].end - toks[0].start;
    size_t nlen = normalize_wake_str(src + toks[0].start, span_bytes, norm_buf, NULL, 128);
    if (nlen == 0) return NULL;

    uint32_t rule_buf[128];
    for (int r = 0; r < cmds->count; r++) {
        const tirava_voice_cmd_t *item = &cmds->items[r];
        if (!item->enabled || !item->phrase[0]) continue;
        size_t rlen = normalize_wake_str(item->phrase, strlen(item->phrase), rule_buf, NULL, 128);
        if (rlen > 0 && vc_norm_equals(norm_buf, nlen, rule_buf, rlen)) {
            return item;
        }
    }
    return NULL;
}

static void vc_escape_text(const char *src, char *dst, size_t cap) {
    if (!dst || cap == 0) return;
    dst[0] = '\0';
    if (!src) return;
    size_t out = 0;
    for (size_t i = 0; src[i] != '\0' && out + 1 < cap; i++) {
        char c = src[i];
        if ((c == '\n' || c == '\t' || c == '\\') && out + 2 < cap) {
            dst[out++] = '\\';
            dst[out++] = (c == '\n') ? 'n' : (c == '\t') ? 't' : '\\';
        } else {
            dst[out++] = c;
        }
    }
    dst[out] = '\0';
}

static void vc_format_badge(const tirava_voice_cmd_t *c, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!c) return;
    if (c->kind == TIRAVA_VCMD_DEL_WORD) {
        snprintf(out, cap, "Del word");
        return;
    }
    if (c->kind == TIRAVA_VCMD_DEL_SEG) {
        snprintf(out, cap, "Del line");
        return;
    }
    const char *o = c->ins_other;
    const char *f = c->ins_fa;
    if (strcmp(o, "\n\n") == 0 && strcmp(f, "\n\n") == 0) {
        snprintf(out, cap, "\xE2\x86\xB5\xE2\x86\xB5");
        return;
    }
    if (strcmp(o, "\n") == 0 && strcmp(f, "\n") == 0) {
        snprintf(out, cap, "\xE2\x86\xB5");
        return;
    }
    if (f[0] && o[0] && strcmp(f, o) != 0) {
        snprintf(out, cap, "%s / %s", f, o);
        return;
    }
    char esc[96];
    vc_escape_text(o[0] ? o : f, esc, sizeof esc);
    size_t elen = strlen(esc);
    if (elen > 16) {
        size_t cut = 14;
        while (cut > 0 && ((unsigned char)esc[cut] & 0xC0u) == 0x80u) cut--;
        esc[cut] = '\0';
        snprintf(out, cap, "%s\xE2\x80\xA6", esc);
    } else {
        snprintf(out, cap, "%s", esc);
    }
}

static void apply_voice_commands(const tirava_voice_cmd_list_t *cmds,
                                 const char *utf8_in, const char *lang, bool allow_cross_seg_deletes,
                                 char **out_utf8, int *out_del_words, bool *out_del_seg) {
    if (out_utf8) *out_utf8 = NULL;
    if (out_del_words) *out_del_words = 0;
    if (out_del_seg) *out_del_seg = false;
    if (!cmds || cmds->count <= 0 || !utf8_in || !utf8_in[0]) return;

    size_t in_len = strlen(utf8_in);
    size_t tok_cap = 32;
    size_t tok_count = 0;
    vc_token_t *toks = (vc_token_t *)malloc(tok_cap * sizeof(vc_token_t));
    if (!toks) return;

    size_t pos = 0;
    while (pos < in_len) {
        while (pos < in_len && (utf8_in[pos] == ' ' || utf8_in[pos] == '\t' || utf8_in[pos] == '\r' || utf8_in[pos] == '\n')) {
            pos++;
        }
        if (pos >= in_len) break;
        size_t start = pos;
        while (pos < in_len && utf8_in[pos] != ' ' && utf8_in[pos] != '\t' && utf8_in[pos] != '\r' && utf8_in[pos] != '\n') {
            pos++;
        }
        if (tok_count == tok_cap) {
            size_t ncap = tok_cap * 2;
            vc_token_t *nt = (vc_token_t *)realloc(toks, ncap * sizeof(vc_token_t));
            if (!nt) {
                free(toks);
                return;
            }
            toks = nt;
            tok_cap = ncap;
        }
        toks[tok_count].start = start;
        toks[tok_count].end = pos;
        tok_count++;
    }

    char *out = NULL;
    size_t out_len = 0;
    size_t out_cap = 0;
    bool suppress_space = true;
    bool use_fa = vc_is_rtl_punct_lang(lang);
    int del_words = 0;
    bool del_seg = false;

    size_t i = 0;
    while (i < tok_count) {
        const tirava_voice_cmd_t *matched = NULL;
        size_t matched_len = 0;
        size_t max_span = tok_count - i;
        if (max_span > 6) max_span = 6;
        for (size_t span = max_span; span >= 1; span--) {
            matched = vc_match_tokens(cmds, utf8_in, &toks[i], span);
            if (matched) {
                matched_len = span;
                break;
            }
        }

        if (matched) {
            if (matched->kind == TIRAVA_VCMD_INSERT) {
                const char *ins = (use_fa && matched->ins_fa[0]) ? matched->ins_fa : matched->ins_other;
                if (matched->no_space_before && out) {
                    vc_buf_trim_trailing_spaces(out, &out_len);
                } else if (!matched->no_space_before && out_len > 0 && !suppress_space) {
                    vc_buf_append(&out, &out_len, &out_cap, " ", 1);
                }
                vc_buf_append(&out, &out_len, &out_cap, ins, strlen(ins));
                suppress_space = matched->no_space_after;
            } else if (matched->kind == TIRAVA_VCMD_DEL_SEG) {
                if (out_len > 0) {
                    out_len = 0;
                    if (out) out[0] = '\0';
                } else if (allow_cross_seg_deletes) {
                    del_seg = true;
                    del_words = 0;
                }
                suppress_space = true;
            } else if (matched->kind == TIRAVA_VCMD_DEL_WORD) {
                if (out_len > 0 && vc_buf_pop_last_word(out, &out_len)) {
                    suppress_space = (out_len == 0 || out[out_len - 1] == '\n' || out[out_len - 1] == '(');
                } else if (allow_cross_seg_deletes) {
                    del_words++;
                    suppress_space = true;
                }
            }
            i += matched_len;
            continue;
        }

        const char *tp = utf8_in + toks[i].start;
        size_t tl = toks[i].end - toks[i].start;
        if (out_len > 0 && !suppress_space && !starts_with_no_space_punct(tp)) {
            vc_buf_append(&out, &out_len, &out_cap, " ", 1);
        }
        vc_buf_append(&out, &out_len, &out_cap, tp, tl);
        suppress_space = false;
        i++;
    }

    free(toks);
    if (out_len > 0 && out) {
        vc_buf_trim_trailing_spaces(out, &out_len);
    }
    if (out && out_len > 0 && out_utf8) {
        *out_utf8 = out;
    } else {
        free(out);
    }
    if (out_del_words) *out_del_words = del_words;
    if (out_del_seg) *out_del_seg = del_seg;
}

static size_t count_backspaces_utf8(const char *s) {
    if (!s || !s[0]) return 0;
    size_t count = 0;
    size_t pos = 0;
    while (s[pos] != '\0') {
        uint32_t cp = utf8_decode_next(s, &pos);
        if (cp == 0) break;
        count++;
    }
    return count;
}

static size_t count_typed_backspaces(const tirava_app_t *app) {
    size_t bs = 0;
    for (int i = 0; i < app->dict_typed_len; i++) {
        wchar_t u = app->dict_typed_w[i];
        if (!(u >= 0xDC00 && u <= 0xDFFF)) {
            bs++;
        }
    }
    return bs;
}

static void flush_live_typed_for_undo(tirava_app_t *app) {
    if (app->dict_typed_len <= 0) return;
    if (app->dictation_typing_active && !app->dictation_clipboard_fallback) {
        size_t bs = count_typed_backspaces(app);
        if (bs > 0) {
            tirava_dictation_apply_delta(bs, NULL, app->type_mode);
        }
    }
    app->dict_typed_len = 0;
}

static void undo_last_segment(tirava_app_t *app) {
    if (app->seg_count <= app->session_start_seg) return;
    segment_t *seg = &app->segments[app->seg_count - 1];
    size_t bs = count_backspaces_utf8(seg->text);
    bool had_sep_space = (app->seg_count - 1 > app->session_start_seg) &&
                         seg->text && !starts_with_no_space_punct(seg->text);
    if (app->dictation_typing_active && !app->dictation_clipboard_fallback && (bs > 0 || had_sep_space)) {
        tirava_dictation_apply_delta(bs + (had_sep_space ? 1 : 0), NULL, app->type_mode);
    }
    size_t wc = (size_t)count_words_utf8(seg->text);
    if (app->total_words >= wc) {
        app->total_words -= wc;
    } else {
        app->total_words = 0;
    }
    free(seg->text);
    seg->text = NULL;
    app->seg_count--;
    rebuild_plain_text(app);
    app->dictation_need_space = (app->seg_count > app->session_start_seg);
    app->tray_dirty = true;
}

static void undo_last_words(tirava_app_t *app, int count) {
    while (count > 0 && app->seg_count > app->session_start_seg) {
        segment_t *seg = &app->segments[app->seg_count - 1];
        if (!seg->text || !seg->text[0]) {
            undo_last_segment(app);
            count--;
            continue;
        }
        size_t len = strlen(seg->text);
        size_t end = len;
        while (end > 0 && (seg->text[end - 1] == ' ' || seg->text[end - 1] == '\t' ||
                           seg->text[end - 1] == '\n' || seg->text[end - 1] == '\r')) {
            end--;
        }
        size_t cut = end;
        while (cut > 0 && seg->text[cut - 1] != ' ' && seg->text[cut - 1] != '\t' &&
               seg->text[cut - 1] != '\n' && seg->text[cut - 1] != '\r') {
            cut--;
        }
        while (cut > 0 && (seg->text[cut - 1] == ' ' || seg->text[cut - 1] == '\t')) {
            cut--;
        }
        if (cut == 0) {
            undo_last_segment(app);
            count--;
            continue;
        }
        size_t removed_bs = count_backspaces_utf8(seg->text + cut);
        seg->text[cut] = '\0';
        if (app->total_words > 0) app->total_words--;
        rebuild_plain_text(app);
        if (app->dictation_typing_active && !app->dictation_clipboard_fallback && removed_bs > 0) {
            tirava_dictation_apply_delta(removed_bs, NULL, app->type_mode);
        }
        app->dictation_need_space = true;
        app->tray_dirty = true;
        count--;
    }
}

static bool text_ends_no_space_after(const char *s) {
    if (!s || !s[0]) return false;
    size_t len = strlen(s);
    char c = s[len - 1];
    return (c == '\n' || c == '(');
}

static char *join_session_text(const tirava_app_t *app) {
    if (app->seg_count <= app->session_start_seg) return NULL;
    char *out = NULL;
    size_t out_len = 0;
    size_t out_cap = 0;
    bool suppress_space = true;
    for (size_t i = app->session_start_seg; i < app->seg_count; i++) {
        const char *t = app->segments[i].text;
        if (!t || !t[0]) continue;
        if (out_len > 0 && !suppress_space && !starts_with_no_space_punct(t)) {
            vc_buf_append(&out, &out_len, &out_cap, " ", 1);
        }
        vc_buf_append(&out, &out_len, &out_cap, t, strlen(t));
        suppress_space = text_ends_no_space_after(t);
    }
    return out;
}

static char *join_partial_words(const tirava_word_list_t *open, const tirava_word_list_t *tail, bool *out_first_join) {
    if (out_first_join) *out_first_join = false;
    bool has_open = (open && open->count > 0);
    bool has_tail = (tail && tail->count > 0);
    if (!has_open && !has_tail) return NULL;

    if (out_first_join) {
        *out_first_join = has_open ? open->items[0].join : tail->items[0].join;
    }

    char *s_open = has_open ? join_word_list(open) : NULL;
    char *s_tail = has_tail ? join_word_list(tail) : NULL;
    if (s_open && !s_tail) return s_open;
    if (!s_open && s_tail) return s_tail;
    if (!s_open && !s_tail) return NULL;

    bool sep = !tail->items[0].join && tail->items[0].text && tail->items[0].text[0] != '\n';
    size_t l1 = strlen(s_open);
    size_t l2 = strlen(s_tail);
    char *out = (char *)malloc(l1 + (sep ? 1 : 0) + l2 + 1);
    if (out) {
        memcpy(out, s_open, l1);
        size_t pos = l1;
        if (sep) out[pos++] = ' ';
        memcpy(out + pos, s_tail, l2 + 1);
    }
    free(s_open);
    free(s_tail);
    return out;
}

static void dictation_sync_text(tirava_app_t *app, const char *utf8_text, bool first_word_join, bool is_commit) {
    if (!utf8_text || !utf8_text[0]) {
        if (is_commit) {
            app->dict_typed_len = 0;
        }
        return;
    }

    HWND fg = GetForegroundWindow();
    if (!fg || fg == app->hwnd) {
        if (is_commit) {
            app->dict_typed_len = 0;
            app->dictation_need_space = true;
        }
        return;
    }

    if (app->dict_target_hwnd != fg) {
        app->dict_typed_len = 0;
        app->dict_target_hwnd = fg;
    }

    bool add_space = app->dictation_need_space &&
                     !first_word_join &&
                     !starts_with_no_space_punct(utf8_text);

    char *full_utf8 = NULL;
    const char *src_utf8 = utf8_text;
    if (add_space) {
        size_t len = strlen(utf8_text);
        full_utf8 = (char *)malloc(len + 2);
        if (!full_utf8) return;
        full_utf8[0] = ' ';
        memcpy(full_utf8 + 1, utf8_text, len + 1);
        src_utf8 = full_utf8;
    }

    int needed_w = MultiByteToWideChar(CP_UTF8, 0, src_utf8, -1, NULL, 0);
    if (needed_w <= 0) {
        free(full_utf8);
        return;
    }
    wchar_t *target_w = (wchar_t *)malloc((size_t)needed_w * sizeof(wchar_t));
    if (!target_w) {
        free(full_utf8);
        return;
    }
    if (MultiByteToWideChar(CP_UTF8, 0, src_utf8, -1, target_w, needed_w) <= 0) {
        free(target_w);
        free(full_utf8);
        return;
    }
    free(full_utf8);
    int target_len = needed_w - 1;

    int lcp = 0;
    int max_lcp = (app->dict_typed_len < target_len) ? app->dict_typed_len : target_len;
    while (lcp < max_lcp && app->dict_typed_w[lcp] == target_w[lcp]) {
        lcp++;
    }
    /* Never split a UTF-16 surrogate pair. */
    if (lcp > 0 && target_w[lcp - 1] >= 0xD800 && target_w[lcp - 1] <= 0xDBFF) {
        lcp--;
    }

    size_t backspaces = 0;
    for (int i = lcp; i < app->dict_typed_len; i++) {
        wchar_t u = app->dict_typed_w[i];
        if (!(u >= 0xDC00 && u <= 0xDFFF)) {
            backspaces++;
        }
    }

    char *suffix_utf8 = NULL;
    int suffix_w_len = target_len - lcp;
    if (suffix_w_len > 0) {
        int needed_u8 = WideCharToMultiByte(CP_UTF8, 0, target_w + lcp, suffix_w_len, NULL, 0, NULL, NULL);
        if (needed_u8 > 0) {
            suffix_utf8 = (char *)malloc((size_t)needed_u8 + 1);
            if (suffix_utf8) {
                WideCharToMultiByte(CP_UTF8, 0, target_w + lcp, suffix_w_len, suffix_utf8, needed_u8, NULL, NULL);
                suffix_utf8[needed_u8] = '\0';
            }
        }
    }

    if (backspaces > 0 || (suffix_utf8 && suffix_utf8[0] != '\0')) {
        tirava_dictation_apply_delta(backspaces, suffix_utf8, app->type_mode);
    }
    free(suffix_utf8);

    if (is_commit) {
        app->dict_typed_len = 0;
        app->dictation_need_space = true;
    } else {
        if (app->dict_typed_cap < target_len + 1) {
            int new_cap = (app->dict_typed_cap > 0) ? app->dict_typed_cap : 128;
            while (new_cap < target_len + 1) new_cap *= 2;
            wchar_t *nb = (wchar_t *)realloc(app->dict_typed_w, (size_t)new_cap * sizeof(wchar_t));
            if (nb) {
                app->dict_typed_w = nb;
                app->dict_typed_cap = new_cap;
            }
        }
        if (app->dict_typed_cap >= target_len + 1) {
            memcpy(app->dict_typed_w, target_w, (size_t)(target_len + 1) * sizeof(wchar_t));
            app->dict_typed_len = target_len;
        }
    }

    free(target_w);
}

static bool engine_has_lang(const tirava_app_t *app, const char *code) {
    if (!code || !code[0]) return false;
    for (int i = 0; i < app->lang_count; i++) {
        if (_stricmp(app->langs[i], code) == 0) return true;
    }
    return false;
}

static void cancel_wake_standby(tirava_app_t *app) {
    if (app->wake_standby && app->engine) {
        tirava_engine_cancel(app->engine);
    }
}

static void start_wake_standby(tirava_app_t *app, cui_ctx *ui) {
    if (!app->wake_enabled || !app->engine || app->live_active || app->file_active ||
        app->screenshot_mode || !app->wake_phrases[0]) {
        return;
    }
    if (tirava_engine_is_busy(app->engine)) {
        app->wake_rearm_pending = true;
        return;
    }

    const char *use_lang = current_lang(app);
    tirava_live_opts_t opts;
    memset(&opts, 0, sizeof opts);
    opts.lang = use_lang;
    opts.device_index = (app->device_count > 0 && app->selected_device >= 0 && app->selected_device < app->device_count)
                        ? (int32_t)app->devices[app->selected_device].index
                        : -1;
    opts.beam = 1u;
    opts.low_cpu = true;

    char err[512];
    err[0] = '\0';
    if (!tirava_engine_start_live(app->engine, &opts, err, sizeof err)) {
        app->wake_enabled = false;
        app->wake_rearm_pending = false;
        if (ui) cui_toast(ui, "Wake Phrase disabled", .description = err, .tone = CUI_TONE_WARNING);
        app->tray_dirty = true;
        return;
    }

    app->live_active = true;
    app->live_stopping = false;
    app->wake_standby = true;
    app->wake_triggered = false;
    app->wake_strip_active = false;
    app->wake_heard_speech = false;
    app->dictation_typing_active = false;
    app->ptt_active = false;
    snprintf(app->active_live_lang, sizeof app->active_live_lang, "%s", use_lang);
    app->tray_dirty = true;
}

static void promote_wake_to_dictation(tirava_app_t *app) {
    double now = tirava_sys_monotonic_sec();
    app->wake_standby = false;
    app->wake_triggered = true;
    app->wake_strip_active = true;
    app->wake_heard_speech = false;
    app->wake_last_activity_sec = now;
    app->live_start_sec = now;
    app->last_pill_tick = 0.0;
    app->session_start_seg = app->seg_count;
    app->has_eou = false;
    app->dictation_need_space = false;
    dict_reset_live_buf(app);
    app->dictation_typing_active = app->auto_type_on_hotkey;
    app->dictation_clipboard_fallback = (app->dictation_typing_active && app->check_text_field)
        ? (tirava_check_text_focus(app_get_hwnd(app)) == TIRAVA_FOCUS_NONE)
        : false;
    app->ptt_active = false;
    memset(app->wave_peaks, 0, sizeof app->wave_peaks);
    tirava_audio_duck_begin(app->duck_mode);

    if (app->sound_cue) {
        tirava_dictation_play_cue(true);
    }
    HWND my_hwnd = app_get_hwnd(app);
    if (app->show_overlay && (GetForegroundWindow() != my_hwnd || !app->window_visible)) {
        char ov_label[96];
        snprintf(ov_label, sizeof ov_label,
                 app->dictation_clipboard_fallback ? "Listening (%s) \xC2\xB7 Copy" : "Listening (%s)...",
                 app->active_live_lang[0] ? app->active_live_lang : current_lang(app));
        tirava_dictation_set_overlay(app->dictation, true, ov_label, true, 0.08f);
    }
    app->tray_dirty = true;
}

static void stop_live(tirava_app_t *app, bool via_hotkey) {
    if (!app->engine || !app->live_active || app->wake_standby || app->live_stopping) return;
    if (app->sound_cue && (via_hotkey || app->dictation_typing_active)) {
        tirava_dictation_play_cue(false);
    }
    if (app->show_overlay && (app->dictation_typing_active || !app->window_visible)) {
        tirava_dictation_set_overlay(app->dictation, true, "Finalizing...", false, 0.0f);
    }
    tirava_engine_stop_live(app->engine);
    app->live_stopping = true;
    app->ptt_active = false;
    app->tray_dirty = true;
}

static void update_caption_bar_from_state(tirava_app_t *app, const char *partial_override) {
    if (!app->live_is_loopback || !app->show_caption_bar || !app->dictation) return;
    char buf[768];
    buf[0] = '\0';
    size_t pos = 0;
    if (app->seg_count > app->session_start_seg) {
        const char *prev = app->segments[app->seg_count - 1].text;
        if (prev && prev[0]) {
            int n = snprintf(buf, sizeof buf, "%s", prev);
            if (n > 0) pos = ((size_t)n < sizeof buf) ? (size_t)n : (sizeof buf - 1);
        }
    }
    const char *p1 = partial_override ? partial_override : app->partial_open;
    const char *p2 = partial_override ? NULL : app->partial_tail;
    if (p1 && p1[0] && pos + 2 < sizeof buf) {
        if (pos > 0) buf[pos++] = ' ';
        int n = snprintf(buf + pos, sizeof buf - pos, "%s", p1);
        if (n > 0) pos += ((size_t)n < sizeof buf - pos) ? (size_t)n : (sizeof buf - pos - 1);
    }
    if (p2 && p2[0] && pos + 2 < sizeof buf) {
        if (pos > 0) buf[pos++] = ' ';
        (void)snprintf(buf + pos, sizeof buf - pos, "%s", p2);
    }
    if (buf[0]) {
        tirava_dictation_set_caption_bar(app->dictation, true, buf);
    }
}

static void cancel_live_recording(tirava_app_t *app, cui_ctx *ui) {
    if (!app->engine || !app->live_active || app->wake_standby || app->live_stopping) return;
    if (app->dictation_typing_active && !app->dictation_clipboard_fallback && app->dict_typed_len > 0) {
        flush_live_typed_for_undo(app);
    }
    app->live_canceled = true;
    app->live_stopping = true;
    app->ptt_active = false;
    app->smart_hk_holding = false;
    if (app->sound_cue && !app->live_is_loopback) {
        tirava_dictation_play_cue(false);
    }
    if (app->dictation) {
        tirava_dictation_set_overlay(app->dictation, false, NULL, false, 0.0f);
        tirava_dictation_set_caption_bar(app->dictation, false, NULL);
    }
    tirava_engine_cancel(app->engine);
    app->tray_dirty = true;
    if (ui) cui_toast(ui, "Recording canceled", .tone = CUI_TONE_INFO);
}

static void start_live_with_lang_ex(tirava_app_t *app, cui_ctx *ui, bool via_hotkey,
                                    const char *lang_override, bool is_ptt, int slot, bool loopback) {
    if (!app->engine) {
        if (ui) cui_toast(ui, "Load a model first", .tone = CUI_TONE_WARNING);
        return;
    }
    if (app->wake_standby) {
        app->pending_live_start = true;
        app->pending_live_via_hotkey = via_hotkey;
        app->pending_live_ptt = is_ptt;
        app->pending_live_loopback = loopback;
        app->pending_live_slot = slot;
        snprintf(app->pending_live_lang, sizeof app->pending_live_lang, "%s",
                 (lang_override && lang_override[0]) ? lang_override : "");
        tirava_engine_cancel(app->engine);
        return;
    }
    if (app->live_active || tirava_engine_is_busy(app->engine)) return;

    const char *use_lang = (lang_override && lang_override[0]) ? lang_override : current_lang(app);
    if (lang_override && lang_override[0] && !engine_has_lang(app, lang_override)) {
        char msg[128];
        snprintf(msg, sizeof msg, "Model lacks '%s' \xE2\x80\x94 load a multilingual pack (e.g. en-fa.tzf)", lang_override);
        if (ui) cui_toast(ui, "Language not in active model", .description = msg, .tone = CUI_TONE_WARNING);
        if (app->tray && !app->window_visible) tirava_tray_notify(app->tray, "Tirava", msg);
        return;
    }

    tirava_live_opts_t opts;
    memset(&opts, 0, sizeof opts);
    opts.lang = use_lang;
    opts.device_index = (app->device_count > 0 && app->selected_device >= 0 && app->selected_device < app->device_count)
                        ? (int32_t)app->devices[app->selected_device].index
                        : -1;
    opts.beam = current_beam(app);
    opts.low_cpu = app->low_cpu;
    opts.loopback = loopback;

    char err[512];
    err[0] = '\0';
    if (!tirava_engine_start_live(app->engine, &opts, err, sizeof err)) {
        if (ui) cui_toast(ui, "Could not start recording", .description = err, .tone = CUI_TONE_DANGER);
        return;
    }

    if (!loopback) {
        tirava_audio_duck_begin(app->duck_mode);
    }

    app->live_active = true;
    app->live_stopping = false;
    app->live_canceled = false;
    app->live_is_loopback = loopback;
    app->wake_standby = false;
    app->wake_triggered = false;
    app->wake_strip_active = false;
    app->live_start_sec = tirava_sys_monotonic_sec();
    app->last_pill_tick = 0.0;
    app->session_start_seg = app->seg_count;
    snprintf(app->active_live_lang, sizeof app->active_live_lang, "%s", use_lang);
    app->has_eou = false;
    app->dictation_need_space = false;
    dict_reset_live_buf(app);
    app->dictation_typing_active = (!loopback && via_hotkey) ? app->auto_type_on_hotkey : false;
    app->dictation_clipboard_fallback = (app->dictation_typing_active && app->check_text_field)
        ? (tirava_check_text_focus(app_get_hwnd(app)) == TIRAVA_FOCUS_NONE)
        : false;
    app->ptt_active = is_ptt;
    app->ptt_slot = slot;
    app->ptt_vk = (slot == 1) ? app->hotkey2.vk : app->hotkey.vk;
    memset(app->wave_peaks, 0, sizeof app->wave_peaks);
    app->tray_dirty = true;

    if (loopback) {
        if (app->show_caption_bar && app->dictation) {
            tirava_dictation_set_caption_bar(app->dictation, true, "Listening to system audio...");
        }
    } else if (via_hotkey) {
        if (app->sound_cue) tirava_dictation_play_cue(true);
        if (app->show_overlay && (GetForegroundWindow() != app_get_hwnd(app) || !app->window_visible)) {
            char ov_label[96];
            snprintf(ov_label, sizeof ov_label,
                     app->dictation_clipboard_fallback ? "Listening (%s) \xC2\xB7 Copy" : "Listening (%s)...",
                     opts.lang);
            tirava_dictation_set_overlay(app->dictation, true, ov_label, true, 0.08f);
        }
    }
}

static void start_live_with_lang(tirava_app_t *app, cui_ctx *ui, bool via_hotkey,
                                 const char *lang_override, bool is_ptt, int slot) {
    start_live_with_lang_ex(app, ui, via_hotkey, lang_override, is_ptt, slot, false);
}

static void toggle_live(tirava_app_t *app, cui_ctx *ui, bool via_hotkey) {
    if (app->live_active && !app->wake_standby) {
        stop_live(app, via_hotkey);
    } else {
        bool use_loopback = (!via_hotkey && app->live_source_mode == 1);
        start_live_with_lang_ex(app, ui, via_hotkey, NULL, false, 0, use_loopback);
    }
}

static bool start_batch_job(tirava_app_t *app, cui_ctx *ui) {
    if (!app->engine) {
        cui_toast(ui, "Load a model first", .tone = CUI_TONE_WARNING);
        return false;
    }
    if (app->batch_count <= 0) {
        return false;
    }
    if (app->wake_standby) {
        app->pending_file_start = true;
        tirava_engine_cancel(app->engine);
        return true;
    }
    if (tirava_engine_is_busy(app->engine)) return false;

    const char *ptrs[MAX_BATCH_FILES];
    for (int i = 0; i < app->batch_count; i++) {
        ptrs[i] = app->batch_files[i];
    }

    tirava_batch_opts_t opts;
    memset(&opts, 0, sizeof opts);
    opts.audio_paths = ptrs;
    opts.file_count = app->batch_count;
    opts.lang = current_lang(app);
    opts.beam = current_beam(app);
    opts.export_fmt = app->batch_export_fmt;
    opts.max_workers = 0;

    char err[512];
    err[0] = '\0';
    if (!tirava_engine_transcribe_batch(app->engine, &opts, err, sizeof err)) {
        cui_toast(ui, "Could not start parallel batch", .description = err, .tone = CUI_TONE_DANGER);
        return false;
    }

    app->file_active = true;
    app->file_canceling = false;
    app->file_progress = 0.0f;
    app->file_pos_sec = 0.0f;
    app->batch_done_count = 0;
    app->has_file_stats = false;
    return true;
}

static bool start_file_job(tirava_app_t *app, cui_ctx *ui) {
    if (!app->engine) {
        cui_toast(ui, "Load a model first", .tone = CUI_TONE_WARNING);
        return false;
    }
    if (!app->file_path[0]) {
        cui_toast(ui, "Choose an audio file first", .tone = CUI_TONE_WARNING);
        return false;
    }
    if (app->wake_standby) {
        app->pending_file_start = true;
        tirava_engine_cancel(app->engine);
        return true;
    }
    if (tirava_engine_is_busy(app->engine)) return false;

    tirava_file_opts_t opts;
    memset(&opts, 0, sizeof opts);
    opts.audio_path = app->file_path;
    opts.lang = current_lang(app);
    opts.beam = current_beam(app);

    char err[512];
    err[0] = '\0';
    if (!tirava_engine_transcribe_file(app->engine, &opts, err, sizeof err)) {
        cui_toast(ui, "Could not start file transcription", .description = err, .tone = CUI_TONE_DANGER);
        return false;
    }
    app->file_active = true;
    app->file_canceling = false;
    app->file_progress = 0.0f;
    app->file_pos_sec = 0.0f;
    app->has_file_stats = false;
    return true;
}

static bool run_file_dialog(tirava_app_t *app, const cui_file_dialog_opts *opts, char *out, size_t cap) {
    app->in_file_dialog = true;
    bool ok = cui_app_file_dialog(NULL, opts, out, cap);
    app->in_file_dialog = false;
    if (app->hwnd && app->window_visible) {
        SetForegroundWindow(app->hwnd);
    }
    return ok;
}

static void sync_settings_draft(tirava_app_t *app) {
    snprintf(app->draft_model, sizeof app->draft_model, "%s", app->model_path);
    snprintf(app->draft_vad, sizeof app->draft_vad, "%s", app->vad_path);
    snprintf(app->draft_para, sizeof app->draft_para, "%s", app->para_path);
    uint32_t t = app->threads ? app->threads : app->cpu.recommended_threads;
    if (t < 1u) t = 1u;
    app->draft_threads = (float)t;
    app->draft_pin_pcores = app->pin_pcores;
    app->settings_draft_synced = true;
}

static void begin_hotkey_capture(cui_ctx *ui, tirava_app_t *app, int slot) {
    app->capturing_hotkey = true;
    app->capturing_slot = slot;
    app->capture_held_mods = 0;
    app->capture_need_modifier = false;
    if (app->dictation) {
        tirava_dictation_suspend_hotkey(app->dictation, true);
    }
    tirava_dictation_capture_init(app->capture_prev_keys);
    cui_request_wakeup(ui, 0.016f);
}

static void end_hotkey_capture(tirava_app_t *app, bool restore_if_not_applied) {
    app->capturing_hotkey = false;
    app->capture_held_mods = 0;
    app->capture_need_modifier = false;
    app->capture_cooldown_frames = 3;
    if (restore_if_not_applied && app->dictation) {
        tirava_dictation_suspend_hotkey(app->dictation, false);
        app->hotkey_registered = tirava_dictation_is_slot_registered(app->dictation, 0);
        app->hotkey2_registered = tirava_dictation_is_slot_registered(app->dictation, 1);
    }
}

static void draw_hotkey_slot_row(cui_ctx *ui, tirava_app_t *app, int slot, const char *label, const char *id_scope) {
    tirava_hotkey_t *hk = (slot == 1) ? &app->hotkey2 : &app->hotkey;
    bool is_reg = (slot == 1) ? app->hotkey2_registered : app->hotkey_registered;
    const char *hk_err = (slot == 1) ? app->hotkey2_err : app->hotkey_err;
    bool this_cap = app->capturing_hotkey && (app->capturing_slot == slot);

    cui_push_id(ui, id_scope);
    cui_column(ui, .gap = 6, .width = CUI_FILL) {
        cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
            bool prev_enabled = hk->enabled;
            if (cui_switch(ui, label, &hk->enabled) && hk->enabled != prev_enabled) {
                if (app->capturing_hotkey) {
                    end_hotkey_capture(app, false);
                }
                apply_dictation_slot(app, slot, ui, true);
                if (app->dictation) {
                    app->hotkey_registered = tirava_dictation_is_slot_registered(app->dictation, 0);
                    app->hotkey2_registered = tirava_dictation_is_slot_registered(app->dictation, 1);
                }
                save_user_settings(app);
            }
            cui_spacer(ui);
            if (hk->enabled && !this_cap) {
                if (is_reg) {
                    cui_badge(ui, "Active", .tone = CUI_TONE_SUCCESS, .dot = true, .size = CUI_SIZE_SM);
                } else {
                    cui_badge(ui, "Conflict", .tone = CUI_TONE_DANGER, .dot = true, .size = CUI_SIZE_SM);
                }
            }
        }

        cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
            char hk_text[96];
            if (this_cap) {
                if (app->capture_held_mods != 0) {
                    tirava_hotkey_t tmp_hk;
                    memset(&tmp_hk, 0, sizeof tmp_hk);
                    tmp_hk.mods = app->capture_held_mods;
                    tmp_hk.vk = VK_SPACE;
                    tirava_dictation_format_hotkey(&tmp_hk, hk_text, sizeof hk_text);
                    size_t tl = strlen(hk_text);
                    if (tl >= 5) {
                        snprintf(hk_text + tl - 5, sizeof hk_text - (tl - 5), "...");
                    }
                } else {
                    snprintf(hk_text, sizeof hk_text, "Listening...");
                }
            } else {
                tirava_dictation_format_hotkey(hk, hk_text, sizeof hk_text);
            }
            cui_kbd(ui, hk_text);
            cui_spacer(ui);
            if (cui_button(ui, this_cap ? "Press keys... (Esc)##hk_rec" : "Record##hk_rec",
                           .icon = this_cap ? CUI_ICON_RADIO : CUI_ICON_CIRCLE_DOT,
                           .size = CUI_SIZE_SM,
                           .variant = this_cap ? CUI_BUTTON_DANGER : CUI_BUTTON_OUTLINE,
                           .tooltip = this_cap ? "Click or press Esc to cancel" : "Click Record, then press any shortcut")) {
                if (app->capture_cooldown_frames == 0) {
                    if (!this_cap) {
                        begin_hotkey_capture(ui, app, slot);
                    } else {
                        end_hotkey_capture(app, true);
                    }
                }
            }
        }

        if (this_cap) {
            cui_text(ui,
                     app->capture_need_modifier
                         ? "Add Ctrl/Alt/Shift/Win with letters, or use F1-F12 / CapsLock / Mouse4 / Mouse5"
                         : "Press combo, F1-F12, CapsLock, or Mouse4 / Mouse5",
                     .size = 11,
                     .color = app->capture_need_modifier ? CUI_COLOR_WARNING : CUI_COLOR_TEXT_SECONDARY);
        } else if (hk->enabled && !is_reg && hk_err[0]) {
            cui_text(ui, hk_err, .size = 11, .color = CUI_COLOR_DANGER);
        }
    }
    cui_pop_id(ui);
}

static void draw_hotkey_recorder_row(cui_ctx *ui, tirava_app_t *app, const char *id_scope) {
    draw_hotkey_slot_row(ui, app, 0, "Global Dictation", id_scope);
}

/* ------------------------------------------------------------------------ */
/* Event polling & periodic animation ticks                                 */
/* ------------------------------------------------------------------------ */

static void build_sidecar_path(const char *audio_path, const char *ext, char *out, size_t cap) {
    snprintf(out, cap, "%s", audio_path);
    char *last_dot = strrchr(out, '.');
    char *last_sep = strrchr(out, '\\');
    char *last_fsep = strrchr(out, '/');
    if (last_fsep && (!last_sep || last_fsep > last_sep)) last_sep = last_fsep;
    if (last_dot && (!last_sep || last_dot > last_sep)) {
        *last_dot = '\0';
    }
    size_t len = strlen(out);
    snprintf(out + len, cap - len, ".%s", ext);
}

static void record_session_history(tirava_app_t *app) {
    if (app->seg_count <= app->session_start_seg) return;
    size_t total = 1;
    for (size_t i = app->session_start_seg; i < app->seg_count; i++) {
        if (app->segments[i].text) total += strlen(app->segments[i].text) + 1;
    }
    char *buf = (char *)malloc(total);
    if (!buf) return;
    size_t pos = 0;
    for (size_t i = app->session_start_seg; i < app->seg_count; i++) {
        const char *t = app->segments[i].text;
        if (!t || !t[0]) continue;
        if (pos > 0) buf[pos++] = ' ';
        size_t len = strlen(t);
        memcpy(buf + pos, t, len);
        pos += len;
    }
    buf[pos] = '\0';
    if (pos > 0) {
        tirava_history_push(&app->history, buf, app->active_live_lang[0] ? app->active_live_lang : current_lang(app));
        app->total_words_all_time += count_words_utf8(buf);
        save_user_settings(app);
    }
    free(buf);
}

static void commit_dictation_text(tirava_app_t *app, const char *text, float start_t, float end_t, bool first_word_join) {
    if (!text || !text[0]) {
        if (app->dictation_typing_active) app->dict_typed_len = 0;
        return;
    }
    bool can_type = app->dictation_typing_active && !app->dictation_clipboard_fallback;
    if (!app->voice_commands) {
        append_segment_text(app, text, start_t, end_t);
        app->tray_dirty = true;
        if (can_type) {
            dictation_sync_text(app, text, first_word_join, true);
        } else if (app->dictation_typing_active) {
            app->dict_typed_len = 0;
        }
        return;
    }

    const char *use_lang = app->active_live_lang[0] ? app->active_live_lang : current_lang(app);
    char *cmd_out = NULL;
    int del_words = 0;
    bool del_seg = false;
    apply_voice_commands(&app->voice_cmds, text, use_lang, true, &cmd_out, &del_words, &del_seg);

    if (del_seg || del_words > 0) {
        flush_live_typed_for_undo(app);
        if (del_seg) {
            undo_last_segment(app);
        } else if (del_words > 0) {
            undo_last_words(app, del_words);
        }
    }

    if (cmd_out && cmd_out[0]) {
        append_segment_text(app, cmd_out, start_t, end_t);
        app->tray_dirty = true;
        if (can_type) {
            dictation_sync_text(app, cmd_out, first_word_join, true);
            if (text_ends_no_space_after(cmd_out)) {
                app->dictation_need_space = false;
            }
        } else if (app->dictation_typing_active) {
            app->dict_typed_len = 0;
        }
    } else {
        if (can_type && app->dict_typed_len > 0) {
            flush_live_typed_for_undo(app);
        } else {
            app->dict_typed_len = 0;
        }
    }
    free(cmd_out);
}

static void pump_engine_events(tirava_app_t *app, cui_ctx *ui) {
    if (!app->engine) return;

    tirava_event_t ev;
    while (tirava_engine_poll_event(app->engine, &ev)) {
        switch (ev.type) {
            case TIRAVA_EVENT_PARTIAL: {
                const char *use_lang = app->active_live_lang[0] ? app->active_live_lang : current_lang(app);
                bool can_type = app->dictation_typing_active && app->live_type && !app->dictation_clipboard_fallback;
                if (app->wake_standby) {
                    bool first_join = false;
                    char *combined = join_partial_words(&ev.open, &ev.tail, &first_join);
                    const char *after = NULL;
                    if (combined && match_wake_phrase(combined, app->wake_phrases, &after)) {
                        promote_wake_to_dictation(app);
                        can_type = app->dictation_typing_active && app->live_type && !app->dictation_clipboard_fallback;
                        if (after && after[0]) {
                            char *cmd_out = NULL;
                            const char *show_txt = after;
                            if (app->voice_commands) {
                                apply_voice_commands(&app->voice_cmds, after, use_lang, false, &cmd_out, NULL, NULL);
                                show_txt = (cmd_out && cmd_out[0]) ? cmd_out : NULL;
                            }
                            free(app->partial_open);
                            free(app->partial_tail);
                            app->partial_open = show_txt ? dup_str(show_txt) : NULL;
                            app->partial_tail = NULL;
                            app->scroll_to_bottom_pending = true;
                            app->wake_heard_speech = true;
                            app->wake_last_activity_sec = tirava_sys_monotonic_sec();
                            if (can_type && show_txt) {
                                dictation_sync_text(app, show_txt, false, false);
                            }
                            free(cmd_out);
                        }
                    }
                    free(combined);
                    break;
                }
                if (app->wake_strip_active) {
                    bool first_join = false;
                    char *combined = join_partial_words(&ev.open, &ev.tail, &first_join);
                    const char *after = NULL;
                    bool matched = (combined && match_wake_phrase(combined, app->wake_phrases, &after));
                    char *cmd_out = NULL;
                    const char *show_txt = (matched && after && after[0]) ? after : NULL;
                    if (show_txt && app->voice_commands) {
                        apply_voice_commands(&app->voice_cmds, show_txt, use_lang, false, &cmd_out, NULL, NULL);
                        show_txt = (cmd_out && cmd_out[0]) ? cmd_out : NULL;
                    }
                    free(app->partial_open);
                    free(app->partial_tail);
                    app->partial_open = show_txt ? dup_str(show_txt) : NULL;
                    app->partial_tail = NULL;
                    if (matched && after && after[0]) {
                        app->scroll_to_bottom_pending = true;
                        app->wake_heard_speech = true;
                        app->wake_last_activity_sec = tirava_sys_monotonic_sec();
                        if (can_type && show_txt) {
                            dictation_sync_text(app, show_txt, false, false);
                        }
                    }
                    free(cmd_out);
                    free(combined);
                    break;
                }
                free(app->partial_open);
                free(app->partial_tail);
                if (app->voice_commands) {
                    bool first_join = false;
                    char *combined = join_partial_words(&ev.open, &ev.tail, &first_join);
                    char *cmd_out = NULL;
                    if (combined && combined[0]) {
                        apply_voice_commands(&app->voice_cmds, combined, use_lang, false, &cmd_out, NULL, NULL);
                    }
                    app->partial_open = cmd_out;
                    app->partial_tail = NULL;
                    app->scroll_to_bottom_pending = true;
                    if (app->wake_triggered && combined && combined[0]) {
                        app->wake_heard_speech = true;
                        app->wake_last_activity_sec = tirava_sys_monotonic_sec();
                    }
                    if (can_type && cmd_out && cmd_out[0]) {
                        dictation_sync_text(app, cmd_out, first_join, false);
                    }
                    update_caption_bar_from_state(app, cmd_out);
                    free(combined);
                } else {
                    app->partial_open = join_word_list(&ev.open);
                    app->partial_tail = join_word_list(&ev.tail);
                    app->scroll_to_bottom_pending = true;
                    if (app->wake_triggered &&
                        ((app->partial_open && app->partial_open[0]) || (app->partial_tail && app->partial_tail[0]))) {
                        app->wake_heard_speech = true;
                        app->wake_last_activity_sec = tirava_sys_monotonic_sec();
                    }
                    if (can_type) {
                        bool first_join = false;
                        char *combined = join_partial_words(&ev.open, &ev.tail, &first_join);
                        if (combined && combined[0]) {
                            dictation_sync_text(app, combined, first_join, false);
                        }
                        free(combined);
                    }
                    update_caption_bar_from_state(app, NULL);
                }
                break;
            }
            case TIRAVA_EVENT_COMMIT:
                if (app->wake_standby) {
                    if (ev.words.count > 0) {
                        char *committed = join_word_list(&ev.words);
                        const char *after = NULL;
                        if (committed && match_wake_phrase(committed, app->wake_phrases, &after)) {
                            promote_wake_to_dictation(app);
                            app->wake_strip_active = false;
                            if (after && after[0]) {
                                app->wake_heard_speech = true;
                                app->wake_last_activity_sec = tirava_sys_monotonic_sec();
                                commit_dictation_text(app, after, ev.words.items[0].start,
                                                      ev.words.items[ev.words.count - 1].end, false);
                            }
                        }
                        free(committed);
                    }
                    break;
                }
                if (app->wake_strip_active) {
                    app->wake_strip_active = false;
                    free(app->partial_open);
                    app->partial_open = NULL;
                    free(app->partial_tail);
                    app->partial_tail = NULL;
                    if (ev.words.count > 0) {
                        char *committed = join_word_list(&ev.words);
                        const char *after = NULL;
                        const char *keep = NULL;
                        if (committed && match_wake_phrase(committed, app->wake_phrases, &after)) {
                            keep = (after && after[0]) ? after : NULL;
                        } else if (committed && committed[0]) {
                            keep = committed;
                        }
                        if (keep) {
                            app->wake_heard_speech = true;
                            app->wake_last_activity_sec = tirava_sys_monotonic_sec();
                            commit_dictation_text(app, keep, ev.words.items[0].start,
                                                  ev.words.items[ev.words.count - 1].end, false);
                        } else if (app->dictation_typing_active) {
                            app->dict_typed_len = 0;
                        }
                        free(committed);
                    } else if (app->dictation_typing_active) {
                        app->dict_typed_len = 0;
                    }
                    break;
                }
                free(app->partial_open);
                app->partial_open = NULL;
                free(app->partial_tail);
                app->partial_tail = NULL;
                if (ev.words.count > 0) {
                    if (app->wake_triggered) {
                        app->wake_heard_speech = true;
                        app->wake_last_activity_sec = tirava_sys_monotonic_sec();
                    }
                    char *committed = join_word_list(&ev.words);
                    commit_dictation_text(app, committed, ev.words.items[0].start,
                                          ev.words.items[ev.words.count - 1].end, ev.words.items[0].join);
                    update_caption_bar_from_state(app, NULL);
                    free(committed);
                } else if (app->dictation_typing_active) {
                    app->dict_typed_len = 0;
                }
                break;
            case TIRAVA_EVENT_REPLACE:
                if (app->wake_standby) break;
                clear_transcript(app);
                append_segment(app, &ev.words);
                app->tray_dirty = true;
                break;
            case TIRAVA_EVENT_EOU:
                if (app->wake_standby) break;
                app->last_eou_at = ev.at;
                app->last_eou_prob = ev.prob;
                app->has_eou = true;
                break;
            case TIRAVA_EVENT_LIVE_STARTED:
                app->live_active = true;
                if (!app->wake_standby) {
                    app->live_start_sec = tirava_sys_monotonic_sec();
                    memset(app->wave_peaks, 0, sizeof app->wave_peaks);
                }
                app->tray_dirty = true;
                break;
            case TIRAVA_EVENT_LIVE_STOPPED: {
                bool was_standby = app->wake_standby;
                bool was_canceled = app->live_canceled;
                bool was_loopback = app->live_is_loopback;
                app->live_active = false;
                app->live_stopping = false;
                app->live_canceled = false;
                app->live_is_loopback = false;
                app->ptt_active = false;
                app->smart_hk_holding = false;
                app->wake_standby = false;
                app->wake_triggered = false;
                app->wake_strip_active = false;
                app->wake_heard_speech = false;
                if (!was_standby) {
                    bool was_fallback = app->dictation_typing_active && app->dictation_clipboard_fallback;
                    app->dictation_typing_active = false;
                    app->dictation_clipboard_fallback = false;
                    app->dictation_need_space = false;
                    if (!was_loopback) {
                        tirava_audio_duck_end();
                    }
                    if (!was_canceled) {
                        if (was_fallback && app->seg_count > app->session_start_seg) {
                            char *session_text = join_session_text(app);
                            if (session_text && session_text[0]) {
                                if (tirava_check_text_focus(app_get_hwnd(app)) == TIRAVA_FOCUS_TEXT) {
                                    tirava_dictation_type_text(session_text, app->type_mode);
                                } else if (tirava_copy_text_to_clipboard(session_text)) {
                                    cui_toast(ui, "Copied to clipboard",
                                              .description = "No text box detected \xE2\x80\x94 press Ctrl+V to paste.",
                                              .tone = CUI_TONE_INFO);
                                    if (app->tray) {
                                        tirava_tray_notify(app->tray, "Tirava",
                                                        "Copied to clipboard \xE2\x80\x94 press Ctrl+V to paste.");
                                    }
                                }
                            }
                            free(session_text);
                        }
                        record_session_history(app);
                    }
                    dict_reset_live_buf(app);
                    tirava_dictation_set_overlay(app->dictation, false, NULL, false, 0.0f);
                    tirava_dictation_set_caption_bar(app->dictation, false, NULL);
                    free(app->partial_open);
                    app->partial_open = NULL;
                    free(app->partial_tail);
                    app->partial_tail = NULL;
                    if (app->wake_enabled && !app->screenshot_mode) {
                        app->wake_rearm_pending = true;
                    }
                }
                app->tray_dirty = true;
                break;
            }
            case TIRAVA_EVENT_FILE_CHUNK:
                app->file_progress = ev.progress;
                app->file_pos_sec = ev.position_sec;
                append_segment(app, &ev.words);
                app->tray_dirty = true;
                break;
            case TIRAVA_EVENT_FILE_DONE: {
                bool was_canceled = app->file_canceling;
                app->file_canceling = false;
                app->file_active = false;
                app->tray_dirty = true;
                if (was_canceled) {
                    app->batch_active = false;
                    app->batch_count = 0;
                    app->batch_idx = 0;
                    if (app->wake_enabled && !app->screenshot_mode) {
                        app->wake_rearm_pending = true;
                    }
                    cui_toast(ui, "Transcription canceled", .tone = CUI_TONE_INFO);
                    break;
                }
                app->file_progress = 1.0f;
                app->last_file_audio_sec = ev.audio_sec;
                app->last_file_elapsed_sec = ev.elapsed_sec;
                app->has_file_stats = true;
                if (app->plain_text && app->plain_text[0]) {
                    tirava_history_push(&app->history, app->plain_text, current_lang(app));
                    app->total_words_all_time += (uint64_t)app->total_words;
                    save_user_settings(app);
                }
                if (app->batch_active) {
                    char sidecar[1080];
                    if (app->seg_count > 0) {
                        if (app->batch_export_fmt == 0 || app->batch_export_fmt == 3) {
                            build_sidecar_path(app->file_path, "txt", sidecar, sizeof sidecar);
                            write_text_export(app, sidecar, 0);
                        }
                        if (app->batch_export_fmt == 1 || app->batch_export_fmt == 3) {
                            build_sidecar_path(app->file_path, "srt", sidecar, sizeof sidecar);
                            write_text_export(app, sidecar, 1);
                        }
                        if (app->batch_export_fmt == 2) {
                            build_sidecar_path(app->file_path, "vtt", sidecar, sizeof sidecar);
                            write_text_export(app, sidecar, 2);
                        }
                    }
                    app->batch_idx++;
                    if (app->batch_idx < app->batch_count) {
                        clear_transcript(app);
                        snprintf(app->file_path, sizeof app->file_path, "%s", app->batch_files[app->batch_idx]);
                        if (!start_file_job(app, ui)) {
                            app->batch_active = false;
                            app->batch_count = 0;
                            app->batch_idx = 0;
                            if (app->wake_enabled && !app->screenshot_mode) {
                                app->wake_rearm_pending = true;
                            }
                        }
                    } else {
                        char bdesc[96];
                        snprintf(bdesc, sizeof bdesc, "Processed %d audio files.", app->batch_count);
                        app->batch_active = false;
                        app->batch_count = 0;
                        app->batch_idx = 0;
                        if (app->wake_enabled && !app->screenshot_mode) {
                            app->wake_rearm_pending = true;
                        }
                        cui_toast(ui, "Batch complete", .description = bdesc, .tone = CUI_TONE_SUCCESS);
                    }
                } else {
                    if (app->wake_enabled && !app->screenshot_mode) {
                        app->wake_rearm_pending = true;
                    }
                    if (ev.elapsed_sec > 0.0 && ev.audio_sec > 0.0) {
                        char desc[128];
                        snprintf(desc, sizeof desc, "%.1fs audio in %.2fs (%.1fx realtime)",
                                 ev.audio_sec, ev.elapsed_sec, ev.audio_sec / ev.elapsed_sec);
                        cui_toast(ui, "Transcription complete", .description = desc, .tone = CUI_TONE_SUCCESS);
                    } else {
                        cui_toast(ui, "Transcription complete", .tone = CUI_TONE_SUCCESS);
                    }
                }
                break;
            }
            case TIRAVA_EVENT_BATCH_ITEM_DONE: {
                app->batch_done_count++;
                app->file_progress = ev.progress;
                const char *fname = ev.batch_path ? path_basename(ev.batch_path) : "file";
                char line[512];
                if (ev.batch_item_ok) {
                    snprintf(line, sizeof line, "[OK] %s (%.1fs, %llu words)",
                             fname, ev.audio_sec, (unsigned long long)ev.batch_words);
                    app->total_words_all_time += ev.batch_words;
                } else {
                    snprintf(line, sizeof line, "[ERR] %s: %s",
                             fname, ev.message ? ev.message : "failed");
                }
                append_segment_text(app, line, 0.0f, (float)ev.audio_sec);
                app->tray_dirty = true;
                break;
            }
            case TIRAVA_EVENT_BATCH_DONE: {
                bool was_canceled = app->file_canceling;
                app->file_canceling = false;
                app->file_active = false;
                app->batch_active = false;
                app->batch_count = 0;
                app->batch_idx = 0;
                app->batch_done_count = 0;
                app->tray_dirty = true;
                if (was_canceled) {
                    if (app->wake_enabled && !app->screenshot_mode) {
                        app->wake_rearm_pending = true;
                    }
                    cui_toast(ui, "Batch canceled", .tone = CUI_TONE_INFO);
                    break;
                }
                app->file_progress = 1.0f;
                app->last_file_audio_sec = ev.audio_sec;
                app->last_file_elapsed_sec = ev.elapsed_sec;
                app->has_file_stats = true;
                save_user_settings(app);
                if (app->wake_enabled && !app->screenshot_mode) {
                    app->wake_rearm_pending = true;
                }
                char bdesc[128];
                if (ev.elapsed_sec > 0.0 && ev.audio_sec > 0.0) {
                    snprintf(bdesc, sizeof bdesc, "%d/%d files \xC2\xB7 %.1fx realtime",
                             ev.batch_ok_count, ev.batch_total, ev.audio_sec / ev.elapsed_sec);
                } else {
                    snprintf(bdesc, sizeof bdesc, "Completed %d/%d files.", ev.batch_ok_count, ev.batch_total);
                }
                cui_toast(ui, "Parallel batch complete", .description = bdesc, .tone = CUI_TONE_SUCCESS);
                break;
            }
            case TIRAVA_EVENT_ERROR: {
                bool was_standby = app->wake_standby;
                if (app->engine && tirava_engine_is_busy(app->engine)) {
                    tirava_engine_cancel(app->engine);
                }
                free(app->partial_open);
                app->partial_open = NULL;
                free(app->partial_tail);
                app->partial_tail = NULL;
                app->live_active = false;
                app->live_stopping = false;
                app->wake_standby = false;
                app->wake_triggered = false;
                app->wake_strip_active = false;
                app->wake_heard_speech = false;
                if (was_standby) {
                    app->wake_enabled = false;
                    app->wake_rearm_pending = false;
                }
                app->ptt_active = false;
                app->smart_hk_holding = false;
                app->live_is_loopback = false;
                app->live_canceled = false;
                app->file_canceling = false;
                app->batch_active = false;
                app->batch_count = 0;
                app->batch_idx = 0;
                app->batch_done_count = 0;
                app->dictation_typing_active = false;
                app->dictation_clipboard_fallback = false;
                app->dictation_need_space = false;
                tirava_audio_duck_end();
                dict_reset_live_buf(app);
                tirava_dictation_set_overlay(app->dictation, false, NULL, false, 0.0f);
                tirava_dictation_set_caption_bar(app->dictation, false, NULL);
                app->file_active = false;
                app->tray_dirty = true;
                cui_toast(ui, "Tirava Error", .description = ev.message ? ev.message : "Unknown error", .tone = CUI_TONE_DANGER);
                break;
            }
            default:
                break;
        }
        tirava_event_free(&ev);
    }

    if (app->live_active && !app->wake_standby) {
        double now = tirava_sys_monotonic_sec();
        float rms = tirava_engine_get_input_rms(app->engine);
        float peak = sqrtf(rms) * 2.2f;
        if (peak < 0.06f) peak = 0.06f;
        if (peak > 1.0f) peak = 1.0f;
        if (now - app->last_wave_tick >= 0.033) {
            app->last_wave_tick = now;
            memmove(&app->wave_peaks[0], &app->wave_peaks[1], (WAVE_COUNT - 1) * sizeof(float));
            app->wave_peaks[WAVE_COUNT - 1] = peak;
        }
        if (!app->live_is_loopback && !app->live_stopping && app->show_overlay &&
            (app->dictation_typing_active || !app->window_visible) &&
            (now - app->last_pill_tick >= 0.05)) {
            app->last_pill_tick = now;
            char preview[96];
            snprintf(preview, sizeof preview,
                     app->dictation_clipboard_fallback ? "Listening (%s) \xC2\xB7 Copy" : "Listening (%s)...",
                     app->active_live_lang[0] ? app->active_live_lang : current_lang(app));
            tirava_dictation_set_overlay(app->dictation, true, preview, true, peak);
        }
        cui_request_wakeup(ui, 0.033f);
    } else if (app->file_active) {
        cui_request_wakeup(ui, 0.05f);
    }
}

static void handle_global_file_drop(tirava_app_t *app, cui_ctx *ui) {
    int count = cui_dropped_file_count(ui);
    if (count <= 0) return;
    if ((app->live_active && !app->wake_standby) || app->file_active) return;

    int audio_n = 0;
    for (int i = 0; i < count && audio_n < MAX_BATCH_FILES; i++) {
        const char *f = cui_dropped_file(ui, i);
        if (f && f[0] && cui_path_has_extension(f, TIRAVA_MEDIA_EXTS)) {
            snprintf(app->batch_files[audio_n++], sizeof app->batch_files[0], "%s", f);
        }
    }

    if (audio_n == 1) {
        app->batch_active = false;
        app->batch_count = 0;
        app->batch_done_count = 0;
        snprintf(app->file_path, sizeof app->file_path, "%s", app->batch_files[0]);
        app->active_mode = 1;
        if (app->engine && !tirava_engine_is_busy(app->engine)) {
            clear_transcript(app);
        }
        start_file_job(app, ui);
        return;
    }
    if (audio_n >= 2) {
        app->batch_count = audio_n;
        app->batch_idx = 0;
        app->batch_done_count = 0;
        app->batch_active = true;
        snprintf(app->file_path, sizeof app->file_path, "%s", app->batch_files[0]);
        app->active_mode = 1;
        if (app->engine && !tirava_engine_is_busy(app->engine)) {
            clear_transcript(app);
        }
        if (!start_batch_job(app, ui)) {
            app->batch_active = false;
            app->batch_count = 0;
            app->batch_idx = 0;
            app->batch_done_count = 0;
        }
        return;
    }

    const char *dropped = cui_dropped_file(ui, 0);
    if (dropped && dropped[0] && cui_path_has_extension(dropped, "tzf")) {
        snprintf(app->model_path, sizeof app->model_path, "%s", dropped);
        scan_models(app);
        reload_engine(app, ui, true);
        save_user_settings(app);
    }
}

/* ------------------------------------------------------------------------ */
/* UI rendering (Graphical System Tray Popover: 440 x 640)                  */
/* ------------------------------------------------------------------------ */

static bool contains_icase(const char *hay, const char *needle) {
    if (!needle || !needle[0]) return true;
    if (!hay || !hay[0]) return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] != '\0' &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return true;
    }
    return false;
}

static bool copy_file_to_models_dir(const tirava_app_t *app, const char *src_utf8, char *out_utf8, size_t cap) {
    if (!src_utf8 || !src_utf8[0] || !app->models_dir[0]) return false;
    const char *base = path_basename(src_utf8);
    if (!base || !base[0]) return false;

    snprintf(out_utf8, cap, "%s\\%s", app->models_dir, base);
    if (_stricmp(src_utf8, out_utf8) == 0) return true;

    wchar_t wdir[1024], wsrc[1024], wdst[1024];
    if (!utf8_to_wide(app->models_dir, wdir, 1024) ||
        !utf8_to_wide(src_utf8, wsrc, 1024) ||
        !utf8_to_wide(out_utf8, wdst, 1024)) {
        return false;
    }
    CreateDirectoryW(wdir, NULL);
    return CopyFileW(wsrc, wdst, FALSE) != FALSE;
}

/* Unified layout spacing scale across all 4 popover tabs */
#define UI_PAGE_PAD       12.0f
#define UI_SECTION_GAP    10.0f
#define UI_CARD_PAD       12.0f
#define UI_CARD_GAP        8.0f
#define UI_SCROLL_PAD      8.0f
#define UI_SCROLL_GAP      6.0f
#define UI_INNER_PAD_X    10.0f
#define UI_INNER_PAD_Y     8.0f

static float ui_surface_radius(cui_ctx *ui) {
    const cui_theme *th = cui_theme_get(ui);
    return (th && th->radius_surface > 0.0f) ? th->radius_surface : 18.0f;
}

static float ui_inner_radius(cui_ctx *ui, float inset_pad) {
    float r = ui_surface_radius(ui) - inset_pad;
    return r >= 6.0f ? r : 6.0f;
}

static void draw_models_view(cui_ctx *ui, tirava_app_t *app) {
    tirava_dl_status_t dl;
    tirava_downloader_status(app->downloader, &dl);
    bool dl_busy = (dl.stage == TIRAVA_DL_DOWNLOADING || dl.stage == TIRAVA_DL_EXTRACTING);
    bool engine_busy = (app->live_active && !app->wake_standby) || app->file_active;

    size_t total_entries = tirava_model_catalog_count();
    int installed_asr = 0;
    for (size_t i = 0; i < total_entries; i++) {
        const tirava_model_entry_t *e = tirava_model_catalog_get(i);
        if (!e || e->is_extra) continue;
        char fp[1080];
        snprintf(fp, sizeof fp, "%s\\%s", app->models_dir, e->filename);
        if (file_exists_utf8(fp)) installed_asr++;
    }

    /* Compact filter & import card */
    cui_card(ui, .width = CUI_FILL, .pad = UI_CARD_PAD, .gap = UI_CARD_GAP) {
        cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
            cui_box(ui, .width = CUI_FILL) {
                cui_search(ui, "model_search", app->model_search, sizeof app->model_search,
                           .placeholder = "Search language (fa, en, ar...)",
                           .size = CUI_SIZE_SM, .width = CUI_FILL);
            }
            if (cui_icon_button(ui, CUI_ICON_FOLDER_OPEN, .size = CUI_SIZE_SM,
                                .tooltip = "Import local .tzf model",
                                .disabled = engine_busy)) {
                char chosen[1024];
                if (run_file_dialog(app, &(cui_file_dialog_opts){
                        .kind = CUI_FILE_OPEN,
                        .title = "Import Local Speech Model (.tzf)",
                        .filter_name = "Speech Model",
                        .filter = "tzf"
                    }, chosen, sizeof chosen)) {
                    char dest[1080];
                    if (copy_file_to_models_dir(app, chosen, dest, sizeof dest)) {
                        snprintf(app->model_path, sizeof app->model_path, "%s", dest);
                    } else {
                        snprintf(app->model_path, sizeof app->model_path, "%s", chosen);
                    }
                    scan_models(app);
                    reload_engine(app, ui, true);
                    save_user_settings(app);
                }
            }
        }

        cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
            char sum_buf[64];
            snprintf(sum_buf, sizeof sum_buf, "%d installed · 75 langs", installed_asr);
            cui_badge(ui, sum_buf, .tone = CUI_TONE_NEUTRAL, .size = CUI_SIZE_SM);
            cui_spacer(ui);
            static const char *filters[] = { "All", "Installed" };
            cui_segmented(ui, "model_filter", filters, 2, &app->model_filter, .size = CUI_SIZE_SM);
        }
    }

    /* Active download progress card */
    if (dl_busy) {
        cui_card(ui, .width = CUI_FILL, .pad = UI_CARD_PAD, .gap = UI_CARD_GAP) {
            cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
                cui_spinner(ui, 15, .style = CUI_SPINNER_DOWNLOAD, .color = CUI_COLOR_ACCENT);
                char dl_title[192];
                if (dl.stage == TIRAVA_DL_EXTRACTING) {
                    snprintf(dl_title, sizeof dl_title, "Extracting %s...", dl.filename);
                } else if (dl.bytes_total > 0) {
                    snprintf(dl_title, sizeof dl_title, "%s (%.1f/%.1f MiB)",
                             dl.filename,
                             (double)dl.bytes_done / (1024.0 * 1024.0),
                             (double)dl.bytes_total / (1024.0 * 1024.0));
                } else {
                    snprintf(dl_title, sizeof dl_title, "Downloading %s...", dl.filename);
                }
                cui_text(ui, dl_title, .font = CUI_FONT_MEDIUM, .size = 12, .width = CUI_FILL, .nowrap = true);
                if (cui_icon_button(ui, CUI_ICON_X, .size = CUI_SIZE_SM, .variant = CUI_BUTTON_DANGER,
                                    .tooltip = "Cancel download")) {
                    tirava_downloader_cancel(app->downloader);
                }
            }
            cui_progress(ui, dl.progress, .show_value = true, .dither = true,
                         .tone = CUI_TONE_ACCENT, .width = CUI_FILL);
        }
    }

    /* Scrollable model catalog */
    const float surface_r = ui_surface_radius(ui);
    const float inner_r = ui_inner_radius(ui, UI_SCROLL_PAD);
    cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .bg = CUI_COLOR_SURFACE,
            .border = 1, .border_color = CUI_COLOR_BORDER, .radius = surface_r, .clip = true) {
        cui_scroll(ui, .id = "models_scroll", .width = CUI_FILL, .height = CUI_FILL,
                   .pad = UI_SCROLL_PAD, .gap = UI_SCROLL_GAP, .fade_edges = true) {
            int shown = 0;
            for (size_t i = 0; i < total_entries; i++) {
                const tirava_model_entry_t *e = tirava_model_catalog_get(i);
                if (!e) continue;

                char full_path[1080];
                snprintf(full_path, sizeof full_path, "%s\\%s", app->models_dir, e->filename);
                bool installed = file_exists_utf8(full_path);

                if (app->model_filter == 1 && !installed) continue;

                if (app->model_search[0]) {
                    bool match = contains_icase(e->title, app->model_search) ||
                                 contains_icase(e->languages, app->model_search) ||
                                 contains_icase(e->id, app->model_search) ||
                                 contains_icase(e->filename, app->model_search);
                    if (!match) continue;
                }

                bool is_active_asr = !e->is_extra && app->engine &&
                                     (_stricmp(path_basename(app->model_path), e->filename) == 0);
                bool is_active_para = e->is_extra && app->para_path[0] &&
                                      (_stricmp(path_basename(app->para_path), e->filename) == 0);
                bool is_selected = is_active_asr || is_active_para;
                bool is_this_dl = dl_busy && (_stricmp(dl.id, e->id) == 0);

                cui_push_id_int(ui, (int)i);
                cui_column(ui, .width = CUI_FILL, .pad_x = UI_INNER_PAD_X, .pad_y = UI_INNER_PAD_Y,
                           .gap = 4, .radius = inner_r,
                           .bg = is_selected ? CUI_COLOR_SURFACE : CUI_COLOR_SURFACE_MUTED,
                           .border = is_selected ? 1.0f : 0.0f,
                           .border_color = is_selected ? CUI_COLOR_ACCENT : CUI_COLOR_BORDER) {
                        cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
                            cui_text(ui, e->title, .font = CUI_FONT_MEDIUM, .size = 13,
                                     .width = CUI_FILL, .nowrap = true);
                            if (is_active_asr) {
                                cui_badge(ui, "Active", .tone = CUI_TONE_SUCCESS, .dot = true, .size = CUI_SIZE_SM);
                            } else if (installed) {
                                if (!e->is_extra) {
                                    if (cui_button(ui, "Use", .icon = CUI_ICON_CHECK,
                                                   .size = CUI_SIZE_SM, .variant = CUI_BUTTON_PRIMARY,
                                                   .disabled = engine_busy)) {
                                        snprintf(app->model_path, sizeof app->model_path, "%s", full_path);
                                        scan_models(app);
                                        reload_engine(app, ui, true);
                                        save_user_settings(app);
                                    }
                                } else {
                                    if (cui_button(ui, is_active_para ? "Off" : "On",
                                                   .icon = is_active_para ? CUI_ICON_X : CUI_ICON_CHECK,
                                                   .size = CUI_SIZE_SM,
                                                   .variant = is_active_para ? CUI_BUTTON_OUTLINE : CUI_BUTTON_PRIMARY,
                                                   .disabled = engine_busy)) {
                                        if (is_active_para) {
                                            app->para_path[0] = '\0';
                                        } else {
                                            snprintf(app->para_path, sizeof app->para_path, "%s", full_path);
                                        }
                                        reload_engine(app, ui, true);
                                        save_user_settings(app);
                                    }
                                }
                                if (cui_icon_button(ui, CUI_ICON_TRASH_2, .size = CUI_SIZE_SM,
                                                    .tooltip = "Delete model file",
                                                    .disabled = engine_busy)) {
                                    if (tirava_model_delete_file(full_path)) {
                                        if (is_active_para) app->para_path[0] = '\0';
                                        scan_models(app);
                                        cui_toast(ui, "Model deleted", .description = e->filename, .tone = CUI_TONE_INFO);
                                        if (is_active_para) {
                                            reload_engine(app, ui, false);
                                            save_user_settings(app);
                                        }
                                    } else {
                                        cui_toast(ui, "Could not delete file", .tone = CUI_TONE_DANGER);
                                    }
                                }
                            } else {
                                char dl_err[256];
                                if (cui_button(ui, is_this_dl ? "..." : "Get",
                                               .icon = CUI_ICON_DOWNLOAD,
                                               .size = CUI_SIZE_SM,
                                               .variant = CUI_BUTTON_OUTLINE,
                                               .loading = is_this_dl,
                                               .disabled = dl_busy)) {
                                    bool need_vad = !file_exists_utf8(app->vad_path);
                                    if (!tirava_downloader_start(app->downloader, app->models_dir, e,
                                                              need_vad, dl_err, sizeof dl_err)) {
                                        cui_toast(ui, "Could not start download",
                                                  .description = dl_err[0] ? dl_err : "Unknown error",
                                                  .tone = CUI_TONE_DANGER);
                                    }
                                }
                            }
                        }

                        cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
                            char sub[256];
                            snprintf(sub, sizeof sub, "%s · ~%.1f MiB · %s",
                                     e->filename, e->approx_mib, e->languages);
                            cui_text(ui, sub, .size = 11, .color = CUI_COLOR_TEXT_MUTED,
                                     .width = CUI_FILL, .nowrap = true);
                            if (e->is_extra) {
                                cui_badge(ui, "Extra", .tone = CUI_TONE_INFO, .size = CUI_SIZE_SM);
                            }
                    }
                }
                cui_pop_id(ui);
                shown++;
            }

            if (shown == 0) {
                cui_spacer(ui);
                cui_empty_state(ui, "No matching language packs",
                                .icon = CUI_ICON_SEARCH,
                                .description = "Try another language or switch to All.");
                cui_spacer(ui);
            }
        }
    }
}

static void draw_live_control_card(cui_ctx *ui, tirava_app_t *app) {
    bool rec_active = (app->live_active && !app->wake_standby);
    bool busy = rec_active || app->file_active;
    bool sys_audio = (app->live_source_mode == 1);
    cui_card(ui, .width = CUI_FILL, .pad = UI_CARD_PAD, .gap = UI_CARD_GAP) {
        static const char *src_items[] = { "Microphone", "System Audio" };
        int src_sel = app->live_source_mode;
        if (cui_segmented(ui, "live_src_seg", src_items, 2, &src_sel,
                          .size = CUI_SIZE_SM, .full_width = true) && !busy) {
            app->live_source_mode = src_sel;
        }

        cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
            if (!rec_active) {
                if (cui_button(ui, sys_audio ? "Start Captions" : "Start Recording",
                               .icon = sys_audio ? CUI_ICON_VOLUME_2 : CUI_ICON_MIC,
                               .variant = CUI_BUTTON_PRIMARY,
                               .size = CUI_SIZE_MD,
                               .shortcut = sys_audio ? NULL : "Ctrl R",
                               .width = CUI_FILL,
                               .disabled = (!app->engine || app->file_active))) {
                    toggle_live(app, ui, false);
                }
            } else {
                const char *stop_lbl = app->live_stopping ? "Finalizing..." :
                                       (app->live_is_loopback ? "Stop Captions" : "Stop Recording");
                if (cui_button(ui, stop_lbl,
                               .icon = CUI_ICON_SQUARE,
                               .variant = CUI_BUTTON_DANGER,
                               .size = CUI_SIZE_MD,
                               .loading = app->live_stopping)) {
                    toggle_live(app, ui, false);
                }
                cui_spinner(ui, 16, .style = CUI_SPINNER_PULSE, .color = CUI_COLOR_DANGER);
                char dur[32];
                float elapsed = (float)(tirava_sys_monotonic_sec() - app->live_start_sec);
                fmt_mmss(dur, sizeof dur, elapsed, true);
                cui_text(ui, dur, .font = CUI_FONT_MONO, .size = 13, .tabular = true);
                cui_spacer(ui);
                if (app->has_eou) {
                    char eou_buf[32];
                    snprintf(eou_buf, sizeof eou_buf, "EOU %.0f%%", app->last_eou_prob * 100.0f);
                    cui_badge(ui, eou_buf,
                              .tone = (app->last_eou_prob > 0.5f) ? CUI_TONE_SUCCESS : CUI_TONE_NEUTRAL,
                              .dot = true, .size = CUI_SIZE_SM);
                }
            }
        }

        cui_waveform(ui, "live_wave", app->wave_peaks, WAVE_COUNT, NULL,
                     .width = CUI_FILL,
                     .height = 32,
                     .bar = 3,
                     .gap = 2,
                     .color = rec_active ? CUI_COLOR_ACCENT : CUI_COLOR_BORDER);

        cui_separator(ui);
        draw_hotkey_recorder_row(ui, app, "live_hk");
        cui_separator(ui);

        /* Compact Model + Language selectors */
        cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
            cui_icon(ui, CUI_ICON_DATABASE, 14, CUI_COLOR_TEXT_MUTED);
            cui_box(ui, .width = CUI_FILL) {
                if (app->discovered_count > 0) {
                    int prev = app->selected_model_idx;
                    if (cui_select(ui, "model_sel", app->discovered_labels, app->discovered_count,
                                   &app->selected_model_idx, .disabled = busy, .width = CUI_FILL)) {
                        if (app->selected_model_idx != prev) {
                            snprintf(app->model_path, sizeof app->model_path, "%s",
                                     app->discovered_models[app->selected_model_idx]);
                            reload_engine(app, ui, true);
                            save_user_settings(app);
                        }
                    }
                } else {
                    static const char *empty_m[] = { "No models" };
                    int zero = 0;
                    cui_select(ui, "model_sel_empty", empty_m, 1, &zero, .disabled = true, .width = CUI_FILL);
                }
            }
            cui_box(ui, .width = CUI_PX(84)) {
                if (app->lang_count > 0) {
                    if (cui_select(ui, "lang_sel", app->lang_ptrs, app->lang_count, &app->selected_lang,
                                   .disabled = busy, .width = CUI_FILL)) {
                        snprintf(app->saved_lang, sizeof app->saved_lang, "%s", current_lang(app));
                        save_user_settings(app);
                        if (app->wake_standby) {
                            app->wake_rearm_pending = true;
                            cancel_wake_standby(app);
                        }
                        app->tray_dirty = true;
                    }
                } else {
                    static const char *no_lang[] = { "--" };
                    int zero = 0;
                    cui_select(ui, "lang_sel_empty", no_lang, 1, &zero, .disabled = true, .width = CUI_FILL);
                }
            }
        }

        /* Compact Microphone or System Audio Loopback section */
        if (sys_audio) {
            cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
                cui_icon(ui, CUI_ICON_VOLUME_2, 14, CUI_COLOR_ACCENT);
                cui_text(ui, "System output (WASAPI Loopback)", .size = 11,
                         .color = CUI_COLOR_TEXT_SECONDARY, .width = CUI_FILL);
            }
            bool cap_bar = app->show_caption_bar;
            if (cui_switch(ui, "Floating subtitle bar", &cap_bar)) {
                app->show_caption_bar = cap_bar;
                if (!cap_bar && app->dictation) {
                    tirava_dictation_set_caption_bar(app->dictation, false, NULL);
                } else if (cap_bar && app->live_is_loopback) {
                    update_caption_bar_from_state(app, NULL);
                }
                save_user_settings(app);
            }
        } else {
            cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
                cui_icon(ui, CUI_ICON_MIC, 14, CUI_COLOR_TEXT_MUTED);
                cui_box(ui, .width = CUI_FILL) {
                    if (app->device_count > 0) {
                        if (cui_select(ui, "mic_sel", app->device_names, app->device_count,
                                       &app->selected_device, .disabled = busy, .width = CUI_FILL)) {
                            snprintf(app->saved_device, sizeof app->saved_device, "%s",
                                     app->devices[app->selected_device].name);
                            save_user_settings(app);
                            if (app->wake_standby) {
                                app->wake_rearm_pending = true;
                                cancel_wake_standby(app);
                            }
                        }
                    } else {
                        static const char *no_mic[] = { "No microphone" };
                        int zero = 0;
                        cui_select(ui, "mic_sel_empty", no_mic, 1, &zero, .disabled = true, .width = CUI_FILL);
                    }
                }
                if (cui_icon_button(ui, CUI_ICON_REFRESH_CW, .size = CUI_SIZE_SM,
                                    .tooltip = "Refresh microphones", .disabled = busy)) {
                    refresh_devices(app);
                    cui_toast(ui, "Microphones refreshed", .tone = CUI_TONE_INFO);
                }
            }
        }
    }
}

static void draw_file_control_card(cui_ctx *ui, tirava_app_t *app) {
    cui_card(ui, .width = CUI_FILL, .pad = UI_CARD_PAD, .gap = UI_CARD_GAP) {
        int drop = cui_dropzone(ui, "audio_drop",
                                .title = "Drop audio or video files",
                                .description = "WAV, MP3, FLAC, M4A, MP4, MKV, MOV, WEBM (parallel batch)",
                                .icon = CUI_ICON_UPLOAD,
                                .accept = TIRAVA_MEDIA_EXTS,
                                .compact = (app->file_active || app->file_path[0] != '\0'));
        if (drop == -1 && !app->file_active) {
            char chosen[1024];
            if (run_file_dialog(app, &(cui_file_dialog_opts){
                    .kind = CUI_FILE_OPEN,
                    .title = "Select Audio or Video File",
                    .filter_name = "Media Files",
                    .filter = TIRAVA_MEDIA_EXTS
                }, chosen, sizeof chosen)) {
                app->batch_active = false;
                app->batch_count = 0;
                app->batch_done_count = 0;
                snprintf(app->file_path, sizeof app->file_path, "%s", chosen);
                app->has_file_stats = false;
            }
        }

        cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
            cui_text(ui, "Batch output", .size = 11, .color = CUI_COLOR_TEXT_SECONDARY);
            cui_spacer(ui);
            static const char *fmt_items[] = { "TXT", "SRT", "VTT", "Both" };
            int bf = app->batch_export_fmt;
            cui_box(ui, .width = CUI_PX(216)) {
                if (cui_segmented(ui, "batch_fmt_seg", fmt_items, 4, &bf, .size = CUI_SIZE_SM, .full_width = true)) {
                    app->batch_export_fmt = bf;
                    save_user_settings(app);
                }
            }
        }

        if (app->file_path[0]) {
            cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
                cui_icon(ui, CUI_ICON_MUSIC, 15, CUI_COLOR_ACCENT);
                cui_text(ui, path_basename(app->file_path), .font = CUI_FONT_MEDIUM, .size = 13,
                         .width = CUI_FILL, .nowrap = true);
                if (app->batch_active) {
                    char qbuf[32];
                    snprintf(qbuf, sizeof qbuf, "%d / %d", app->batch_done_count, app->batch_count);
                    cui_badge(ui, qbuf, .tone = CUI_TONE_INFO, .size = CUI_SIZE_SM);
                }
                if (!app->file_active) {
                    if (cui_button(ui, "Transcribe", .icon = CUI_ICON_PLAY, .size = CUI_SIZE_SM,
                                   .variant = CUI_BUTTON_PRIMARY,
                                   .disabled = (!app->engine || (app->live_active && !app->wake_standby)))) {
                        if (app->engine && !tirava_engine_is_busy(app->engine)) {
                            clear_transcript(app);
                        }
                        if (!start_file_job(app, ui)) {
                            app->batch_active = false;
                            app->batch_count = 0;
                            app->batch_idx = 0;
                            app->batch_done_count = 0;
                        }
                    }
                } else {
                    if (cui_button(ui, "Cancel", .icon = CUI_ICON_X, .size = CUI_SIZE_SM,
                                   .variant = CUI_BUTTON_DANGER)) {
                        app->file_canceling = true;
                        tirava_engine_cancel(app->engine);
                    }
                }
            }
        }

        if (app->file_active) {
            char plbl[64];
            if (app->batch_active) {
                snprintf(plbl, sizeof plbl, "Parallel batch (%d/%d)...", app->batch_done_count, app->batch_count);
            } else {
                snprintf(plbl, sizeof plbl, "Transcribing media...");
            }
            cui_progress(ui, app->file_progress,
                         .label = plbl,
                         .show_value = true,
                         .dither = true,
                         .tone = CUI_TONE_ACCENT,
                         .width = CUI_FILL);
        } else if (app->has_file_stats) {
            cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER) {
                char dur_buf[48];
                snprintf(dur_buf, sizeof dur_buf, "%.2fs", app->last_file_audio_sec);
                cui_badge(ui, dur_buf, .icon = CUI_ICON_CLOCK, .tone = CUI_TONE_NEUTRAL, .size = CUI_SIZE_SM);
                if (app->last_file_elapsed_sec > 0.0) {
                    char rtf_buf[48];
                    snprintf(rtf_buf, sizeof rtf_buf, "%.1fx realtime",
                             app->last_file_audio_sec / app->last_file_elapsed_sec);
                    cui_badge(ui, rtf_buf, .icon = CUI_ICON_ZAP, .tone = CUI_TONE_SUCCESS, .size = CUI_SIZE_SM);
                }
            }
        }
    }
}

static void draw_transcript_area(cui_ctx *ui, tirava_app_t *app) {
    /* Compact toolbar: Live / History switch + actions */
    cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
        static const char *tr_tabs[] = { "Live", "History" };
        cui_segmented(ui, "tr_tab_seg", tr_tabs, 2, &app->transcript_tab, .size = CUI_SIZE_SM);

        char cnt_buf[32];
        snprintf(cnt_buf, sizeof cnt_buf, "%zu",
                 app->transcript_tab == 0 ? app->total_words : (size_t)app->history.count);
        cui_badge(ui, cnt_buf, .tone = CUI_TONE_NEUTRAL, .size = CUI_SIZE_SM);

        cui_spacer(ui);

        if (app->transcript_tab == 0) {
            if (app->seg_count > 0) {
                cui_copy_button(ui, "copy_transcript", app->plain_text ? app->plain_text : "");
            } else {
                cui_icon_button(ui, CUI_ICON_COPY, .size = CUI_SIZE_SM, .tooltip = "Copy transcript", .disabled = true);
            }

            if (cui_button(ui, "TXT", .icon = CUI_ICON_DOWNLOAD, .size = CUI_SIZE_SM,
                           .variant = CUI_BUTTON_OUTLINE, .disabled = (app->seg_count == 0))) {
                char out_path[1024];
                if (run_file_dialog(app, &(cui_file_dialog_opts){
                        .kind = CUI_FILE_SAVE,
                        .title = "Export Transcript as Text",
                        .filter_name = "Text File",
                        .filter = "txt",
                        .default_name = "transcript.txt"
                    }, out_path, sizeof out_path)) {
                    if (write_text_export(app, out_path, 0)) {
                        cui_toast(ui, "Exported TXT", .description = path_basename(out_path), .tone = CUI_TONE_SUCCESS);
                    } else {
                        cui_toast(ui, "Failed to write TXT file", .tone = CUI_TONE_DANGER);
                    }
                }
            }

            if (cui_button(ui, "SRT", .icon = CUI_ICON_FILE_TEXT, .size = CUI_SIZE_SM,
                           .variant = CUI_BUTTON_OUTLINE, .disabled = (app->seg_count == 0))) {
                char out_path[1024];
                if (run_file_dialog(app, &(cui_file_dialog_opts){
                        .kind = CUI_FILE_SAVE,
                        .title = "Export Transcript as Subtitles (SRT)",
                        .filter_name = "SubRip Subtitles",
                        .filter = "srt",
                        .default_name = "transcript.srt"
                    }, out_path, sizeof out_path)) {
                    if (write_text_export(app, out_path, 1)) {
                        cui_toast(ui, "Exported SRT", .description = path_basename(out_path), .tone = CUI_TONE_SUCCESS);
                    } else {
                        cui_toast(ui, "Failed to write SRT file", .tone = CUI_TONE_DANGER);
                    }
                }
            }

            if (cui_button(ui, "VTT", .size = CUI_SIZE_SM,
                           .variant = CUI_BUTTON_OUTLINE, .disabled = (app->seg_count == 0),
                           .tooltip = "Export WebVTT subtitles")) {
                char out_path[1024];
                if (run_file_dialog(app, &(cui_file_dialog_opts){
                        .kind = CUI_FILE_SAVE,
                        .title = "Export Transcript as WebVTT",
                        .filter_name = "WebVTT Subtitles",
                        .filter = "vtt",
                        .default_name = "transcript.vtt"
                    }, out_path, sizeof out_path)) {
                    if (write_text_export(app, out_path, 2)) {
                        cui_toast(ui, "Exported VTT", .description = path_basename(out_path), .tone = CUI_TONE_SUCCESS);
                    } else {
                        cui_toast(ui, "Failed to write VTT file", .tone = CUI_TONE_DANGER);
                    }
                }
            }

            if (cui_icon_button(ui, CUI_ICON_TRASH_2, .size = CUI_SIZE_SM, .tooltip = "Clear transcript",
                                .disabled = (app->seg_count == 0 && !app->partial_open && !app->partial_tail))) {
                clear_transcript(app);
            }
        } else {
            if (cui_icon_button(ui, CUI_ICON_TRASH_2, .size = CUI_SIZE_SM, .tooltip = "Clear history",
                                .disabled = (app->history.count == 0))) {
                tirava_history_clear(&app->history);
            }
        }
    }

    /* Scrollable transcript or history card */
    const float surface_r = ui_surface_radius(ui);
    const float list_inner_r = ui_inner_radius(ui, UI_SCROLL_PAD);
    cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .bg = CUI_COLOR_SURFACE,
            .border = 1, .border_color = CUI_COLOR_BORDER, .radius = surface_r, .clip = true) {
        if (app->transcript_tab == 1) {
            if (app->history.count == 0) {
                cui_column(ui, .width = CUI_FILL, .height = CUI_FILL,
                           .justify = CUI_JUSTIFY_CENTER, .align = CUI_ALIGN_CENTER, .gap = 6, .pad = 16) {
                    cui_icon(ui, CUI_ICON_HISTORY, 26, CUI_COLOR_TEXT_MUTED);
                    cui_text(ui, "No dictation history yet", .font = CUI_FONT_MEDIUM, .size = 14);
                    cui_text(ui, "Completed recordings appear here for 1-click copy.",
                             .size = 12, .color = CUI_COLOR_TEXT_SECONDARY, .align = CUI_TEXT_CENTER);
                }
            } else {
                cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 0) {
                    cui_box(ui, .width = CUI_FILL, .pad_x = UI_SCROLL_PAD, .pad_top = UI_SCROLL_PAD, .pad_bottom = 0) {
                        cui_search(ui, "hist_search", app->history_search, sizeof app->history_search,
                                   .placeholder = "Search history...", .size = CUI_SIZE_SM, .width = CUI_FILL);
                    }
                    cui_scroll(ui, .id = "history_scroll", .width = CUI_FILL, .height = CUI_FILL,
                               .pad = UI_SCROLL_PAD, .gap = UI_SCROLL_GAP, .fade_edges = true) {
                        int remove_idx = -1;
                        int shown = 0;
                        for (int i = 0; i < app->history.count; i++) {
                            const tirava_history_item_t *hi = &app->history.items[i];
                            if (app->history_search[0]) {
                                bool m = contains_icase(hi->text, app->history_search) ||
                                         contains_icase(hi->lang, app->history_search) ||
                                         contains_icase(hi->timestamp, app->history_search);
                                if (!m) continue;
                            }
                            shown++;
                            cui_push_id_int(ui, i);
                            cui_column(ui, .width = CUI_FILL, .pad_x = UI_INNER_PAD_X, .pad_y = UI_INNER_PAD_Y,
                                       .gap = 5, .radius = list_inner_r, .bg = CUI_COLOR_SURFACE_MUTED) {
                                cui_row(ui, .gap = 4, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
                                    cui_text(ui, hi->timestamp, .font = CUI_FONT_MONO, .size = 11,
                                             .color = CUI_COLOR_TEXT_MUTED, .tabular = true);
                                    if (hi->lang[0]) {
                                        cui_badge(ui, hi->lang, .tone = CUI_TONE_NEUTRAL, .size = CUI_SIZE_SM);
                                    }
                                    cui_spacer(ui);
                                    if (cui_icon_button(ui, CUI_ICON_SEND, .size = CUI_SIZE_SM,
                                                        .tooltip = "Paste into previous window")) {
                                        free(app->pending_paste_text);
                                        app->pending_paste_text = dup_str(hi->text ? hi->text : "");
                                        app->pending_paste_at = tirava_sys_monotonic_sec() + 0.06;
                                        cui_request_wakeup(ui, 0.06f);
                                        HWND ph = app_get_hwnd(app);
                                        if (ph && app->window_visible) {
                                            app->window_visible = false;
                                            ShowWindow(ph, SW_HIDE);
                                            app->tray_dirty = true;
                                        }
                                        if (app->prev_fg_hwnd && IsWindow(app->prev_fg_hwnd)) {
                                            SetForegroundWindow(app->prev_fg_hwnd);
                                        }
                                    }
                                    cui_copy_button(ui, "copy_hist", hi->text ? hi->text : "");
                                    if (cui_icon_button(ui, CUI_ICON_TRASH_2, .size = CUI_SIZE_SM,
                                                        .tooltip = "Delete item")) {
                                        remove_idx = i;
                                    }
                                }
                                cui_text(ui, hi->text ? hi->text : "",
                                         .size = 13, .line_height = 1.55f,
                                         .direction = CUI_DIRECTION_AUTO, .width = CUI_FILL);
                            }
                            cui_pop_id(ui);
                        }
                        if (shown == 0) {
                            cui_column(ui, .width = CUI_FILL, .pad = 24, .align = CUI_ALIGN_CENTER) {
                                cui_text(ui, "No matching history items.",
                                         .size = 12, .color = CUI_COLOR_TEXT_MUTED);
                            }
                        }
                        if (remove_idx >= 0) {
                            tirava_history_remove(&app->history, remove_idx);
                        }
                    }
                }
            }
        } else {
            bool has_partial = (app->partial_open && app->partial_open[0]) || (app->partial_tail && app->partial_tail[0]);
            if (app->seg_count == 0 && !has_partial) {
                cui_column(ui, .width = CUI_FILL, .height = CUI_FILL,
                           .justify = CUI_JUSTIFY_CENTER, .align = CUI_ALIGN_CENTER, .gap = 6, .pad = 16) {
                    if (app->active_mode == 0) {
                        cui_icon(ui, CUI_ICON_MIC, 28, CUI_COLOR_TEXT_MUTED);
                        cui_text(ui, "Ready to transcribe", .font = CUI_FONT_MEDIUM, .size = 15);
                        cui_text(ui, "Click Start Recording or press your shortcut.",
                                 .size = 12, .color = CUI_COLOR_TEXT_SECONDARY, .align = CUI_TEXT_CENTER);
                    } else {
                        cui_icon(ui, CUI_ICON_FILE_TEXT, 28, CUI_COLOR_TEXT_MUTED);
                        cui_text(ui, "No transcript yet", .font = CUI_FONT_MEDIUM, .size = 15);
                        cui_text(ui, "Drop audio or video files above.",
                                 .size = 12, .color = CUI_COLOR_TEXT_SECONDARY, .align = CUI_TEXT_CENTER);
                    }
                }
            } else {
                cui_scroll(ui, .id = "transcript_scroll", .width = CUI_FILL, .height = CUI_FILL,
                           .pad = UI_CARD_PAD, .gap = UI_CARD_GAP, .fade_edges = true) {
                    for (size_t i = 0; i < app->seg_count; i++) {
                        const segment_t *s = &app->segments[i];
                        cui_push_id_int(ui, (int)i);
                        cui_row(ui, .gap = 8, .align = CUI_ALIGN_START, .width = CUI_FILL) {
                            if (app->show_timestamps) {
                                char ts[32];
                                fmt_mmss(ts, sizeof ts, s->start, true);
                                cui_text(ui, ts, .font = CUI_FONT_MONO, .size = 11,
                                         .color = CUI_COLOR_TEXT_MUTED, .tabular = true,
                                         .width = CUI_PX(54), .nowrap = true);
                            }
                            cui_text(ui, s->text ? s->text : "",
                                     .size = 14, .line_height = 1.6f,
                                     .direction = CUI_DIRECTION_AUTO, .width = CUI_FILL);
                        }
                        cui_pop_id(ui);
                    }

                    if (has_partial) {
                        cui_column(ui, .width = CUI_FILL, .pad_x = UI_INNER_PAD_X, .pad_y = UI_INNER_PAD_Y,
                                   .gap = 4, .radius = ui_inner_radius(ui, UI_CARD_PAD),
                                   .bg = CUI_COLOR_SURFACE_MUTED) {
                            if (app->partial_open && app->partial_open[0]) {
                                cui_text(ui, app->partial_open,
                                         .size = 14, .line_height = 1.55f,
                                         .color = CUI_COLOR_TEXT_SECONDARY,
                                         .direction = CUI_DIRECTION_AUTO, .width = CUI_FILL);
                            }
                            if (app->partial_tail && app->partial_tail[0]) {
                                cui_text(ui, app->partial_tail,
                                         .size = 14, .line_height = 1.55f,
                                         .color = CUI_COLOR_TEXT_MUTED,
                                         .direction = CUI_DIRECTION_AUTO, .width = CUI_FILL);
                            }
                        }
                    }
                }
                if (app->scroll_to_bottom_pending && app->auto_scroll) {
                    cui_scroll_to(ui, "transcript_scroll", 1e9f);
                    app->scroll_to_bottom_pending = false;
                }
            }
        }
    }
}

typedef struct palette_swatch {
    cui_accent id;
    const char *label;
    uint32_t rgb_light;
    uint32_t rgb_dark;
} palette_swatch_t;

static const palette_swatch_t kPaletteSwatches[CUI_ACCENT_COUNT] = {
    { CUI_ACCENT_BLUE,    "Blue",    0x0562EFu, 0x6BA3FFu },
    { CUI_ACCENT_VIOLET,  "Violet",  0x7747FFu, 0xA78BFFu },
    { CUI_ACCENT_GREEN,   "Green",   0x00864Bu, 0x53DCA6u },
    { CUI_ACCENT_AMBER,   "Amber",   0xF3AD20u, 0xFFCB62u },
    { CUI_ACCENT_ORANGE,  "Orange",  0xC25300u, 0xFFAD5Eu },
    { CUI_ACCENT_CORAL,   "Coral",   0xD1403Au, 0xFF9386u },
    { CUI_ACCENT_ROSE,    "Rose",    0xD23286u, 0xFF8BC5u },
    { CUI_ACCENT_NEUTRAL, "Neutral", 0x52525Bu, 0xA1A1AAu }
};

static const palette_swatch_t *find_palette_swatch(int accent_id) {
    for (int i = 0; i < (int)CUI_ACCENT_COUNT; i++) {
        if ((int)kPaletteSwatches[i].id == accent_id) {
            return &kPaletteSwatches[i];
        }
    }
    return &kPaletteSwatches[0];
}

static void reset_cui_standard_surface(cui_ctx *ui, int accent_idx) {
    if (accent_idx < 0 || accent_idx >= (int)CUI_ACCENT_COUNT) {
        accent_idx = (int)CUI_ACCENT_BLUE;
    }
    int temp = (accent_idx + 1) % (int)CUI_ACCENT_COUNT;
    cui_set_accent(ui, (cui_accent)temp);
    cui_set_accent(ui, (cui_accent)accent_idx);
}

static void apply_surface_style_override(cui_ctx *ui, const tirava_app_t *app) {
    if (app->surface_style == 0) return;
    cui_theme *t = cui_theme_get(ui);
    if (!t) return;
    bool dark = app->dark_theme;

    if (app->surface_style == 1) {
        const palette_swatch_t *sw = find_palette_swatch(app->accent_color);
        cui_color acc = CUI_RGB(dark ? sw->rgb_dark : sw->rgb_light);
        if (dark) {
            t->colors[CUI_TOKEN_BACKGROUND]     = cui_mix(CUI_RGB(0x111216u), acc, 0.08f);
            t->colors[CUI_TOKEN_SURFACE]        = cui_mix(CUI_RGB(0x171920u), acc, 0.09f);
            t->colors[CUI_TOKEN_SURFACE_RAISED] = cui_mix(CUI_RGB(0x1E212Bu), acc, 0.11f);
            t->colors[CUI_TOKEN_SURFACE_MUTED]  = cui_mix(CUI_RGB(0x21242Fu), acc, 0.12f);
            t->colors[CUI_TOKEN_BORDER]         = cui_mix(CUI_RGB(0x2B2F3Cu), acc, 0.16f);
            t->colors[CUI_TOKEN_BORDER_SUBTLE]  = cui_mix(CUI_RGB(0x222631u), acc, 0.13f);
        } else {
            t->colors[CUI_TOKEN_BACKGROUND]     = cui_mix(CUI_RGB(0xF8F8FAu), acc, 0.03f);
            t->colors[CUI_TOKEN_SURFACE]        = cui_mix(CUI_RGB(0xFFFFFFu), acc, 0.02f);
            t->colors[CUI_TOKEN_SURFACE_RAISED] = cui_mix(CUI_RGB(0xFFFFFFu), acc, 0.02f);
            t->colors[CUI_TOKEN_SURFACE_MUTED]  = cui_mix(CUI_RGB(0xF2F3F6u), acc, 0.06f);
            t->colors[CUI_TOKEN_BORDER]         = cui_mix(CUI_RGB(0xDFE2E8u), acc, 0.14f);
            t->colors[CUI_TOKEN_BORDER_SUBTLE]  = cui_mix(CUI_RGB(0xEAECEFu), acc, 0.09f);
        }
    } else if (app->surface_style == 2) {
        if (dark) {
            t->colors[CUI_TOKEN_BACKGROUND]     = CUI_RGB(0x07080Bu);
            t->colors[CUI_TOKEN_SURFACE]        = CUI_RGB(0x111318u);
            t->colors[CUI_TOKEN_SURFACE_RAISED] = CUI_RGB(0x181B22u);
            t->colors[CUI_TOKEN_SURFACE_MUTED]  = CUI_RGB(0x171A21u);
            t->colors[CUI_TOKEN_BORDER]         = CUI_RGB(0x2E3340u);
            t->colors[CUI_TOKEN_BORDER_SUBTLE]  = CUI_RGB(0x20242Eu);
        } else {
            t->colors[CUI_TOKEN_BACKGROUND]     = CUI_RGB(0xF6F7F9u);
            t->colors[CUI_TOKEN_SURFACE]        = CUI_RGB(0xFFFFFFu);
            t->colors[CUI_TOKEN_SURFACE_RAISED] = CUI_RGB(0xFFFFFFu);
            t->colors[CUI_TOKEN_SURFACE_MUTED]  = CUI_RGB(0xECEEF2u);
            t->colors[CUI_TOKEN_BORDER]         = CUI_RGB(0xB8C0CCu);
            t->colors[CUI_TOKEN_BORDER_SUBTLE]  = CUI_RGB(0xD5DBE3u);
        }
    }
}

static void draw_settings_view(cui_ctx *ui, tirava_app_t *app) {
    if (!app->settings_draft_synced) {
        sync_settings_draft(app);
    }

    cui_scroll(ui, .id = "settings_scroll", .width = CUI_FILL, .height = CUI_FILL,
               .pad = UI_PAGE_PAD, .gap = UI_SECTION_GAP, .fade_edges = true) {
        /* 1. Dictation & Shortcut */
        cui_card(ui, .width = CUI_FILL, .pad = UI_CARD_PAD, .gap = UI_CARD_GAP) {
            cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER) {
                cui_icon(ui, CUI_ICON_KEYBOARD, 15, CUI_COLOR_ACCENT);
                cui_text(ui, "Dictation & Shortcuts", .font = CUI_FONT_MEDIUM, .size = 13);
            }

            static const char *trig_items[] = { "Toggle", "Hold (PTT)", "Smart" };
            int trig = app->trigger_mode;
            if (cui_segmented(ui, "trigger_mode_seg", trig_items, 3, &trig, .size = CUI_SIZE_SM, .full_width = true)) {
                app->trigger_mode = trig;
                app->ptt_active = false;
                app->smart_hk_holding = false;
                save_user_settings(app);
            }
            if (app->trigger_mode == 2) {
                cui_text(ui, "Tap = toggle recording \xC2\xB7 Hold (0.32s+) = Push-to-Talk \xC2\xB7 Esc = cancel",
                         .size = 10, .color = CUI_COLOR_TEXT_SECONDARY, .width = CUI_FILL);
            }

            draw_hotkey_slot_row(ui, app, 0, "Primary shortcut", "set_hk0");
            cui_separator(ui);
            draw_hotkey_slot_row(ui, app, 1, "Secondary language shortcut", "set_hk1");

            cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
                cui_text(ui, "Secondary language", .size = 11, .color = CUI_COLOR_TEXT_SECONDARY, .width = CUI_FILL);
                cui_box(ui, .width = CUI_PX(96)) {
                    if (app->lang_count > 0) {
                        int idx2 = 0;
                        for (int i = 0; i < app->lang_count; i++) {
                            if (_stricmp(app->langs[i], app->hotkey2_lang) == 0) {
                                idx2 = i;
                                break;
                            }
                        }
                        if (cui_select(ui, "hk2_lang_sel", app->lang_ptrs, app->lang_count, &idx2, .width = CUI_FILL)) {
                            snprintf(app->hotkey2_lang, sizeof app->hotkey2_lang, "%s", app->langs[idx2]);
                            save_user_settings(app);
                        }
                    } else {
                        const char *saved_ptr[1] = { app->hotkey2_lang[0] ? app->hotkey2_lang : "en" };
                        int zero = 0;
                        cui_select(ui, "hk2_lang_dis", saved_ptr, 1, &zero, .disabled = true, .width = CUI_FILL);
                    }
                }
            }

            cui_separator(ui);

            bool live_type = app->live_type;
            if (cui_switch(ui, "Live word-by-word typing", &live_type)) {
                app->live_type = live_type;
                save_user_settings(app);
            }

            bool chk_field = app->check_text_field;
            if (cui_switch(ui, "Detect text box before typing (clipboard fallback)", &chk_field)) {
                app->check_text_field = chk_field;
                save_user_settings(app);
            }

            static const char *type_items[] = { "Unicode (Direct)", "Paste (Ctrl+V)" };
            int tm = (app->type_mode == TIRAVA_TYPE_CLIPBOARD_PASTE) ? 1 : 0;
            cui_text(ui, "Typing method", .size = 11, .color = CUI_COLOR_TEXT_SECONDARY);
            if (cui_segmented(ui, "dict_type_seg", type_items, 2, &tm, .size = CUI_SIZE_SM, .full_width = true)) {
                app->type_mode = (tm == 1) ? TIRAVA_TYPE_CLIPBOARD_PASTE : TIRAVA_TYPE_UNICODE;
                save_user_settings(app);
            }

            bool snd = app->sound_cue;
            if (cui_switch(ui, "Sound chime on start/stop", &snd)) {
                app->sound_cue = snd;
                save_user_settings(app);
            }

            bool ov = app->show_overlay;
            if (cui_switch(ui, "Floating recording indicator", &ov)) {
                app->show_overlay = ov;
                if (!ov && app->dictation) {
                    tirava_dictation_set_overlay(app->dictation, false, NULL, false, 0.0f);
                }
                save_user_settings(app);
            }

            static const char *pos_items[] = { "Bottom", "Top", "Right" };
            int pp = (int)app->pill_pos;
            cui_text(ui, "Pill position", .size = 11, .color = CUI_COLOR_TEXT_SECONDARY);
            if (cui_segmented(ui, "pill_pos_seg", pos_items, 3, &pp, .size = CUI_SIZE_SM, .full_width = true)) {
                app->pill_pos = (tirava_pill_pos_t)pp;
                if (app->dictation) {
                    tirava_dictation_set_pill_position(app->dictation, app->pill_pos);
                }
                save_user_settings(app);
            }

            static const char *duck_items[] = { "Keep", "Lower", "Mute" };
            int dm = (int)app->duck_mode;
            cui_text(ui, "System audio while recording", .size = 11, .color = CUI_COLOR_TEXT_SECONDARY);
            if (cui_segmented(ui, "duck_mode_seg", duck_items, 3, &dm, .size = CUI_SIZE_SM, .full_width = true)) {
                app->duck_mode = (tirava_duck_mode_t)dm;
                save_user_settings(app);
            }
        }

        /* 2. Voice Commands & Spoken Punctuation */
        cui_card(ui, .width = CUI_FILL, .pad = UI_CARD_PAD, .gap = UI_CARD_GAP) {
            int active_n = 0;
            for (int i = 0; i < app->voice_cmds.count; i++) {
                if (app->voice_cmds.items[i].enabled) active_n++;
            }

            cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
                cui_icon(ui, CUI_ICON_COMMAND, 15, CUI_COLOR_ACCENT);
                cui_text(ui, "Voice Commands", .font = CUI_FONT_MEDIUM, .size = 13);
                cui_spacer(ui);
                if (app->voice_commands) {
                    char abuf[32];
                    snprintf(abuf, sizeof abuf, "%d active", active_n);
                    cui_badge(ui, abuf, .tone = CUI_TONE_ACCENT, .dot = true, .size = CUI_SIZE_SM);
                } else {
                    cui_badge(ui, "Off", .tone = CUI_TONE_NEUTRAL, .size = CUI_SIZE_SM);
                }
            }

            bool vcmd = app->voice_commands;
            if (cui_switch(ui, "Enable voice commands & punctuation", &vcmd)) {
                app->voice_commands = vcmd;
                save_user_settings(app);
            }

            const float vc_inner_r = ui_inner_radius(ui, UI_CARD_PAD);
            cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
                char list_lbl[48];
                snprintf(list_lbl, sizeof list_lbl, "Commands list (%d)", app->voice_cmds.count);
                if (cui_button(ui, list_lbl,
                               .icon = app->vc_editor_open ? CUI_ICON_CHEVRON_DOWN : CUI_ICON_CHEVRON_RIGHT,
                               .variant = CUI_BUTTON_OUTLINE, .size = CUI_SIZE_SM, .width = CUI_FILL)) {
                    app->vc_editor_open = !app->vc_editor_open;
                }
                if (cui_icon_button(ui, CUI_ICON_ROTATE_CCW, .size = CUI_SIZE_SM,
                                    .tooltip = "Reset default commands")) {
                    tirava_voice_cmds_reset(&app->voice_cmds);
                    app->vc_edit_index = -1;
                    app->vc_new_phrase[0] = '\0';
                    app->vc_new_replace[0] = '\0';
                    app->vc_new_kind = 0;
                    cui_toast(ui, "Voice commands reset to defaults", .tone = CUI_TONE_INFO);
                }
            }

            if (app->vc_editor_open) {
                bool submit_cmd = false;
                cui_column(ui, .width = CUI_FILL, .bg = CUI_COLOR_SURFACE_MUTED,
                           .radius = vc_inner_r, .pad_x = UI_INNER_PAD_X, .pad_y = UI_INNER_PAD_Y, .gap = 6) {
                    int p_res = cui_input(ui, "vc_phrase_in", app->vc_new_phrase, sizeof app->vc_new_phrase,
                                          .placeholder = "Spoken phrase (e.g. \xD9\x86\xD9\x82\xD8\xB7\xD9\x87 / new line)",
                                          .size = CUI_SIZE_SM, .width = CUI_FILL);
                    if (p_res & CUI_SUBMITTED) submit_cmd = true;

                    static const char *vc_kinds[] = { "Insert text", "Delete word", "Delete sentence" };
                    cui_segmented(ui, "vc_kind_seg", vc_kinds, 3, &app->vc_new_kind,
                                  .size = CUI_SIZE_SM, .full_width = true);

                    if (app->vc_new_kind == 0) {
                        int r_res = cui_input(ui, "vc_rep_in", app->vc_new_replace, sizeof app->vc_new_replace,
                                              .placeholder = "Output text (use \\n for new line)",
                                              .size = CUI_SIZE_SM, .width = CUI_FILL);
                        if (r_res & CUI_SUBMITTED) submit_cmd = true;
                    }

                    cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
                        bool is_edit = (app->vc_edit_index >= 0 && app->vc_edit_index < app->voice_cmds.count);
                        if (cui_button(ui, is_edit ? "Save" : "Add",
                                       .icon = is_edit ? CUI_ICON_CHECK : CUI_ICON_PLUS,
                                       .variant = CUI_BUTTON_PRIMARY, .size = CUI_SIZE_SM, .width = CUI_FILL)) {
                            submit_cmd = true;
                        }
                        if (is_edit) {
                            if (cui_button(ui, "Cancel", .variant = CUI_BUTTON_OUTLINE, .size = CUI_SIZE_SM)) {
                                app->vc_edit_index = -1;
                                app->vc_new_phrase[0] = '\0';
                                app->vc_new_replace[0] = '\0';
                                app->vc_new_kind = 0;
                            }
                        }
                    }

                    if (submit_cmd) {
                        if (tirava_voice_cmds_upsert(&app->voice_cmds, app->vc_edit_index,
                                                  app->vc_new_phrase, app->vc_new_replace,
                                                  (tirava_voice_cmd_kind_t)app->vc_new_kind)) {
                            app->vc_edit_index = -1;
                            app->vc_new_phrase[0] = '\0';
                            app->vc_new_replace[0] = '\0';
                            app->vc_new_kind = 0;
                            cui_toast(ui, "Voice command saved", .tone = CUI_TONE_SUCCESS);
                        } else {
                            cui_toast(ui, "Enter a phrase and output text", .tone = CUI_TONE_WARNING);
                        }
                    }
                }

                cui_search(ui, "vc_search_in", app->vc_search, sizeof app->vc_search,
                           .placeholder = "Filter commands...", .size = CUI_SIZE_SM, .width = CUI_FILL);

                cui_box(ui, .width = CUI_FILL, .height = CUI_PX(210), .bg = CUI_COLOR_SURFACE_MUTED,
                        .border = 1, .border_color = CUI_COLOR_BORDER, .radius = vc_inner_r, .clip = true) {
                    cui_scroll(ui, .id = "vc_list_scroll", .width = CUI_FILL, .height = CUI_FILL,
                               .pad = UI_SCROLL_PAD, .gap = 4, .fade_edges = true) {
                        int remove_idx = -1;
                        int shown = 0;
                        float row_r = vc_inner_r - 4.0f;
                        if (row_r < 6.0f) row_r = 6.0f;
                        for (int i = 0; i < app->voice_cmds.count; i++) {
                            tirava_voice_cmd_t *item = &app->voice_cmds.items[i];
                            char badge_buf[64];
                            vc_format_badge(item, badge_buf, sizeof badge_buf);
                            if (app->vc_search[0]) {
                                bool match = contains_icase(item->phrase, app->vc_search) ||
                                             contains_icase(item->ins_other, app->vc_search) ||
                                             contains_icase(item->ins_fa, app->vc_search) ||
                                             contains_icase(badge_buf, app->vc_search);
                                if (!match) continue;
                            }
                            shown++;
                            cui_push_id_int(ui, i);
                            cui_row(ui, .width = CUI_FILL, .bg = CUI_COLOR_SURFACE,
                                    .radius = row_r, .pad_x = 8, .pad_y = 5, .gap = 6,
                                    .align = CUI_ALIGN_CENTER) {
                                bool en = item->enabled;
                                if (cui_checkbox(ui, "##en", &en)) {
                                    item->enabled = en;
                                    tirava_voice_cmds_save(&app->voice_cmds);
                                }
                                cui_text(ui, item->phrase, .size = 12,
                                         .color = item->enabled ? CUI_COLOR_FOREGROUND : CUI_COLOR_TEXT_MUTED,
                                         .direction = CUI_DIRECTION_AUTO, .width = CUI_FILL, .nowrap = true);
                                cui_badge(ui, badge_buf,
                                          .tone = (item->kind == TIRAVA_VCMD_INSERT) ? CUI_TONE_NEUTRAL : CUI_TONE_WARNING,
                                          .size = CUI_SIZE_SM);
                                if (cui_icon_button(ui, CUI_ICON_PENCIL, .size = CUI_SIZE_SM,
                                                    .tooltip = "Edit command")) {
                                    app->vc_edit_index = i;
                                    snprintf(app->vc_new_phrase, sizeof app->vc_new_phrase, "%s", item->phrase);
                                    app->vc_new_kind = (int)item->kind;
                                    if (item->kind == TIRAVA_VCMD_INSERT) {
                                        vc_escape_text(item->ins_other[0] ? item->ins_other : item->ins_fa,
                                                       app->vc_new_replace, sizeof app->vc_new_replace);
                                    } else {
                                        app->vc_new_replace[0] = '\0';
                                    }
                                }
                                if (cui_icon_button(ui, CUI_ICON_TRASH_2, .size = CUI_SIZE_SM,
                                                    .tooltip = "Delete command")) {
                                    remove_idx = i;
                                }
                            }
                            cui_pop_id(ui);
                        }
                        if (shown == 0) {
                            cui_column(ui, .width = CUI_FILL, .pad = 16, .align = CUI_ALIGN_CENTER) {
                                cui_text(ui, "No matching commands.",
                                         .size = 11, .color = CUI_COLOR_TEXT_MUTED);
                            }
                        }
                        if (remove_idx >= 0) {
                            tirava_voice_cmds_remove(&app->voice_cmds, remove_idx);
                            if (app->vc_edit_index == remove_idx) {
                                app->vc_edit_index = -1;
                                app->vc_new_phrase[0] = '\0';
                                app->vc_new_replace[0] = '\0';
                                app->vc_new_kind = 0;
                            } else if (app->vc_edit_index > remove_idx) {
                                app->vc_edit_index--;
                            }
                        }
                    }
                }
            }
        }

        /* 3. Hands-Free Wake Phrase */
        cui_card(ui, .width = CUI_FILL, .pad = UI_CARD_PAD, .gap = UI_CARD_GAP) {
            cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
                cui_icon(ui, CUI_ICON_AUDIO_LINES, 15, CUI_COLOR_ACCENT);
                cui_text(ui, "Wake Phrase (Hands-Free)", .font = CUI_FONT_MEDIUM, .size = 13);
                cui_spacer(ui);
                if (app->wake_triggered) {
                    cui_badge(ui, "Active", .tone = CUI_TONE_DANGER, .dot = true, .size = CUI_SIZE_SM);
                } else if (app->wake_standby) {
                    cui_badge(ui, "Listening", .tone = CUI_TONE_INFO, .dot = true, .size = CUI_SIZE_SM);
                } else {
                    cui_badge(ui, "Off", .tone = CUI_TONE_NEUTRAL, .size = CUI_SIZE_SM);
                }
            }

            bool wake_en = app->wake_enabled;
            if (cui_switch(ui, "Listen for wake phrase in background", &wake_en)) {
                app->wake_enabled = wake_en;
                if (wake_en) {
                    if (app->engine) {
                        app->wake_rearm_pending = true;
                    } else {
                        cui_toast(ui, "Load a model to enable Wake Phrase", .tone = CUI_TONE_WARNING);
                    }
                } else {
                    app->wake_rearm_pending = false;
                    cancel_wake_standby(app);
                }
                save_user_settings(app);
                app->tray_dirty = true;
            }

            int in_res = cui_input(ui, "wake_phrases_in", app->wake_phrases, sizeof app->wake_phrases,
                                   .label = "Trigger phrases (comma-separated)",
                                   .placeholder = "hey tirava, \xD8\xA8\xD9\x86\xD9\x88\xDB\x8C\xD8\xB3",
                                   .width = CUI_FILL);
            if (in_res & (CUI_CHANGED | CUI_SUBMITTED)) {
                save_user_settings(app);
                if (app->wake_enabled && !app->wake_phrases[0] && app->wake_standby) {
                    cancel_wake_standby(app);
                } else if (app->wake_enabled && app->wake_phrases[0] && !app->live_active && !app->file_active) {
                    app->wake_rearm_pending = true;
                }
            }

            static const char *stop_items[] = { "2s", "3s", "5s", "Manual" };
            int sm = app->wake_silence_mode;
            cui_text(ui, "Auto-stop after silence", .size = 11, .color = CUI_COLOR_TEXT_SECONDARY);
            if (cui_segmented(ui, "wake_stop_seg", stop_items, 4, &sm, .size = CUI_SIZE_SM, .full_width = true)) {
                app->wake_silence_mode = sm;
                save_user_settings(app);
            }

            cui_text(ui, "Matches active model language. Say phrase to dictate hands-free.",
                     .size = 11, .color = CUI_COLOR_TEXT_MUTED, .width = CUI_FILL);
        }

        /* 4. Appearance & Color Palette */
        cui_card(ui, .width = CUI_FILL, .pad = UI_CARD_PAD, .gap = UI_CARD_GAP) {
            const palette_swatch_t *cur_sw = find_palette_swatch(app->accent_color);
            cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
                cui_icon(ui, CUI_ICON_PALETTE, 15, CUI_COLOR_ACCENT);
                cui_text(ui, "Appearance & Palette", .font = CUI_FONT_MEDIUM, .size = 13);
                cui_spacer(ui);
                cui_badge(ui, cur_sw->label, .tone = CUI_TONE_ACCENT, .size = CUI_SIZE_SM);
            }

            static const char *theme_items[] = { "Light", "Dark" };
            int th = app->dark_theme ? 1 : 0;
            cui_text(ui, "Theme mode", .size = 11, .color = CUI_COLOR_TEXT_SECONDARY);
            if (cui_segmented(ui, "theme_mode_seg", theme_items, 2, &th, .size = CUI_SIZE_SM, .full_width = true)) {
                app->dark_theme = (th == 1);
                cui_set_theme(ui, app->dark_theme ? CUI_THEME_DARK : CUI_THEME_LIGHT);
                apply_dwm_popover_chrome(app_get_hwnd(app), app->dark_theme);
                save_user_settings(app);
            }

            cui_text(ui, "Accent color", .size = 11, .color = CUI_COLOR_TEXT_SECONDARY);
            cui_box(ui, .dir = CUI_GRID, .columns = 4, .gap = 6, .width = CUI_FILL) {
                for (int i = 0; i < (int)CUI_ACCENT_COUNT; i++) {
                    const palette_swatch_t *sw = &kPaletteSwatches[i];
                    bool selected = (app->accent_color == (int)sw->id);
                    cui_color sw_col = CUI_RGB(app->dark_theme ? sw->rgb_dark : sw->rgb_light);
                    cui_color chk_col = (app->dark_theme || sw->id == CUI_ACCENT_AMBER)
                                        ? CUI_RGB(0x111318u)
                                        : CUI_RGB(0xFFFFFFu);
                    cui_push_id_int(ui, i);
                    bool clicked = cui_card_begin(ui, &(cui_card_opts){
                        .hoverable = true,
                        .selected = selected,
                        .pad_x = 6,
                        .pad_y = 6,
                        .gap = 4,
                        .align = CUI_ALIGN_CENTER,
                        .width = CUI_FILL
                    });
                    cui_box(ui, .width = CUI_PX(20), .height = CUI_PX(20), .radius = 10,
                            .bg = sw_col, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER) {
                        if (selected) {
                            cui_icon(ui, CUI_ICON_CHECK, 11, chk_col);
                        }
                    }
                    cui_text(ui, sw->label, .size = 11,
                             .color = selected ? CUI_COLOR_FOREGROUND : CUI_COLOR_TEXT_SECONDARY);
                    cui_card_end(ui);
                    if (clicked && !selected) {
                        app->accent_color = (int)sw->id;
                        cui_set_accent(ui, sw->id);
                        save_user_settings(app);
                    }
                    cui_pop_id(ui);
                }
            }

            static const char *surf_items[] = { "Standard", "Tinted", "Contrast" };
            int ss = app->surface_style;
            cui_text(ui, "Surface style", .size = 11, .color = CUI_COLOR_TEXT_SECONDARY);
            if (cui_segmented(ui, "surf_style_seg", surf_items, 3, &ss, .size = CUI_SIZE_SM, .full_width = true)) {
                app->surface_style = ss;
                if (ss == 0) {
                    reset_cui_standard_surface(ui, app->accent_color);
                }
                save_user_settings(app);
            }
        }

        /* 5. System, Decoding & Display */
        cui_card(ui, .width = CUI_FILL, .pad = UI_CARD_PAD, .gap = UI_CARD_GAP) {
            cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER) {
                cui_icon(ui, CUI_ICON_SLIDERS_HORIZONTAL, 15, CUI_COLOR_ACCENT);
                cui_text(ui, "System & Display", .font = CUI_FONT_MEDIUM, .size = 13);
            }

            bool startup = app->run_at_startup;
            if (cui_switch(ui, "Run at Windows startup", &startup)) {
                if (tirava_startup_set_enabled(startup)) {
                    app->run_at_startup = startup;
                    cui_toast(ui, startup ? "Added to Windows startup" : "Removed from Windows startup",
                              .tone = CUI_TONE_SUCCESS);
                } else {
                    cui_toast(ui, "Could not update startup setting", .tone = CUI_TONE_DANGER);
                }
            }

            static const char *qual_items[] = { "Fast (Beam 1)", "Accurate (Beam 4)" };
            if (cui_segmented(ui, "quality_seg", qual_items, 2, &app->quality_idx,
                              .size = CUI_SIZE_SM, .full_width = true)) {
                save_user_settings(app);
            }
            if (cui_switch(ui, "Low CPU mode", &app->low_cpu)) save_user_settings(app);
            if (cui_switch(ui, "Show timestamps", &app->show_timestamps)) save_user_settings(app);
            if (cui_switch(ui, "Auto-scroll transcript", &app->auto_scroll)) save_user_settings(app);
        }

        /* 3. Model & CPU */
        cui_card(ui, .width = CUI_FILL, .pad = UI_CARD_PAD, .gap = UI_CARD_GAP) {
            cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
                cui_icon(ui, CUI_ICON_CPU, 15, CUI_COLOR_ACCENT);
                cui_text(ui, "Model & CPU", .font = CUI_FONT_MEDIUM, .size = 13);
                cui_spacer(ui);
                if (app->has_persian_font) {
                    cui_badge(ui, app->loaded_font_name, .tone = CUI_TONE_NEUTRAL, .icon = CUI_ICON_TYPE, .size = CUI_SIZE_SM);
                }
            }

            cui_row(ui, .gap = 6, .align = CUI_ALIGN_END, .width = CUI_FILL) {
                cui_input(ui, "cfg_model", app->draft_model, sizeof app->draft_model,
                          .label = "ASR Model (.tzf)", .placeholder = "models\\fa.tzf", .width = CUI_FILL);
                if (cui_icon_button(ui, CUI_ICON_FOLDER_OPEN, .size = CUI_SIZE_SM, .tooltip = "Browse .tzf")) {
                    char chosen[1024];
                    if (run_file_dialog(app, &(cui_file_dialog_opts){
                            .kind = CUI_FILE_OPEN, .title = "Select ASR Model",
                            .filter_name = "Speech Model", .filter = "tzf"
                        }, chosen, sizeof chosen)) {
                        snprintf(app->draft_model, sizeof app->draft_model, "%s", chosen);
                    }
                }
            }

            cui_row(ui, .gap = 6, .align = CUI_ALIGN_END, .width = CUI_FILL) {
                cui_input(ui, "cfg_vad", app->draft_vad, sizeof app->draft_vad,
                          .label = "Silero VAD (.onnx)", .placeholder = "models\\silero_vad.onnx", .width = CUI_FILL);
                if (cui_icon_button(ui, CUI_ICON_FOLDER_OPEN, .size = CUI_SIZE_SM, .tooltip = "Browse silero_vad.onnx")) {
                    char chosen[1024];
                    if (run_file_dialog(app, &(cui_file_dialog_opts){
                            .kind = CUI_FILE_OPEN, .title = "Select Silero VAD",
                            .filter_name = "ONNX Model", .filter = "onnx"
                        }, chosen, sizeof chosen)) {
                        snprintf(app->draft_vad, sizeof app->draft_vad, "%s", chosen);
                    }
                }
            }

            cui_row(ui, .gap = 6, .align = CUI_ALIGN_END, .width = CUI_FILL) {
                cui_input(ui, "cfg_para", app->draft_para, sizeof app->draft_para,
                          .label = "Paragraph Model (.tpar, optional)", .placeholder = "Optional", .width = CUI_FILL);
                if (cui_icon_button(ui, CUI_ICON_FOLDER_OPEN, .size = CUI_SIZE_SM, .tooltip = "Browse .tpar")) {
                    char chosen[1024];
                    if (run_file_dialog(app, &(cui_file_dialog_opts){
                            .kind = CUI_FILE_OPEN, .title = "Select Paragraph Model",
                            .filter_name = "Paragraph Model", .filter = "tpar"
                        }, chosen, sizeof chosen)) {
                        snprintf(app->draft_para, sizeof app->draft_para, "%s", chosen);
                    }
                }
            }

            float max_t = (app->cpu.logical_cpus > 1) ? (float)app->cpu.logical_cpus : 1.0f;
            cui_slider(ui, "Inference threads", &app->draft_threads, 1.0f, max_t,
                       .step = 1.0f, .show_value = true, .width = CUI_FILL);

            cui_switch(ui, "Pin to P-cores on hybrid CPUs", &app->draft_pin_pcores);

            if (cui_button(ui, "Apply & Reload Engine", .icon = CUI_ICON_CHECK,
                           .variant = CUI_BUTTON_PRIMARY, .width = CUI_FILL,
                           .disabled = ((app->live_active && !app->wake_standby) || app->file_active))) {
                snprintf(app->model_path, sizeof app->model_path, "%s", app->draft_model);
                snprintf(app->vad_path, sizeof app->vad_path, "%s", app->draft_vad);
                snprintf(app->para_path, sizeof app->para_path, "%s", app->draft_para);
                app->threads = (uint32_t)(app->draft_threads + 0.5f);
                app->pin_pcores = app->draft_pin_pcores;
                scan_models(app);
                reload_engine(app, ui, true);
                save_user_settings(app);
                sync_settings_draft(app);
            }
        }

        /* 4. Data & Live Stats */
        cui_card(ui, .width = CUI_FILL, .pad = UI_CARD_PAD, .gap = UI_CARD_GAP) {
            double now = tirava_sys_monotonic_sec();
            if (now - app->last_ram_tick >= 1.0 || app->cached_ram_mib <= 0.0) {
                app->last_ram_tick = now;
                app->cached_ram_mib = tirava_get_process_ram_mib();
            }

            cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER) {
                cui_icon(ui, CUI_ICON_ACTIVITY, 15, CUI_COLOR_ACCENT);
                cui_text(ui, "Data & Stats", .font = CUI_FONT_MEDIUM, .size = 13);
            }

            cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
                char ram_buf[48], words_buf[48], cpu_buf[32];
                snprintf(ram_buf, sizeof ram_buf, "RAM %.1f MiB", app->cached_ram_mib);
                snprintf(words_buf, sizeof words_buf, "%llu words", (unsigned long long)app->total_words_all_time);
                snprintf(cpu_buf, sizeof cpu_buf, "%uP/%uL", app->cpu.physical_pcores, app->cpu.logical_cpus);
                cui_badge(ui, ram_buf, .tone = CUI_TONE_NEUTRAL, .size = CUI_SIZE_SM);
                cui_badge(ui, words_buf, .tone = CUI_TONE_NEUTRAL, .size = CUI_SIZE_SM);
                cui_badge(ui, cpu_buf, .tone = CUI_TONE_NEUTRAL, .size = CUI_SIZE_SM);
            }

            cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
                if (cui_button(ui, "Models", .icon = CUI_ICON_FOLDER_OPEN, .size = CUI_SIZE_SM,
                               .variant = CUI_BUTTON_OUTLINE, .width = CUI_FILL)) {
                    tirava_open_folder(app->models_dir);
                }
                if (cui_button(ui, "Data", .icon = CUI_ICON_FOLDER, .size = CUI_SIZE_SM,
                               .variant = CUI_BUTTON_OUTLINE, .width = CUI_FILL)) {
                    char dir[1024];
                    if (tirava_get_appdata_dir(dir, sizeof dir)) {
                        tirava_open_folder(dir);
                    }
                }
                if (cui_button(ui, "Reset", .icon = CUI_ICON_ROTATE_CCW, .size = CUI_SIZE_SM,
                               .variant = CUI_BUTTON_OUTLINE, .width = CUI_FILL,
                               .tooltip = "Reset all settings to defaults")) {
                    uint64_t keep_words = app->total_words_all_time;
                    tirava_delete_settings_ini();
                    load_user_settings(app);
                    tirava_voice_cmds_reset(&app->voice_cmds);
                    app->vc_edit_index = -1;
                    app->vc_new_phrase[0] = '\0';
                    app->vc_new_replace[0] = '\0';
                    app->vc_new_kind = 0;
                    app->total_words_all_time = keep_words;
                    cui_set_theme(ui, app->dark_theme ? CUI_THEME_DARK : CUI_THEME_LIGHT);
                    cui_set_accent(ui, (cui_accent)app->accent_color);
                    reset_cui_standard_surface(ui, app->accent_color);
                    apply_dwm_popover_chrome(app_get_hwnd(app), app->dark_theme);
                    apply_dictation_slot(app, 0, ui, false);
                    apply_dictation_slot(app, 1, ui, false);
                    if (app->dictation) {
                        tirava_dictation_set_pill_position(app->dictation, app->pill_pos);
                    }
                    save_user_settings(app);
                    sync_settings_draft(app);
                    cui_toast(ui, "Settings reset to defaults", .tone = CUI_TONE_INFO);
                }
            }
        }
    }
}

/* ------------------------------------------------------------------------ */
/* Popover window management & tray sync                                    */
/* ------------------------------------------------------------------------ */

static tirava_app_t *g_popover_app = NULL;

typedef struct dwm_margins {
    int cxLeftWidth;
    int cxRightWidth;
    int cyTopHeight;
    int cyBottomHeight;
} dwm_margins_t;

typedef HRESULT (WINAPI *pfn_DwmSetWindowAttribute)(HWND, DWORD, LPCVOID, DWORD);
typedef HRESULT (WINAPI *pfn_DwmExtendFrameIntoClientArea)(HWND, const dwm_margins_t *);

static void apply_dwm_popover_chrome(HWND hwnd, bool dark_theme) {
    if (!hwnd) return;
    HMODULE dwm = GetModuleHandleW(L"dwmapi.dll");
    bool loaded_here = false;
    if (!dwm) {
        dwm = LoadLibraryW(L"dwmapi.dll");
        loaded_here = (dwm != NULL);
    }
    if (!dwm) return;

    pfn_DwmSetWindowAttribute fn_attr = (pfn_DwmSetWindowAttribute)GetProcAddress(dwm, "DwmSetWindowAttribute");
    if (fn_attr) {
        DWORD ncrp = 2u; /* DWMNCRP_ENABLED */
        fn_attr(hwnd, 2u /* DWMWA_NCRENDERING_POLICY */, &ncrp, sizeof ncrp);

        BOOL dark = dark_theme ? TRUE : FALSE;
        if (FAILED(fn_attr(hwnd, 20u /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark))) {
            fn_attr(hwnd, 19u, &dark, sizeof dark);
        }

        DWORD pref = 2u; /* DWMWCP_ROUND */
        fn_attr(hwnd, 33u /* DWMWA_WINDOW_CORNER_PREFERENCE */, &pref, sizeof pref);

        COLORREF border_col = 0xFFFFFFFFu; /* DWMWA_COLOR_DEFAULT */
        fn_attr(hwnd, 34u /* DWMWA_BORDER_COLOR */, &border_col, sizeof border_col);
    }

    /* Always extend frame by 1px so DWM renders its native 4-sided drop shadow on WS_POPUP (Win10 & Win11). */
    pfn_DwmExtendFrameIntoClientArea fn_ext =
        (pfn_DwmExtendFrameIntoClientArea)GetProcAddress(dwm, "DwmExtendFrameIntoClientArea");
    if (fn_ext) {
        dwm_margins_t m = { 0, 0, 0, 1 };
        fn_ext(hwnd, &m);
    }

    if (loaded_here) {
        FreeLibrary(dwm);
    }

    SetWindowPos(hwnd, NULL, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

static LRESULT CALLBACK popover_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    tirava_app_t *app = g_popover_app;
    WNDPROC orig = app ? app->orig_wndproc : NULL;

    if (msg == WM_NCDESTROY) {
        if (app) {
            if (orig) {
                SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)orig);
            }
            app_set_hwnd(app, NULL);
            app->orig_wndproc = NULL;
        }
        g_popover_app = NULL;
        if (orig) {
            return CallWindowProcW(orig, hwnd, msg, wp, lp);
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    /* Standard borderless WS_POPUP flyout: suppress legacy non-client chrome & GDI erase flash. */
    switch (msg) {
        case WM_NCCALCSIZE:
            return 0;
        case WM_NCPAINT:
            return 0;
        case WM_NCACTIVATE:
            return TRUE;
        case WM_NCHITTEST:
            return HTCLIENT;
        case WM_ERASEBKGND:
            return 1;
        default:
            break;
    }

    if (msg == WM_CLOSE) {
        if (app && app->tray && !app->quitting && !app->screenshot_mode) {
            if (app->capturing_hotkey) end_hotkey_capture(app, true);
            app->window_visible = false;
            ShowWindow(hwnd, SW_HIDE);
            app->tray_dirty = true;
            PostMessageW(hwnd, WM_TIRAVA_WAKE, 0, 0);
            return 0;
        }
    }

    if (msg == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE) {
        if (app && app->tray && app->window_visible && !app->pinned && !app->screenshot_mode &&
            !app->in_file_dialog && !app->capturing_hotkey && !app->quitting) {
            app->last_deactivated_ms = GetTickCount64();
            app->window_visible = false;
            ShowWindow(hwnd, SW_HIDE);
            app->tray_dirty = true;
            PostMessageW(hwnd, WM_TIRAVA_WAKE, 0, 0);
        }
    }

    if (orig) {
        return CallWindowProcW(orig, hwnd, msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void apply_popover_window_style(tirava_app_t *app) {
    HWND hwnd = app_get_hwnd(app);
    if (!hwnd) return;

    RECT cr;
    int cw = 0, ch = 0;
    if (GetClientRect(hwnd, &cr)) {
        cw = (int)(cr.right - cr.left);
        ch = (int)(cr.bottom - cr.top);
    }

    /* Install subclass before SWP_FRAMECHANGED so WM_NCCALCSIZE returns 0 immediately. */
    g_popover_app = app;
    app->orig_wndproc = (WNDPROC)SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)popover_wnd_proc);

    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    style &= ~((LONG_PTR)(WS_CAPTION | WS_MINIMIZEBOX | WS_MAXIMIZEBOX |
                          WS_SYSMENU | WS_BORDER | WS_DLGFRAME));
    style |= ((LONG_PTR)(WS_POPUP | WS_THICKFRAME | WS_CLIPCHILDREN | WS_CLIPSIBLINGS));
    SetWindowLongPtrW(hwnd, GWL_STYLE, style);

    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    ex &= ~((LONG_PTR)(WS_EX_APPWINDOW | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_DLGMODALFRAME));
    ex |= ((LONG_PTR)(WS_EX_TOOLWINDOW | WS_EX_TOPMOST));
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex);

    apply_dwm_popover_chrome(hwnd, app->dark_theme);

    UINT swp_flags = SWP_NOMOVE | SWP_NOACTIVATE | SWP_FRAMECHANGED;
    if (cw <= 0 || ch <= 0) {
        swp_flags |= SWP_NOSIZE;
    }
    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, cw, ch, swp_flags);
}

static void position_and_show_popover(tirava_app_t *app) {
    HWND hwnd = app_get_hwnd(app);
    if (!hwnd) return;

    int il = 0, it = 0, ir = 0, ib = 0;
    if (!app->tray || !tirava_tray_get_icon_rect(app->tray, &il, &it, &ir, &ib)) {
        POINT pt = { 0, 0 };
        GetCursorPos(&pt);
        il = ir = (int)pt.x;
        it = ib = (int)pt.y;
    }

    POINT anchor;
    anchor.x = (LONG)((il + ir) / 2);
    anchor.y = (LONG)((it + ib) / 2);

    HMONITOR mon = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi;
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    if (!GetMonitorInfoW(mon, &mi)) {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &mi.rcWork, 0);
    }

    RECT wr;
    GetWindowRect(app->hwnd, &wr);
    int pw = (int)(wr.right - wr.left);
    int ph = (int)(wr.bottom - wr.top);
    const int margin = 12;

    int x = (int)anchor.x - pw / 2;
    if (x < (int)mi.rcWork.left + margin) x = (int)mi.rcWork.left + margin;
    if (x + pw > (int)mi.rcWork.right - margin) x = (int)mi.rcWork.right - pw - margin;

    int mid_y = (int)((mi.rcWork.top + mi.rcWork.bottom) / 2);
    int y;
    if ((int)anchor.y < mid_y) {
        y = (int)mi.rcWork.top + margin;
    } else {
        y = (int)mi.rcWork.bottom - ph - margin;
    }
    if (y < (int)mi.rcWork.top + 8) y = (int)mi.rcWork.top + 8;
    if (y + ph > (int)mi.rcWork.bottom - 8) y = (int)mi.rcWork.bottom - ph - 8;

    HWND cur_fg = GetForegroundWindow();
    if (cur_fg && cur_fg != app->hwnd) {
        app->prev_fg_hwnd = cur_fg;
    }

    apply_dwm_popover_chrome(hwnd, app->dark_theme);
    SetWindowPos(app->hwnd, HWND_TOPMOST, x, y, 0, 0, SWP_NOSIZE | SWP_SHOWWINDOW);
    SetForegroundWindow(app->hwnd);
    app->window_visible = true;
    app->tray_dirty = true;
}

static void set_popover_visible(tirava_app_t *app, bool visible) {
    HWND hwnd = app_get_hwnd(app);
    if (!hwnd) return;
    if (visible) {
        position_and_show_popover(app);
    } else if (app->tray) {
        if (app->capturing_hotkey) end_hotkey_capture(app, true);
        app->window_visible = false;
        ShowWindow(hwnd, SW_HIDE);
        app->tray_dirty = true;
    }
}

static void sync_tray_state(tirava_app_t *app) {
    if (!app->tray) return;
    app->tray_dirty = false;

    tirava_tray_state_t st;
    memset(&st, 0, sizeof st);

    char status_line[96];
    bool rec_active = (app->live_active && !app->wake_standby);
    if (rec_active) {
        const char *ll = app->active_live_lang[0] ? app->active_live_lang : current_lang(app);
        st.visual = TIRAVA_TRAY_VIS_RECORDING;
        snprintf(status_line, sizeof status_line,
                 app->live_stopping ? "Finalizing (%s)..." : "Recording (%s)...",
                 ll);
    } else if (app->wake_standby) {
        const char *ll = app->active_live_lang[0] ? app->active_live_lang : current_lang(app);
        st.visual = TIRAVA_TRAY_VIS_WAKE;
        snprintf(status_line, sizeof status_line, "Wake listening (%s)...", ll);
    } else if (app->file_active) {
        st.visual = TIRAVA_TRAY_VIS_BUSY;
        snprintf(status_line, sizeof status_line, "Transcribing...");
    } else if (app->dl_busy_prev) {
        st.visual = TIRAVA_TRAY_VIS_BUSY;
        snprintf(status_line, sizeof status_line, "Downloading model...");
    } else if (app->engine) {
        st.visual = TIRAVA_TRAY_VIS_IDLE;
        snprintf(status_line, sizeof status_line, "Ready (%s)", current_lang(app));
    } else {
        st.visual = TIRAVA_TRAY_VIS_ERROR;
        snprintf(status_line, sizeof status_line, "No model");
    }

    tirava_dictation_format_hotkey(&app->hotkey, st.hotkey_label, sizeof st.hotkey_label);
    if (app->hotkey.enabled && st.hotkey_label[0]) {
        snprintf(st.tooltip, sizeof st.tooltip, "Tirava — %s · %s", status_line, st.hotkey_label);
    } else {
        snprintf(st.tooltip, sizeof st.tooltip, "Tirava — %s", status_line);
    }

    st.has_engine = (app->engine != NULL);
    st.live_active = rec_active;
    st.live_stopping = app->live_stopping;
    st.file_active = app->file_active;
    st.popover_visible = app->window_visible;
    st.hotkey_enabled = app->hotkey.enabled;
    st.wake_enabled = app->wake_enabled;
    st.wake_standby = app->wake_standby;

    tirava_tray_update(app->tray, &st);
}

static void pump_tray_actions(tirava_app_t *app, cui_ctx *ui) {
    if (!app->tray) return;

    tirava_tray_action_t action = TIRAVA_TRAY_ACT_NONE;
    while (tirava_tray_poll_action(app->tray, &action)) {
        switch (action) {
            case TIRAVA_TRAY_ACT_TOGGLE_POPOVER:
                if (app->window_visible) {
                    set_popover_visible(app, false);
                } else {
                    ULONGLONG elapsed = GetTickCount64() - app->last_deactivated_ms;
                    if (elapsed >= 280u) {
                        set_popover_visible(app, true);
                    }
                }
                break;
            case TIRAVA_TRAY_ACT_SHOW_POPOVER:
                set_popover_visible(app, true);
                break;
            case TIRAVA_TRAY_ACT_TOGGLE_LIVE:
                if (!app->capturing_hotkey && !app->file_active) {
                    if (!app->live_active || app->wake_standby) app->active_mode = 0;
                    toggle_live(app, ui, true);
                }
                break;
            case TIRAVA_TRAY_ACT_TOGGLE_WAKE:
                app->wake_enabled = !app->wake_enabled;
                if (app->wake_enabled) {
                    if (app->engine) {
                        app->wake_rearm_pending = true;
                    } else if (app->tray) {
                        tirava_tray_notify(app->tray, "Tirava", "Load a model first to enable Wake Phrase.");
                    }
                } else {
                    app->wake_rearm_pending = false;
                    cancel_wake_standby(app);
                }
                save_user_settings(app);
                break;
            case TIRAVA_TRAY_ACT_QUIT:
                app->quitting = true;
                cui_app_set_intercept_close(NULL, false);
                cui_app_quit(NULL);
                break;
            default:
                break;
        }
        app->tray_dirty = true;
    }
}

static void init_app_once(cui_ctx *ui, tirava_app_t *app) {
    if (app->initialized) return;
    app->initialized = true;
    app_set_hwnd(app, (HWND)cui_app_native_window(NULL));
    app->quality_idx = 1; /* Accurate (beam=4) by default */
    app->show_timestamps = true;
    app->auto_scroll = true;
    app->pin_pcores = true;
    app->dark_theme = true;

    load_user_settings(app);
    tirava_sys_detect_cpu(&app->cpu);
    load_persian_fallback_font(ui, app);

    resolve_models_dir(app->models_dir, sizeof app->models_dir);
    if (!app->model_path[0]) {
        resolve_asset_path("fa.tzf", app->model_path, sizeof app->model_path);
    }
    if (!app->vad_path[0]) {
        resolve_asset_path("silero_vad.onnx", app->vad_path, sizeof app->vad_path);
    }

    scan_models(app);
    if (!file_exists_utf8(app->model_path) && app->discovered_count > 0) {
        snprintf(app->model_path, sizeof app->model_path, "%s", app->discovered_models[0]);
    }
    refresh_devices(app);
    reload_engine(app, ui, false);
    sync_settings_draft(app);
    tirava_history_load(&app->history);
    app->vc_edit_index = -1;
    tirava_voice_cmds_load(&app->voice_cmds);
    app->run_at_startup = tirava_startup_is_enabled();

    app->dictation = tirava_dictation_create(on_global_hotkey, app);
    if (app->dictation) {
        tirava_dictation_set_pill_position(app->dictation, app->pill_pos);
    }
    apply_dictation_slot(app, 0, ui, false);
    apply_dictation_slot(app, 1, ui, false);

    app->downloader = tirava_downloader_create(wake_ui_cb, app);

    if (!app->screenshot_mode) {
        cui_app_set_intercept_close(NULL, true);
        apply_popover_window_style(app);
    }
    app->tray = tirava_tray_create(wake_ui_cb, app);
    if (app->tray) {
        tirava_tray_apply_window_icon(app->tray, app->hwnd);
        sync_tray_state(app);
        if (app->started_hidden && !app->screenshot_mode) {
            tirava_tray_notify(app->tray, "Tirava",
                            "Ready in System Tray. Click the icon to open, or press your shortcut to dictate.");
        }
    }
}

static void on_frame(cui_ctx *ui, void *user) {
    tirava_app_t *app = (tirava_app_t *)user;
    init_app_once(ui, app);
    apply_surface_style_override(ui, app);

    pump_tray_actions(app, ui);

    if (app->pending_paste_text) {
        double now_p = tirava_sys_monotonic_sec();
        if (now_p >= app->pending_paste_at) {
            HWND fg = GetForegroundWindow();
            HWND my_hwnd = app_get_hwnd(app);
            if ((now_p - app->pending_paste_at) < 2.0 && fg && fg != my_hwnd) {
                tirava_dictation_type_text(app->pending_paste_text, app->type_mode);
            }
            free(app->pending_paste_text);
            app->pending_paste_text = NULL;
        } else {
            cui_request_wakeup(ui, 0.016f);
        }
    }

    if (cui_app_close_requested(NULL)) {
        if (!app->quitting && !app->screenshot_mode && app->tray) {
            set_popover_visible(app, false);
        } else {
            app->quitting = true;
            cui_app_quit(NULL);
        }
    }

    pump_engine_events(app, ui);
    if (app->pending_engine_reload && !(app->live_active && !app->wake_standby) && !app->file_active) {
        app->pending_engine_reload = false;
        reload_engine(app, ui, false);
        save_user_settings(app);
    }
    if (!app->live_active && !app->file_active && app->engine && !tirava_engine_is_busy(app->engine)) {
        if (app->pending_live_start) {
            app->pending_live_start = false;
            start_live_with_lang_ex(app, ui, app->pending_live_via_hotkey,
                                    app->pending_live_lang[0] ? app->pending_live_lang : NULL,
                                    app->pending_live_ptt, app->pending_live_slot,
                                    app->pending_live_loopback);
        } else if (app->pending_file_start) {
            app->pending_file_start = false;
            if (app->batch_active && app->batch_count >= 2) {
                clear_transcript(app);
                if (!start_batch_job(app, ui)) {
                    app->batch_active = false;
                    app->batch_count = 0;
                    app->batch_idx = 0;
                    app->batch_done_count = 0;
                }
            } else if (app->file_path[0]) {
                clear_transcript(app);
                if (!start_file_job(app, ui)) {
                    app->batch_active = false;
                    app->batch_count = 0;
                    app->batch_idx = 0;
                }
            }
        } else if (app->wake_rearm_pending) {
            app->wake_rearm_pending = false;
            start_wake_standby(app, ui);
        }
    } else if (app->pending_live_start || app->pending_file_start || app->wake_rearm_pending) {
        cui_request_wakeup(ui, 0.02f);
    }
    if (app->live_active && !app->wake_standby && !app->live_stopping && app->wake_triggered) {
        double timeout = wake_silence_timeout_sec(app->wake_silence_mode);
        if (timeout > 0.0) {
            double now_w = tirava_sys_monotonic_sec();
            double limit = app->wake_heard_speech ? timeout : (timeout < 5.0 ? 5.0 : timeout);
            if (now_w - app->wake_last_activity_sec >= limit) {
                stop_live(app, true);
            } else {
                cui_request_wakeup(ui, 0.1f);
            }
        }
    }
    handle_global_file_drop(app, ui);

    if (app->downloader) {
        tirava_dl_status_t dl;
        tirava_downloader_status(app->downloader, &dl);
        bool dl_busy = (dl.stage == TIRAVA_DL_DOWNLOADING || dl.stage == TIRAVA_DL_EXTRACTING);
        if (dl_busy != app->dl_busy_prev) {
            app->dl_busy_prev = dl_busy;
            app->tray_dirty = true;
        }
        if (dl_busy) {
            cui_request_wakeup(ui, 0.05f);
        }
        if (dl.seq != app->last_dl_seq) {
            app->last_dl_seq = dl.seq;
            if (dl.stage == TIRAVA_DL_DONE) {
                scan_models(app);
                const tirava_model_entry_t *e = tirava_model_catalog_find(dl.id);
                if (e && e->is_extra) {
                    snprintf(app->para_path, sizeof app->para_path, "%s", dl.dest_path);
                    if ((app->live_active && !app->wake_standby) || app->file_active) {
                        app->pending_engine_reload = true;
                        cui_toast(ui, "Paragraph model ready",
                                  .description = "Will apply when current recording finishes.",
                                  .tone = CUI_TONE_SUCCESS);
                    } else {
                        reload_engine(app, ui, false);
                        save_user_settings(app);
                        cui_toast(ui, "Paragraph model enabled", .description = dl.filename, .tone = CUI_TONE_SUCCESS);
                    }
                } else if (!app->engine) {
                    snprintf(app->model_path, sizeof app->model_path, "%s", dl.dest_path);
                    if (!file_exists_utf8(app->vad_path)) {
                        snprintf(app->vad_path, sizeof app->vad_path, "%s\\silero_vad.onnx", app->models_dir);
                    }
                    reload_engine(app, ui, true);
                    save_user_settings(app);
                } else {
                    cui_toast(ui, "Model downloaded", .description = dl.filename, .tone = CUI_TONE_SUCCESS);
                }
            } else if (dl.stage == TIRAVA_DL_ERROR) {
                cui_toast(ui, "Download failed",
                          .description = dl.error[0] ? dl.error : "Unknown error",
                          .tone = CUI_TONE_DANGER);
            } else if (dl.stage == TIRAVA_DL_CANCELED) {
                cui_toast(ui, "Download canceled", .tone = CUI_TONE_INFO);
            }
        }
    }

    if (app->capture_cooldown_frames > 0) {
        app->capture_cooldown_frames--;
    }

    if (app->capturing_hotkey) {
        tirava_hotkey_t captured;
        bool canceled = false;
        uint32_t held_mods = 0;
        bool need_mod = false;
        if (tirava_dictation_capture_poll(app->capture_prev_keys, &captured, &canceled, &held_mods, &need_mod)) {
            if (!canceled) {
                int slot = app->capturing_slot;
                if (slot == 1) {
                    app->hotkey2 = captured;
                } else {
                    app->hotkey = captured;
                }
                end_hotkey_capture(app, false);
                apply_dictation_slot(app, slot, ui, true);
                if (app->dictation) {
                    app->hotkey_registered = tirava_dictation_is_slot_registered(app->dictation, 0);
                    app->hotkey2_registered = tirava_dictation_is_slot_registered(app->dictation, 1);
                }
                save_user_settings(app);
            } else {
                end_hotkey_capture(app, true);
            }
        } else {
            app->capture_held_mods = held_mods;
            if (need_mod) app->capture_need_modifier = true;
            cui_request_wakeup(ui, 0.016f);
        }
    }

    LONG hk_ev = InterlockedExchange(&app->hk_events, 0);
    if (hk_ev != 0 && !app->capturing_hotkey && !app->file_active) {
        for (int slot = 0; slot < TIRAVA_HOTKEY_SLOTS; slot++) {
            bool pressed = (hk_ev & (1L << (slot * 2))) != 0;
            bool released = (hk_ev & (1L << (slot * 2 + 1))) != 0;
            const char *slot_lang = (slot == 1) ? app->hotkey2_lang : NULL;

            if (app->trigger_mode == 1) {
                /* Push-to-Talk: press starts, release stops */
                if (pressed && (!app->live_active || app->wake_standby)) {
                    app->active_mode = 0;
                    start_live_with_lang(app, ui, true, slot_lang, true, slot);
                }
                if (released && app->ptt_active && app->ptt_slot == slot && app->live_active && !app->wake_standby) {
                    stop_live(app, true);
                }
            } else if (app->trigger_mode == 2) {
                /* Smart hybrid: tap = toggle, hold >= 320ms = Push-to-Talk */
                if (pressed) {
                    if (!app->live_active || app->wake_standby) {
                        app->active_mode = 0;
                        start_live_with_lang(app, ui, true, slot_lang, false, slot);
                        app->smart_hk_holding = true;
                        app->smart_hk_slot = slot;
                        app->smart_hk_vk = (slot == 1) ? app->hotkey2.vk : app->hotkey.vk;
                        app->smart_hk_press_sec = tirava_sys_monotonic_sec();
                    } else if (!app->smart_hk_holding) {
                        stop_live(app, true);
                    }
                }
                if (released && app->smart_hk_holding && app->smart_hk_slot == slot) {
                    double held = tirava_sys_monotonic_sec() - app->smart_hk_press_sec;
                    app->smart_hk_holding = false;
                    if (held >= 0.32 && app->live_active && !app->wake_standby) {
                        stop_live(app, true);
                    }
                }
            } else if (pressed) {
                /* Toggle mode */
                if (app->live_active && !app->wake_standby) {
                    stop_live(app, true);
                } else {
                    app->active_mode = 0;
                    start_live_with_lang(app, ui, true, slot_lang, false, slot);
                }
            }
        }
    }

    /* Keyboard release polling for Push-to-Talk and Smart (Tap/Hold). */
    if (app->ptt_active && app->live_active && !app->wake_standby && !app->live_stopping && app->ptt_vk != 0) {
        bool is_mouse = (app->ptt_vk == VK_MBUTTON || app->ptt_vk == VK_XBUTTON1 || app->ptt_vk == VK_XBUTTON2);
        if (!is_mouse) {
            if ((GetAsyncKeyState((int)app->ptt_vk) & 0x8000) == 0) {
                stop_live(app, true);
            } else {
                cui_request_wakeup(ui, 0.02f);
            }
        }
    }
    if (app->smart_hk_holding && app->live_active && !app->wake_standby && !app->live_stopping && app->smart_hk_vk != 0) {
        bool is_mouse = (app->smart_hk_vk == VK_MBUTTON || app->smart_hk_vk == VK_XBUTTON1 || app->smart_hk_vk == VK_XBUTTON2);
        if (!is_mouse) {
            if ((GetAsyncKeyState((int)app->smart_hk_vk) & 0x8000) == 0) {
                double held = tirava_sys_monotonic_sec() - app->smart_hk_press_sec;
                app->smart_hk_holding = false;
                if (held >= 0.32) {
                    stop_live(app, true);
                }
            } else {
                cui_request_wakeup(ui, 0.02f);
            }
        }
    }

    /* Global Esc cancels active live recording cleanly without typing/copying. */
    bool esc_canceled_this_frame = false;
    if (app->live_active && !app->wake_standby && !app->live_stopping && !app->capturing_hotkey) {
        bool esc_down = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
        if (esc_down && !app->esc_was_down) {
            cancel_live_recording(app, ui);
            esc_canceled_this_frame = true;
        }
        app->esc_was_down = esc_down;
        cui_request_wakeup(ui, 0.025f);
    } else {
        app->esc_was_down = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
    }

    if (!app->capturing_hotkey && !cui_wants_keyboard(ui) && cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_R)) {
        if (app->active_mode == 0) toggle_live(app, ui, false);
    }
    if (!esc_canceled_this_frame && !app->screenshot_mode && app->tray && !app->capturing_hotkey &&
        !cui_wants_keyboard(ui) && cui_key_pressed(ui, CUI_KEY_ESCAPE)) {
        set_popover_visible(app, false);
    }

    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .bg = CUI_COLOR_BACKGROUND, .clip = true) {
        /* Compact popover header */
        cui_box(ui, .width = CUI_FILL, .pad_x = UI_PAGE_PAD, .pad_y = 8, .bg = CUI_COLOR_SURFACE_MUTED) {
            cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
                cui_icon(ui, CUI_ICON_AUDIO_LINES, 17, CUI_COLOR_ACCENT);
                cui_text(ui, "Tirava", .font = CUI_FONT_MEDIUM, .size = 14);
                if (app->live_active && !app->wake_standby) {
                    cui_badge(ui, "Live", .tone = CUI_TONE_DANGER, .dot = true, .size = CUI_SIZE_SM);
                } else if (app->wake_standby) {
                    cui_badge(ui, "Wake", .tone = CUI_TONE_INFO, .dot = true, .size = CUI_SIZE_SM);
                } else if (app->file_active) {
                    cui_badge(ui, "Busy", .tone = CUI_TONE_INFO, .dot = true, .size = CUI_SIZE_SM);
                } else if (app->engine) {
                    cui_badge(ui, "Ready", .tone = CUI_TONE_SUCCESS, .dot = true, .size = CUI_SIZE_SM);
                } else {
                    cui_badge(ui, "No Model", .tone = CUI_TONE_WARNING, .dot = true, .size = CUI_SIZE_SM);
                }

                cui_spacer(ui);

                if (cui_icon_button(ui, app->pinned ? CUI_ICON_LOCK : CUI_ICON_UNLOCK,
                                    .size = CUI_SIZE_SM,
                                    .variant = app->pinned ? CUI_BUTTON_PRIMARY : CUI_BUTTON_GHOST,
                                    .tooltip = app->pinned ? "Unpin popover" : "Pin popover open")) {
                    app->pinned = !app->pinned;
                }
                if (cui_theme_toggle(ui)) {
                    app->dark_theme = (cui_get_theme_mode(ui) == CUI_THEME_DARK);
                    apply_dwm_popover_chrome(app_get_hwnd(app), app->dark_theme);
                    save_user_settings(app);
                }
                if (cui_icon_button(ui, CUI_ICON_LOG_OUT, .size = CUI_SIZE_SM,
                                    .variant = CUI_BUTTON_GHOST, .tooltip = "Quit Tirava")) {
                    app->quitting = true;
                    cui_app_set_intercept_close(NULL, false);
                    cui_app_quit(NULL);
                }
            }
        }
        cui_separator(ui);

        /* Top 4-tab pill navigation */
        cui_box(ui, .width = CUI_FILL, .pad_x = UI_PAGE_PAD, .pad_top = 10, .pad_bottom = 0) {
            static const char *tabs[] = { "Live", "File", "Models", "Settings" };
            static const char *tab_icons[] = { CUI_ICON_MIC, CUI_ICON_FILE_TEXT, CUI_ICON_GLOBE, CUI_ICON_SETTINGS };
            cui_tabs(ui, "popover_tabs", tabs, 4, &app->active_mode,
                     .variant = CUI_TABS_PILL, .icons = tab_icons, .full_width = true);
            if (app->active_mode != app->prev_active_mode) {
                app->prev_active_mode = app->active_mode;
                if (app->active_mode == 3) {
                    sync_settings_draft(app);
                }
            }
        }

        /* Active tab content */
        if (app->active_mode == 3) {
            cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .pad = 0, .gap = 0, .clip = true) {
                draw_settings_view(ui, app);
            }
        } else {
            cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .pad = UI_PAGE_PAD, .gap = UI_SECTION_GAP, .clip = true) {
                if (app->active_mode == 0) {
                    draw_live_control_card(ui, app);
                    draw_transcript_area(ui, app);
                } else if (app->active_mode == 1) {
                    draw_file_control_card(ui, app);
                    draw_transcript_area(ui, app);
                } else {
                    draw_models_view(ui, app);
                }
            }
        }

        /* Compact bottom footer */
        cui_separator(ui);
        cui_box(ui, .width = CUI_FILL, .pad_x = UI_PAGE_PAD, .pad_y = 6, .bg = CUI_COLOR_SURFACE_MUTED) {
            cui_row(ui, .gap = 8, .align = CUI_ALIGN_CENTER, .width = CUI_FILL) {
                uint32_t eff_t = app->threads ? app->threads : app->cpu.recommended_threads;
                char left_buf[96];
                if (app->engine) {
                    snprintf(left_buf, sizeof left_buf, "%s · %uT", path_basename(app->model_path), eff_t);
                } else {
                    snprintf(left_buf, sizeof left_buf, "No model · %uT", eff_t);
                }
                cui_icon(ui, app->engine ? CUI_ICON_CIRCLE_CHECK : CUI_ICON_CIRCLE_ALERT, 13,
                         app->engine ? CUI_COLOR_SUCCESS : CUI_COLOR_WARNING);
                cui_text(ui, left_buf, .size = 11, .color = CUI_COLOR_TEXT_SECONDARY, .width = CUI_FILL, .nowrap = true);

                char right_buf[96];
                char hk_buf[64];
                if (app->hotkey.enabled) {
                    tirava_dictation_format_hotkey(&app->hotkey, hk_buf, sizeof hk_buf);
                    snprintf(right_buf, sizeof right_buf, "%s · v%u · SW", hk_buf, tirava_engine_backend_version());
                } else {
                    snprintf(right_buf, sizeof right_buf, "v%u · SW", tirava_engine_backend_version());
                }
                cui_text(ui, right_buf, .size = 11, .color = CUI_COLOR_TEXT_MUTED, .nowrap = true);
            }
        }
    }

    if (app->tray && app->tray_dirty) {
        sync_tray_state(app);
    }
}

int main(int argc, char **argv) {
    tirava_app_t *app = (tirava_app_t *)calloc(1, sizeof(tirava_app_t));
    if (!app) return 1;

    bool force_show = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--show") == 0) {
            force_show = true;
        }
    }

    app->screenshot_mode = (getenv("CUI_SCREENSHOT") != NULL);
    if (!app->screenshot_mode) {
        if (!tirava_single_instance_acquire(&app->single_inst_mutex)) {
            free(app);
            return 0;
        }
    }

    bool start_hidden = (!app->screenshot_mode && !force_show);
    app->started_hidden = start_hidden;
    app->window_visible = !start_hidden;

    cui_app_desc desc;
    memset(&desc, 0, sizeof desc);
    desc.title = "Tirava";
    desc.width = 440;
    desc.height = 640;
    desc.min_width = 440;
    desc.min_height = 640;
    desc.fixed_size = true;
    desc.hidden = start_hidden;
    desc.theme = load_dark_theme_setting() ? CUI_THEME_DARK : CUI_THEME_LIGHT;
    desc.accent = load_accent_setting();
    desc.renderer = CUI_RENDERER_SOFTWARE;
    desc.custom_title_bar = true;

    int rc = cui_app_run(&desc, on_frame, app);
    g_popover_app = NULL;
    tirava_audio_duck_end();

    if (app->tray) {
        tirava_tray_destroy(app->tray);
        app->tray = NULL;
    }
    if (app->downloader) {
        tirava_downloader_destroy(app->downloader);
        app->downloader = NULL;
    }
    if (app->dictation) {
        tirava_dictation_destroy(app->dictation);
        app->dictation = NULL;
    }
    if (app->engine) {
        tirava_engine_destroy(app->engine);
        app->engine = NULL;
    }
    tirava_history_free(&app->history);
    free(app->pending_paste_text);
    free(app->dict_typed_w);
    free_transcript_storage(app);
    tirava_single_instance_release(app->single_inst_mutex);
    free(app);
    return rc;
}
