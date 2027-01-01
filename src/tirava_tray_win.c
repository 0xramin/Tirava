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
#include <shellapi.h>

#include <math.h>
#include <process.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tirava_tray.h"

#define WM_TRAY_CALLBACK (WM_APP + 20)
#define WM_TRAY_UPDATE   (WM_APP + 21)
#define WM_TRAY_BALLOON      (WM_APP + 22)
#define WM_TRAY_QUIT         (WM_APP + 23)
#define WM_TRAY_SHOW_POPOVER (WM_APP + 24)

#define TRAY_ICON_UID 1u
#define TRAY_ACTION_CAP 16

#define IDM_TOGGLE_POPOVER 1001u
#define IDM_TOGGLE_LIVE    1002u
#define IDM_QUIT           1003u
#define IDM_TOGGLE_WAKE    1004u

struct tirava_tray {
    CRITICAL_SECTION lock;
    HANDLE thread;
    HANDLE ready_event;
    HWND hwnd;
    UINT taskbar_created_msg;
    bool icon_added;
    bool menu_open;

    void (*on_wake)(void *user);
    void *on_wake_user;

    HICON icons[5];

    tirava_tray_state_t state;
    bool balloon_pending;
    char balloon_title[128];
    char balloon_body[384];

    tirava_tray_action_t queue[TRAY_ACTION_CAP];
    int q_head;
    int q_tail;
};

static const wchar_t *g_tray_class_name = L"TiravaTrayWindowClass";

static HWND tray_get_hwnd(const tirava_tray_t *tray) {
    if (!tray) return NULL;
    return (HWND)InterlockedCompareExchangePointer((PVOID volatile *)&tray->hwnd, NULL, NULL);
}

static void tray_set_hwnd(tirava_tray_t *tray, HWND hwnd) {
    if (!tray) return;
    InterlockedExchangePointer((PVOID volatile *)&tray->hwnd, hwnd);
}

static void utf8_to_wide_buf(const char *src, wchar_t *dst, int cap) {
    if (!dst || cap <= 0) return;
    dst[0] = L'\0';
    if (!src || !src[0]) return;
    int n = MultiByteToWideChar(CP_UTF8, 0, src, -1, dst, cap);
    if (n <= 0) {
        dst[cap - 1] = L'\0';
        if (cap >= 2 && dst[cap - 2] >= 0xD800u && dst[cap - 2] <= 0xDBFFu) {
            dst[cap - 2] = L'\0';
        }
    }
}

static void escape_menu_ampersands(const wchar_t *src, wchar_t *dst, size_t cap) {
    if (!dst || cap == 0) return;
    size_t di = 0;
    for (size_t si = 0; src && src[si] != L'\0' && di + 1 < cap; si++) {
        if (src[si] == L'&') {
            if (di + 2 >= cap) break;
            dst[di++] = L'&';
            dst[di++] = L'&';
        } else {
            dst[di++] = src[si];
        }
    }
    dst[di] = L'\0';
}

static float clampf_01(float v) {
    if (v < 0.0f) return 0.0f;
    if (v > 1.0f) return 1.0f;
    return v;
}

static float sdf_round_box(float px, float py, float cx, float cy, float hw, float hh, float r) {
    float dx = (float)fabs((double)(px - cx)) - (hw - r);
    float dy = (float)fabs((double)(py - cy)) - (hh - r);
    float ox = dx > 0.0f ? dx : 0.0f;
    float oy = dy > 0.0f ? dy : 0.0f;
    float outside = (float)sqrt((double)(ox * ox + oy * oy));
    float inside = (dx > dy ? dx : dy);
    if (inside > 0.0f) inside = 0.0f;
    return outside + inside - r;
}

static HICON create_badge_icon(uint32_t bg_rgb) {
    const int size = 32;
    BITMAPV5HEADER bi;
    memset(&bi, 0, sizeof bi);
    bi.bV5Size = sizeof bi;
    bi.bV5Width = size;
    bi.bV5Height = -size; /* top-down */
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000u;
    bi.bV5GreenMask = 0x0000FF00u;
    bi.bV5BlueMask = 0x000000FFu;
    bi.bV5AlphaMask = 0xFF000000u;

    HDC hdc = GetDC(NULL);
    void *bits = NULL;
    HBITMAP hbm_color = CreateDIBSection(hdc, (const BITMAPINFO *)&bi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, hdc);
    if (!hbm_color || !bits) {
        if (hbm_color) DeleteObject(hbm_color);
        return NULL;
    }

    uint32_t *px = (uint32_t *)bits;
    float br = (float)((bg_rgb >> 16) & 0xFFu);
    float bg = (float)((bg_rgb >> 8) & 0xFFu);
    float bb = (float)(bg_rgb & 0xFFu);

    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            float fx = (float)x + 0.5f;
            float fy = (float)y + 0.5f;

            float d_bg = sdf_round_box(fx, fy, 16.0f, 16.0f, 14.5f, 14.5f, 7.0f);
            float a_bg = clampf_01(0.5f - d_bg);

            float shade = 1.08f - 0.14f * ((float)y / (float)(size - 1));
            float cr = br * shade;
            float cg = bg * shade;
            float cb = bb * shade;
            if (cr > 255.0f) cr = 255.0f;
            if (cg > 255.0f) cg = 255.0f;
            if (cb > 255.0f) cb = 255.0f;

            float d1 = sdf_round_box(fx, fy, 9.0f, 16.0f, 1.9f, 5.5f, 1.8f);
            float d2 = sdf_round_box(fx, fy, 16.0f, 16.0f, 1.9f, 9.2f, 1.8f);
            float d3 = sdf_round_box(fx, fy, 23.0f, 16.0f, 1.9f, 6.8f, 1.8f);
            float d_bar = d1 < d2 ? d1 : d2;
            if (d3 < d_bar) d_bar = d3;
            float a_bar = clampf_01(0.5f - d_bar);

            float out_r = cr * (1.0f - a_bar) + 255.0f * a_bar;
            float out_g = cg * (1.0f - a_bar) + 255.0f * a_bar;
            float out_b = cb * (1.0f - a_bar) + 255.0f * a_bar;

            uint32_t ia = (uint32_t)(a_bg * 255.0f + 0.5f);
            uint32_t ir = (uint32_t)(out_r * a_bg + 0.5f);
            uint32_t ig = (uint32_t)(out_g * a_bg + 0.5f);
            uint32_t ib = (uint32_t)(out_b * a_bg + 0.5f);
            if (ir > 255u) ir = 255u;
            if (ig > 255u) ig = 255u;
            if (ib > 255u) ib = 255u;
            px[y * size + x] = (ia << 24) | (ir << 16) | (ig << 8) | ib;
        }
    }

    unsigned char mask_bits[32 * 4];
    memset(mask_bits, 0, sizeof mask_bits);
    HBITMAP hbm_mask = CreateBitmap(size, size, 1, 1, mask_bits);
    if (!hbm_mask) {
        DeleteObject(hbm_color);
        return NULL;
    }

    ICONINFO ii;
    memset(&ii, 0, sizeof ii);
    ii.fIcon = TRUE;
    ii.hbmMask = hbm_mask;
    ii.hbmColor = hbm_color;
    HICON icon = CreateIconIndirect(&ii);

    DeleteObject(hbm_mask);
    DeleteObject(hbm_color);
    return icon;
}

static HICON pick_icon(const tirava_tray_t *tray, tirava_tray_visual_t vis) {
    int idx = (int)vis;
    if (idx < 0 || idx > 4) idx = 0;
    if (tray->icons[idx]) return tray->icons[idx];
    return LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
}

static void fill_nid_base(const tirava_tray_t *tray, NOTIFYICONDATAW *nid) {
    memset(nid, 0, sizeof(*nid));
    nid->cbSize = sizeof(*nid);
    nid->hWnd = tray->hwnd;
    nid->uID = TRAY_ICON_UID;
}

static void apply_tray_icon_update(tirava_tray_t *tray, bool is_add) {
    tirava_tray_visual_t vis;
    char tip_utf8[128];

    EnterCriticalSection(&tray->lock);
    vis = tray->state.visual;
    snprintf(tip_utf8, sizeof tip_utf8, "%s", tray->state.tooltip[0] ? tray->state.tooltip : "Tirava");
    LeaveCriticalSection(&tray->lock);

    NOTIFYICONDATAW nid;
    fill_nid_base(tray, &nid);
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = WM_TRAY_CALLBACK;
    nid.hIcon = pick_icon(tray, vis);
    utf8_to_wide_buf(tip_utf8, nid.szTip, (int)(sizeof(nid.szTip) / sizeof(nid.szTip[0])));

    if (is_add || !tray->icon_added) {
        if (Shell_NotifyIconW(NIM_ADD, &nid)) {
            tray->icon_added = true;
        }
    } else {
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }
}

static void apply_tray_balloon(tirava_tray_t *tray) {
    char title_utf8[128];
    char body_utf8[384];
    bool has = false;

    EnterCriticalSection(&tray->lock);
    if (tray->balloon_pending) {
        snprintf(title_utf8, sizeof title_utf8, "%s", tray->balloon_title);
        snprintf(body_utf8, sizeof body_utf8, "%s", tray->balloon_body);
        tray->balloon_pending = false;
        has = true;
    }
    LeaveCriticalSection(&tray->lock);

    if (!has || !tray->icon_added) return;

    NOTIFYICONDATAW nid;
    fill_nid_base(tray, &nid);
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;
    utf8_to_wide_buf(title_utf8, nid.szInfoTitle, (int)(sizeof(nid.szInfoTitle) / sizeof(nid.szInfoTitle[0])));
    utf8_to_wide_buf(body_utf8, nid.szInfo, (int)(sizeof(nid.szInfo) / sizeof(nid.szInfo[0])));
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

static void push_action(tirava_tray_t *tray, tirava_tray_action_t action) {
    if (action == TIRAVA_TRAY_ACT_NONE) return;

    void (*wake_fn)(void *) = NULL;
    void *wake_user = NULL;

    EnterCriticalSection(&tray->lock);
    int next_head = (tray->q_head + 1) % TRAY_ACTION_CAP;
    if (next_head == tray->q_tail) {
        tray->q_tail = (tray->q_tail + 1) % TRAY_ACTION_CAP;
    }
    tray->queue[tray->q_head] = action;
    tray->q_head = next_head;
    wake_fn = tray->on_wake;
    wake_user = tray->on_wake_user;
    LeaveCriticalSection(&tray->lock);

    if (wake_fn) {
        wake_fn(wake_user);
    }
}

static void append_utf8_item(HMENU menu, UINT flags, UINT_PTR id, const char *label_utf8) {
    wchar_t raw[256];
    wchar_t esc[512];
    utf8_to_wide_buf(label_utf8, raw, (int)(sizeof(raw) / sizeof(raw[0])));
    escape_menu_ampersands(raw, esc, sizeof(esc) / sizeof(esc[0]));
    AppendMenuW(menu, flags, id, esc);
}

static void show_context_menu(tirava_tray_t *tray) {
    if (tray->menu_open) return;
    tray->menu_open = true;

    tirava_tray_state_t st;
    EnterCriticalSection(&tray->lock);
    st = tray->state;
    LeaveCriticalSection(&tray->lock);

    HMENU menu = CreatePopupMenu();
    if (!menu) {
        tray->menu_open = false;
        return;
    }

    AppendMenuW(menu, MF_STRING, IDM_TOGGLE_POPOVER,
                st.popover_visible ? L"Hide Tirava" : L"Open Tirava");
    SetMenuDefaultItem(menu, IDM_TOGGLE_POPOVER, FALSE);

    char rec_label[192];
    const char *base_rec = st.live_active
        ? (st.live_stopping ? "Finalizing..." : "Stop Recording")
        : "Start Recording";
    if (st.hotkey_enabled && st.hotkey_label[0]) {
        snprintf(rec_label, sizeof rec_label, "%s\t%s", base_rec, st.hotkey_label);
    } else {
        snprintf(rec_label, sizeof rec_label, "%s", base_rec);
    }
    UINT rec_flags = MF_STRING;
    if (!st.has_engine || st.file_active || st.live_stopping) {
        rec_flags |= MF_DISABLED | MF_GRAYED;
    }
    append_utf8_item(menu, rec_flags, IDM_TOGGLE_LIVE, rec_label);

    UINT wake_flags = MF_STRING | (st.wake_enabled ? MF_CHECKED : 0u);
    if (!st.has_engine && !st.wake_enabled) {
        wake_flags |= MF_DISABLED | MF_GRAYED;
    }
    AppendMenuW(menu, wake_flags, IDM_TOGGLE_WAKE, L"Wake Phrase");

    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, IDM_QUIT, L"Quit Tirava");

    POINT pt = { 0, 0 };
    if (!GetCursorPos(&pt)) {
        DWORD mp = GetMessagePos();
        pt.x = (LONG)(short)LOWORD(mp);
        pt.y = (LONG)(short)HIWORD(mp);
    }
    SetForegroundWindow(tray->hwnd);
    UINT cmd = (UINT)TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                                      pt.x, pt.y, tray->hwnd, NULL);
    PostMessageW(tray->hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
    tray->menu_open = false;

    if (cmd == IDM_TOGGLE_POPOVER) {
        push_action(tray, TIRAVA_TRAY_ACT_TOGGLE_POPOVER);
    } else if (cmd == IDM_TOGGLE_LIVE) {
        push_action(tray, TIRAVA_TRAY_ACT_TOGGLE_LIVE);
    } else if (cmd == IDM_TOGGLE_WAKE) {
        push_action(tray, TIRAVA_TRAY_ACT_TOGGLE_WAKE);
    } else if (cmd == IDM_QUIT) {
        push_action(tray, TIRAVA_TRAY_ACT_QUIT);
    }
}

static LRESULT CALLBACK tray_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    tirava_tray_t *tray = (tirava_tray_t *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    if (tray && tray->taskbar_created_msg != 0 && msg == tray->taskbar_created_msg) {
        tray->icon_added = false;
        apply_tray_icon_update(tray, true);
        return 0;
    }

    switch (msg) {
    case WM_TRAY_CALLBACK:
        if (!tray) return 0;
        if (lp == WM_LBUTTONUP) {
            push_action(tray, TIRAVA_TRAY_ACT_TOGGLE_POPOVER);
        } else if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU) {
            show_context_menu(tray);
        }
        return 0;
    case WM_TRAY_UPDATE:
        if (tray) apply_tray_icon_update(tray, false);
        return 0;
    case WM_TRAY_BALLOON:
        if (tray) apply_tray_balloon(tray);
        return 0;
    case WM_TRAY_SHOW_POPOVER:
        if (tray) push_action(tray, TIRAVA_TRAY_ACT_SHOW_POPOVER);
        return 0;
    case WM_TRAY_QUIT:
        if (tray && tray->icon_added) {
            NOTIFYICONDATAW nid;
            fill_nid_base(tray, &nid);
            Shell_NotifyIconW(NIM_DELETE, &nid);
            tray->icon_added = false;
        }
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (tray && tray->icon_added) {
            NOTIFYICONDATAW nid;
            fill_nid_base(tray, &nid);
            Shell_NotifyIconW(NIM_DELETE, &nid);
            tray->icon_added = false;
        }
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static unsigned __stdcall tray_thread_proc(void *param) {
    tirava_tray_t *tray = (tirava_tray_t *)param;
    HINSTANCE hinst = GetModuleHandleW(NULL);

    WNDCLASSEXW wc;
    if (!GetClassInfoExW(hinst, g_tray_class_name, &wc)) {
        memset(&wc, 0, sizeof wc);
        wc.cbSize = sizeof wc;
        wc.lpfnWndProc = tray_wnd_proc;
        wc.hInstance = hinst;
        wc.lpszClassName = g_tray_class_name;
        RegisterClassExW(&wc);
    }

    tray->taskbar_created_msg = RegisterWindowMessageW(L"TaskbarCreated");

    /* Top-level hidden window (NOT HWND_MESSAGE) so it receives TaskbarCreated broadcasts. */
    HWND hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW,
        g_tray_class_name,
        L"Tirava Tray",
        WS_POPUP,
        0, 0, 0, 0,
        NULL, NULL, hinst, NULL);

    if (!hwnd) {
        SetEvent(tray->ready_event);
        return 1;
    }

    tray_set_hwnd(tray, hwnd);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)tray);
    SetEvent(tray->ready_event);
    apply_tray_icon_update(tray, true);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    tray_set_hwnd(tray, NULL);
    return 0;
}

tirava_tray_t *tirava_tray_create(void (*on_wake)(void *user), void *user) {
    tirava_tray_t *tray = (tirava_tray_t *)calloc(1, sizeof(tirava_tray_t));
    if (!tray) return NULL;

    InitializeCriticalSection(&tray->lock);
    tray->on_wake = on_wake;
    tray->on_wake_user = user;
    snprintf(tray->state.tooltip, sizeof tray->state.tooltip, "Tirava");

    tray->icons[TIRAVA_TRAY_VIS_IDLE] = create_badge_icon(0x2563EBu);
    tray->icons[TIRAVA_TRAY_VIS_RECORDING] = create_badge_icon(0xEF4444u);
    tray->icons[TIRAVA_TRAY_VIS_BUSY] = create_badge_icon(0xF59E0Bu);
    tray->icons[TIRAVA_TRAY_VIS_ERROR] = create_badge_icon(0x64748Bu);
    tray->icons[TIRAVA_TRAY_VIS_WAKE] = create_badge_icon(0x0D9488u);

    tray->ready_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!tray->ready_event) {
        for (int i = 0; i < 5; i++) {
            if (tray->icons[i]) DestroyIcon(tray->icons[i]);
        }
        DeleteCriticalSection(&tray->lock);
        free(tray);
        return NULL;
    }

    uintptr_t th = _beginthreadex(NULL, 0, tray_thread_proc, tray, 0, NULL);
    if (th == 0) {
        CloseHandle(tray->ready_event);
        for (int i = 0; i < 5; i++) {
            if (tray->icons[i]) DestroyIcon(tray->icons[i]);
        }
        DeleteCriticalSection(&tray->lock);
        free(tray);
        return NULL;
    }

    tray->thread = (HANDLE)th;
    HANDLE waits[2] = { tray->ready_event, tray->thread };
    WaitForMultipleObjects(2, waits, FALSE, INFINITE);
    CloseHandle(tray->ready_event);
    tray->ready_event = NULL;

    if (!tray_get_hwnd(tray)) {
        WaitForSingleObject(tray->thread, INFINITE);
        CloseHandle(tray->thread);
        for (int i = 0; i < 5; i++) {
            if (tray->icons[i]) DestroyIcon(tray->icons[i]);
        }
        DeleteCriticalSection(&tray->lock);
        free(tray);
        return NULL;
    }

    return tray;
}

void tirava_tray_destroy(tirava_tray_t *tray) {
    if (!tray) return;

    EnterCriticalSection(&tray->lock);
    tray->on_wake = NULL;
    tray->on_wake_user = NULL;
    LeaveCriticalSection(&tray->lock);

    HWND h = tray_get_hwnd(tray);
    if (h) {
        PostMessageW(h, WM_CANCELMODE, 0, 0);
        PostMessageW(h, WM_TRAY_QUIT, 0, 0);
    }
    if (tray->thread) {
        WaitForSingleObject(tray->thread, INFINITE);
        CloseHandle(tray->thread);
        tray->thread = NULL;
    }
    for (int i = 0; i < 5; i++) {
        if (tray->icons[i]) {
            DestroyIcon(tray->icons[i]);
            tray->icons[i] = NULL;
        }
    }
    DeleteCriticalSection(&tray->lock);
    free(tray);
}

void tirava_tray_update(tirava_tray_t *tray, const tirava_tray_state_t *state) {
    if (!tray || !state) return;

    EnterCriticalSection(&tray->lock);
    tray->state = *state;
    LeaveCriticalSection(&tray->lock);

    HWND h = tray_get_hwnd(tray);
    if (h) {
        PostMessageW(h, WM_TRAY_UPDATE, 0, 0);
    }
}

void tirava_tray_notify(tirava_tray_t *tray, const char *title_utf8, const char *body_utf8) {
    if (!tray || !body_utf8 || !body_utf8[0]) return;

    EnterCriticalSection(&tray->lock);
    snprintf(tray->balloon_title, sizeof tray->balloon_title, "%s",
             (title_utf8 && title_utf8[0]) ? title_utf8 : "Tirava");
    snprintf(tray->balloon_body, sizeof tray->balloon_body, "%s", body_utf8);
    tray->balloon_pending = true;
    LeaveCriticalSection(&tray->lock);

    HWND h = tray_get_hwnd(tray);
    if (h) {
        PostMessageW(h, WM_TRAY_BALLOON, 0, 0);
    }
}

bool tirava_tray_poll_action(tirava_tray_t *tray, tirava_tray_action_t *out_action) {
    if (!tray || !out_action) return false;
    bool found = false;

    EnterCriticalSection(&tray->lock);
    if (tray->q_tail != tray->q_head) {
        *out_action = tray->queue[tray->q_tail];
        tray->q_tail = (tray->q_tail + 1) % TRAY_ACTION_CAP;
        found = true;
    }
    LeaveCriticalSection(&tray->lock);

    return found;
}

bool tirava_tray_get_icon_rect(const tirava_tray_t *tray, int *left, int *top, int *right, int *bottom) {
    HWND h = tray_get_hwnd(tray);
    if (!h) return false;
    NOTIFYICONIDENTIFIER nii;
    memset(&nii, 0, sizeof nii);
    nii.cbSize = sizeof nii;
    nii.hWnd = h;
    nii.uID = TRAY_ICON_UID;

    RECT rc;
    memset(&rc, 0, sizeof rc);
    if (SUCCEEDED(Shell_NotifyIconGetRect(&nii, &rc))) {
        if (left) *left = (int)rc.left;
        if (top) *top = (int)rc.top;
        if (right) *right = (int)rc.right;
        if (bottom) *bottom = (int)rc.bottom;
        return true;
    }
    return false;
}

void tirava_tray_apply_window_icon(const tirava_tray_t *tray, void *hwnd) {
    if (!tray || !hwnd) return;
    HICON icon = pick_icon(tray, TIRAVA_TRAY_VIS_IDLE);
    if (!icon) return;
    SendMessageW((HWND)hwnd, WM_SETICON, ICON_BIG, (LPARAM)icon);
    SendMessageW((HWND)hwnd, WM_SETICON, ICON_SMALL, (LPARAM)icon);
}
