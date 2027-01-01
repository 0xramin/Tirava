#ifndef TIRAVA_TRAY_H
#define TIRAVA_TRAY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum tirava_tray_visual {
    TIRAVA_TRAY_VIS_IDLE = 0,       /* Ready / Accent Blue */
    TIRAVA_TRAY_VIS_RECORDING = 1,  /* Live / Crimson Red */
    TIRAVA_TRAY_VIS_BUSY = 2,       /* Transcribing / Downloading / Amber */
    TIRAVA_TRAY_VIS_ERROR = 3,      /* No model / Slate Gray */
    TIRAVA_TRAY_VIS_WAKE = 4        /* Wake Phrase Standby / Teal */
} tirava_tray_visual_t;

typedef enum tirava_tray_action {
    TIRAVA_TRAY_ACT_NONE = 0,
    TIRAVA_TRAY_ACT_TOGGLE_POPOVER, /* Left-click tray icon or Open/Hide menu item */
    TIRAVA_TRAY_ACT_SHOW_POPOVER,   /* Unconditionally show popover (single-instance wakeup) */
    TIRAVA_TRAY_ACT_TOGGLE_LIVE,    /* Right-click quick Start/Stop Recording */
    TIRAVA_TRAY_ACT_TOGGLE_WAKE,    /* Right-click toggle Wake Phrase standby */
    TIRAVA_TRAY_ACT_QUIT            /* Right-click Quit Tirava */
} tirava_tray_action_t;

typedef struct tirava_tray_state {
    tirava_tray_visual_t visual;
    char tooltip[128];
    char hotkey_label[96];
    bool has_engine;
    bool live_active;
    bool live_stopping;
    bool file_active;
    bool popover_visible;
    bool hotkey_enabled;
    bool wake_enabled;
    bool wake_standby;
} tirava_tray_state_t;

typedef struct tirava_tray tirava_tray_t;

/* Create the background System Tray window and register the notification icon. */
tirava_tray_t *tirava_tray_create(void (*on_wake)(void *user), void *user);

/* Remove the tray icon, stop the background thread, and free resources. */
void tirava_tray_destroy(tirava_tray_t *tray);

/* Update the cached icon state, tooltip, and minimal right-click menu state. Thread-safe. */
void tirava_tray_update(tirava_tray_t *tray, const tirava_tray_state_t *state);

/* Display a silent Windows notification balloon from the tray icon. Thread-safe. */
void tirava_tray_notify(tirava_tray_t *tray, const char *title_utf8, const char *body_utf8);

/* Pop the next queued tray action on the UI thread. Returns false if empty. */
bool tirava_tray_poll_action(tirava_tray_t *tray, tirava_tray_action_t *out_action);

/* Query the screen rectangle of the System Tray icon via Shell_NotifyIconGetRect. */
bool tirava_tray_get_icon_rect(const tirava_tray_t *tray, int *left, int *top, int *right, int *bottom);

/* Apply the generated app icon (ICON_BIG and ICON_SMALL) to a window HWND. */
void tirava_tray_apply_window_icon(const tirava_tray_t *tray, void *hwnd);

#ifdef __cplusplus
}
#endif

#endif /* TIRAVA_TRAY_H */
