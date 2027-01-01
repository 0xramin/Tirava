#ifndef TIRAVA_WIN_EXTRAS_H
#define TIRAVA_WIN_EXTRAS_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Windows startup registration (HKCU\...\Run) */
bool tirava_startup_is_enabled(void);
bool tirava_startup_set_enabled(bool enable);

/* Single-instance lock: if another instance is already running, notifies it to open
 * its System Tray popover and returns false. */
bool tirava_single_instance_acquire(void **out_handle);
void tirava_single_instance_release(void *handle);

/* System audio ducking / mute during recording (WASAPI default render endpoint) */
typedef enum tirava_duck_mode {
    TIRAVA_DUCK_OFF = 0,
    TIRAVA_DUCK_LOWER = 1,
    TIRAVA_DUCK_MUTE = 2
} tirava_duck_mode_t;

void tirava_audio_duck_begin(tirava_duck_mode_t mode);
void tirava_audio_duck_end(void);

/* Persistent dictation history stored in %APPDATA%\Tirava\history.json */
#define TIRAVA_HISTORY_MAX 50

typedef struct tirava_history_item {
    char *text;
    char lang[16];
    char timestamp[24];
} tirava_history_item_t;

typedef struct tirava_history {
    tirava_history_item_t items[TIRAVA_HISTORY_MAX];
    int count;
} tirava_history_t;

void tirava_history_load(tirava_history_t *h);
void tirava_history_save(const tirava_history_t *h);
void tirava_history_push(tirava_history_t *h, const char *utf8_text, const char *lang);
void tirava_history_remove(tirava_history_t *h, int index);
void tirava_history_clear(tirava_history_t *h);
void tirava_history_free(tirava_history_t *h);

/* Utility helpers: open folders, reset settings, live RAM usage */
bool tirava_open_folder(const char *utf8_path);
bool tirava_get_appdata_dir(char *out_utf8, size_t cap);
void tirava_delete_settings_ini(void);
double tirava_get_process_ram_mib(void);

/* Text-box focus detection before injecting dictation keystrokes */
typedef enum tirava_text_focus {
    TIRAVA_FOCUS_TEXT = 0,
    TIRAVA_FOCUS_NONE = 1,
    TIRAVA_FOCUS_UNSURE = 2
} tirava_text_focus_t;

tirava_text_focus_t tirava_check_text_focus(void *self_hwnd);
bool tirava_copy_text_to_clipboard(const char *utf8_text);

/* Persistent configurable voice commands (%APPDATA%\Tirava\voice_commands.json) */
#define TIRAVA_VOICE_CMD_MAX 128

typedef enum tirava_voice_cmd_kind {
    TIRAVA_VCMD_INSERT = 0,
    TIRAVA_VCMD_DEL_WORD = 1,
    TIRAVA_VCMD_DEL_SEG = 2
} tirava_voice_cmd_kind_t;

typedef struct tirava_voice_cmd {
    char phrase[96];
    char ins_other[96];
    char ins_fa[96];
    tirava_voice_cmd_kind_t kind;
    bool no_space_before;
    bool no_space_after;
    bool enabled;
} tirava_voice_cmd_t;

typedef struct tirava_voice_cmd_list {
    tirava_voice_cmd_t items[TIRAVA_VOICE_CMD_MAX];
    int count;
} tirava_voice_cmd_list_t;

void tirava_voice_cmds_load_defaults(tirava_voice_cmd_list_t *list);
void tirava_voice_cmds_load(tirava_voice_cmd_list_t *list);
bool tirava_voice_cmds_save(const tirava_voice_cmd_list_t *list);
bool tirava_voice_cmds_upsert(tirava_voice_cmd_list_t *list, int edit_index,
                           const char *phrase, const char *replacement,
                           tirava_voice_cmd_kind_t kind);
void tirava_voice_cmds_remove(tirava_voice_cmd_list_t *list, int index);
void tirava_voice_cmds_reset(tirava_voice_cmd_list_t *list);

#ifdef __cplusplus
}
#endif

#endif /* TIRAVA_WIN_EXTRAS_H */
