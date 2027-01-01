#ifndef TIRAVA_DICTATION_H
#define TIRAVA_DICTATION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Hotkey modifier flags matching Win32 MOD_* constants. */
#define TIRAVA_MOD_ALT     0x0001u
#define TIRAVA_MOD_CONTROL 0x0002u
#define TIRAVA_MOD_SHIFT   0x0004u
#define TIRAVA_MOD_WIN     0x0008u

#define TIRAVA_HOTKEY_SLOTS 2

typedef struct tirava_hotkey {
    uint32_t mods;   /* bitmask of TIRAVA_MOD_* */
    uint32_t vk;     /* Win32 virtual key code (e.g. VK_SPACE, 'D', VK_F9, VK_XBUTTON1) */
    bool enabled;
} tirava_hotkey_t;

typedef enum tirava_type_mode {
    TIRAVA_TYPE_UNICODE = 0,         /* Direct SendInput KEYEVENTF_UNICODE (layout-independent, preserves clipboard) */
    TIRAVA_TYPE_CLIPBOARD_PASTE = 1  /* Temporary clipboard + Ctrl+V fallback with clipboard restore */
} tirava_type_mode_t;

typedef enum tirava_pill_pos {
    TIRAVA_PILL_BOTTOM_CENTER = 0,
    TIRAVA_PILL_TOP_CENTER = 1,
    TIRAVA_PILL_BOTTOM_RIGHT = 2
} tirava_pill_pos_t;

typedef struct tirava_dictation tirava_dictation_t;

/* Create background hotkey listener and anti-aliased floating pill overlay.
 * Callback receives slot (0 or 1) and is_release (mouse button release events for Push-to-Talk). */
tirava_dictation_t *tirava_dictation_create(void (*on_hotkey)(int slot, bool is_release, void *user), void *user);

/* Unregister hotkeys, destroy floating pill and listener thread, and free memory. */
void tirava_dictation_destroy(tirava_dictation_t *d);

/* Register, rebind, or disable a global hotkey slot (0 = primary, 1 = secondary). Thread-safe. */
bool tirava_dictation_set_hotkey_slot(tirava_dictation_t *d, int slot, const tirava_hotkey_t *hk, char *err, size_t err_len);

/* Convenience wrapper for slot 0. */
bool tirava_dictation_set_hotkey(tirava_dictation_t *d, const tirava_hotkey_t *hk, char *err, size_t err_len);

/* Temporarily suspend all registered hotkeys (e.g. during interactive capture) without losing config. */
void tirava_dictation_suspend_hotkey(tirava_dictation_t *d, bool suspend);

/* True when the given hotkey slot is currently registered with Windows. */
bool tirava_dictation_is_slot_registered(const tirava_dictation_t *d, int slot);

/* Convenience wrapper for slot 0. */
bool tirava_dictation_is_registered(const tirava_dictation_t *d);

/* Format a hotkey combination into human-readable text (e.g. "Ctrl + Shift + Space"). */
void tirava_dictation_format_hotkey(const tirava_hotkey_t *hk, char *out, size_t cap);

/* Show, update, or hide the click-through non-activating floating recording indicator.
 * audio_level is normalized [0..1] for the live equalizer bars when active_red is true. */
void tirava_dictation_set_overlay(tirava_dictation_t *d, bool visible, const char *utf8_label,
                               bool active_red, float audio_level);

/* Configure where the floating recording pill appears on the active monitor. */
void tirava_dictation_set_pill_position(tirava_dictation_t *d, tirava_pill_pos_t pos);

/* Show, update, or hide the floating translucent live subtitle bar (for System Audio captions). */
void tirava_dictation_set_caption_bar(tirava_dictation_t *d, bool visible, const char *utf8_text);

/* Play a short non-blocking start or stop audio cue. */
void tirava_dictation_play_cue(bool start);

/* Inject UTF-8 text into whichever Windows application currently has keyboard focus. */
bool tirava_dictation_type_text(const char *utf8_text, tirava_type_mode_t mode);

/* Delete `backspaces` code points via VK_BACK, then inject `utf8_suffix` (may be NULL/empty). */
bool tirava_dictation_apply_delta(size_t backspaces, const char *utf8_suffix, tirava_type_mode_t mode);

/* Snapshot current key states before beginning interactive hotkey capture. */
void tirava_dictation_capture_init(uint8_t prev_down[256]);

/* Poll for a newly pressed global hotkey combo. Returns true once captured or canceled (Esc). */
bool tirava_dictation_capture_poll(uint8_t prev_down[256], tirava_hotkey_t *out_hk,
                                bool *out_canceled, uint32_t *out_held_mods,
                                bool *out_need_modifier);

#ifdef __cplusplus
}
#endif

#endif /* TIRAVA_DICTATION_H */
