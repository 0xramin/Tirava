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
#include <mmsystem.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tirava_dictation.h"

#define HOTKEY_ID_BASE 1
#define WM_DICT_SET_HOTKEY   (WM_APP + 10)
#define WM_DICT_OVERLAY      (WM_APP + 11)
#define WM_DICT_QUIT         (WM_APP + 12)
#define WM_DICT_SUSPEND      (WM_APP + 13)
#define WM_DICT_MOUSE_HOTKEY (WM_APP + 14)
#define WM_DICT_SYNC_CAPTION (WM_APP + 15)

static const wchar_t *kHotkeyClass  = L"TiravaHotkeyMsgWin";
static const wchar_t *kPillClass    = L"TiravaOverlayPillWin";
static const wchar_t *kCaptionClass = L"TiravaCaptionBarWin";

typedef struct set_hk_req {
    int slot;
    tirava_hotkey_t hk;
    bool ok;
    char err[256];
} set_hk_req_t;

struct tirava_dictation {
    void (*on_hotkey)(int slot, bool is_release, void *user);
    void *user;

    HANDLE thread;
    HANDLE ready_ev;
    DWORD thread_id;

    HWND msg_hwnd;
    HWND pill_hwnd;
    HFONT pill_font;
    int pill_dpi;
    int pill_w;
    int pill_h;

    HWND caption_hwnd;
    HFONT caption_font;

    volatile LONG slot_registered[TIRAVA_HOTKEY_SLOTS];
    tirava_hotkey_t slots[TIRAVA_HOTKEY_SLOTS];

    HHOOK mouse_hook;
    bool suspended;
    int swallow_x1_slot;
    int swallow_x2_slot;
    int swallow_mid_slot;

    CRITICAL_SECTION ov_lock;
    bool ov_visible;
    bool ov_active_red;
    bool ov_pending;
    float ov_level;
    tirava_pill_pos_t ov_pill_pos;
    wchar_t ov_text[128];

    bool cap_visible;
    bool cap_pending;
    wchar_t cap_text[512];
};

static bool utf8_to_wide_buf(const char *utf8, wchar_t *out, int cap) {
    if (!utf8 || !out || cap <= 0) return false;
    out[0] = L'\0';
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out, cap);
    if (n <= 0) {
        out[cap - 1] = L'\0';
        if (cap >= 2 && out[cap - 2] >= 0xD800u && out[cap - 2] <= 0xDBFFu) {
            out[cap - 2] = L'\0';
        }
        return false;
    }
    return true;
}

static wchar_t *utf8_to_wide_alloc(const char *utf8, int *out_chars) {
    if (!utf8 || utf8[0] == '\0') return NULL;
    int needed = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0);
    if (needed <= 0) return NULL;
    wchar_t *wbuf = (wchar_t *)malloc((size_t)needed * sizeof(wchar_t));
    if (!wbuf) return NULL;
    if (MultiByteToWideChar(CP_UTF8, 0, utf8, -1, wbuf, needed) <= 0) {
        free(wbuf);
        return NULL;
    }
    if (out_chars) *out_chars = needed - 1; /* exclude NUL */
    return wbuf;
}

/* ------------------------------------------------------------------------ */
/* Non-activating floating pill overlay window (per-pixel alpha SDF)        */
/* ------------------------------------------------------------------------ */

static float pill_clamp01(float v) {
    if (!(v >= 0.0f)) return 0.0f;
    if (v > 1.0f) return 1.0f;
    return v;
}

static float pill_sdf_round_box(float px, float py, float cx, float cy, float hw, float hh, float r) {
    float dx = (float)fabs((double)(px - cx)) - (hw - r);
    float dy = (float)fabs((double)(py - cy)) - (hh - r);
    float ox = dx > 0.0f ? dx : 0.0f;
    float oy = dy > 0.0f ? dy : 0.0f;
    float outside = (float)sqrt((double)(ox * ox + oy * oy));
    float inside = dx > dy ? dx : dy;
    if (inside > 0.0f) inside = 0.0f;
    return outside + inside - r;
}

static HBITMAP create_argb_dib(HDC hdc, int w, int h, void **out_bits) {
    BITMAPV5HEADER bi;
    memset(&bi, 0, sizeof bi);
    bi.bV5Size = sizeof bi;
    bi.bV5Width = w;
    bi.bV5Height = -h; /* top-down */
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000u;
    bi.bV5GreenMask = 0x0000FF00u;
    bi.bV5BlueMask = 0x000000FFu;
    bi.bV5AlphaMask = 0xFF000000u;
    return CreateDIBSection(hdc, (const BITMAPINFO *)&bi, DIB_RGB_COLORS, out_bits, NULL, 0);
}

static bool wide_has_rtl(const wchar_t *s) {
    if (!s) return false;
    for (; *s; s++) {
        wchar_t ch = *s;
        if ((ch >= 0x0600 && ch <= 0x06FF) ||
            (ch >= 0xFB50 && ch <= 0xFDFF) ||
            (ch >= 0xFE70 && ch <= 0xFEFF)) {
            return true;
        }
    }
    return false;
}

static void render_and_present_pill(tirava_dictation_t *d) {
    if (!d || !d->pill_hwnd) return;

    bool red = false;
    float level = 0.0f;
    tirava_pill_pos_t pill_pos = TIRAVA_PILL_BOTTOM_CENTER;
    wchar_t raw_label[128];
    raw_label[0] = L'\0';
    EnterCriticalSection(&d->ov_lock);
    red = d->ov_active_red;
    level = d->ov_level;
    pill_pos = d->ov_pill_pos;
    wcsncpy(raw_label, d->ov_text, 127);
    raw_label[127] = L'\0';
    LeaveCriticalSection(&d->ov_lock);
    level = pill_clamp01(level);

    int dpi = d->pill_dpi > 0 ? d->pill_dpi : 96;
    float scale = (float)dpi / 96.0f;
    int pill_h = MulDiv(36, dpi, 96);
    int pad = MulDiv(10, dpi, 96);

    HDC screen_dc = GetDC(NULL);
    if (!screen_dc) return;
    HDC mem_dc = CreateCompatibleDC(screen_dc);
    if (!mem_dc) {
        ReleaseDC(NULL, screen_dc);
        return;
    }

    int left_pad = (int)((float)pill_h * 0.52f);
    float dot_r = (float)pill_h * 0.155f;
    int text_gap = MulDiv(10, dpi, 96);
    int eq_w = red ? MulDiv(34, dpi, 96) : 0;
    int right_pad = MulDiv(16, dpi, 96);
    int min_w = MulDiv(168, dpi, 96);
    int max_w = MulDiv(248, dpi, 96);
    int overhead_w = left_pad + (int)(dot_r + 0.5f) + text_gap + eq_w + right_pad;
    int max_text_w = max_w - overhead_w;
    if (max_text_w < 40) max_text_w = 40;

    bool has_rtl = wide_has_rtl(raw_label);
    wchar_t display_label[140];
    wcsncpy(display_label, raw_label, 127);
    display_label[127] = L'\0';

    HGDIOBJ old_font = d->pill_font ? SelectObject(mem_dc, d->pill_font) : NULL;
    RECT calc = { 0, 0, 0, 0 };
    if (display_label[0] != L'\0') {
        DrawTextW(mem_dc, display_label, -1, &calc, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
        /* If preview overflows max pill width, keep the trailing (most recent) words. */
        if ((int)(calc.right - calc.left) > max_text_w) {
            size_t len = wcslen(raw_label);
            size_t start = 0;
            while (start + 1 < len) {
                /* Skip forward to next word boundary when possible */
                size_t next = start + 1;
                while (next < len && raw_label[next] != L' ') next++;
                if (next < len && raw_label[next] == L' ') {
                    start = next + 1;
                } else {
                    start++;
                    if (start < len && raw_label[start] >= 0xDC00u && raw_label[start] <= 0xDFFFu) {
                        start++;
                    }
                }
                _snwprintf(display_label, 139, L"\x2026 %s", raw_label + start);
                display_label[139] = L'\0';
                calc.left = calc.top = calc.right = calc.bottom = 0;
                DrawTextW(mem_dc, display_label, -1, &calc, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
                if ((int)(calc.right - calc.left) <= max_text_w) break;
            }
        }
    }
    int text_w = (int)(calc.right - calc.left);
    int pill_w = overhead_w + text_w;
    if (pill_w < min_w) pill_w = min_w;
    if (pill_w > max_w) pill_w = max_w;

    d->pill_w = pill_w;
    d->pill_h = pill_h;

    int surf_w = pill_w + 2 * pad;
    int surf_h = pill_h + 2 * pad;

    void *bits_main = NULL;
    void *bits_text = NULL;
    HBITMAP hbm_main = create_argb_dib(screen_dc, surf_w, surf_h, &bits_main);
    HBITMAP hbm_text = create_argb_dib(screen_dc, surf_w, surf_h, &bits_text);
    if (!hbm_main || !bits_main || !hbm_text || !bits_text) {
        if (old_font) SelectObject(mem_dc, old_font);
        if (hbm_main) DeleteObject(hbm_main);
        if (hbm_text) DeleteObject(hbm_text);
        DeleteDC(mem_dc);
        ReleaseDC(NULL, screen_dc);
        return;
    }

    uint32_t *dst = (uint32_t *)bits_main;
    float cx = (float)surf_w * 0.5f;
    float cy = (float)surf_h * 0.5f;
    float hw = (float)pill_w * 0.5f;
    float hh = (float)pill_h * 0.5f;
    float rad = hh;

    float sh_off_y = 2.0f * scale;
    float sh_sigma = 4.2f * scale;
    float border_w = 1.0f * scale;

    float dot_cx = (float)pad + (float)pill_h * 0.52f;
    float dot_cy = cy;
    float pulse = red ? (0.5f + 0.5f * (float)sin((double)(GetTickCount64() % 1800u) * (6.28318530718 / 1800.0))) : 0.0f;
    float halo_span = (red ? (3.4f + 2.4f * pulse) : 4.0f) * scale;
    float halo_peak = red ? (0.16f + 0.22f * pulse) : 0.22f;
    float dot_r_col = red ? 239.0f : 245.0f;
    float dot_g_col = red ? 68.0f : 158.0f;
    float dot_b_col = red ? 68.0f : 11.0f;

    /* 5-bar mini equalizer geometry on the right inside the capsule */
    static const float kEqMult[5] = { 0.45f, 0.85f, 1.0f, 0.78f, 0.50f };
    float eq_bar_w = 2.6f * scale;
    float eq_gap = 2.6f * scale;
    float eq_total_w = 5.0f * eq_bar_w + 4.0f * eq_gap;
    float eq_right = (float)(pad + pill_w) - 14.0f * scale;
    float eq_x0 = eq_right - eq_total_w;
    float eq_max_hh = (float)pill_h * 0.25f;
    float eq_min_hh = 1.6f * scale;
    float eq_hh[5];
    for (int b = 0; b < 5; b++) {
        float h_val = eq_min_hh + (eq_max_hh - eq_min_hh) * pill_clamp01(level * kEqMult[b]);
        eq_hh[b] = h_val;
    }

    /* Pass 1: SDF capsule + soft drop shadow + 1px anti-aliased border + dot + 5-bar equalizer */
    for (int y = 0; y < surf_h; y++) {
        float fy = (float)y + 0.5f;
        uint32_t *row = dst + (size_t)y * (size_t)surf_w;
        for (int x = 0; x < surf_w; x++) {
            float fx = (float)x + 0.5f;

            float d_sh = pill_sdf_round_box(fx, fy - sh_off_y, cx, cy, hw, hh, rad);
            float sh_a = 0.0f;
            if (d_sh > 0.0f) {
                float t = d_sh / sh_sigma;
                sh_a = 0.30f * (float)exp((double)(-t * t * 1.15f));
            } else {
                sh_a = 0.30f;
            }

            float d_pill = pill_sdf_round_box(fx, fy, cx, cy, hw, hh, rad);
            float pill_cov = pill_clamp01(0.5f - d_pill);

            float out_r = 0.0f;
            float out_g = 0.0f;
            float out_b = 0.0f;
            float out_a = sh_a;

            if (pill_cov > 0.0f) {
                float b_cov = pill_clamp01(0.5f - (-(d_pill + border_w)));
                float src_r = 24.0f * (1.0f - b_cov) + 78.0f * b_cov;
                float src_g = 26.0f * (1.0f - b_cov) + 86.0f * b_cov;
                float src_b = 34.0f * (1.0f - b_cov) + 108.0f * b_cov;
                float src_a = 0.94f * (1.0f - b_cov) + 0.96f * b_cov;

                float dx_d = fx - dot_cx;
                float dy_d = fy - dot_cy;
                float dist_d = (float)sqrt((double)(dx_d * dx_d + dy_d * dy_d));
                float d_dot = dist_d - dot_r;

                if (d_dot > 0.0f && d_dot < halo_span * 2.5f) {
                    float ht = d_dot / halo_span;
                    float ha = halo_peak * (float)exp((double)(-ht * ht * 1.4f));
                    src_r = src_r * (1.0f - ha) + dot_r_col * ha;
                    src_g = src_g * (1.0f - ha) + dot_g_col * ha;
                    src_b = src_b * (1.0f - ha) + dot_b_col * ha;
                }

                float dot_cov = pill_clamp01(0.5f - d_dot);
                if (dot_cov > 0.0f) {
                    src_r = src_r * (1.0f - dot_cov) + dot_r_col * dot_cov;
                    src_g = src_g * (1.0f - dot_cov) + dot_g_col * dot_cov;
                    src_b = src_b * (1.0f - dot_cov) + dot_b_col * dot_cov;
                    src_a = src_a * (1.0f - dot_cov) + 1.0f * dot_cov;
                }

                if (red && fx >= eq_x0 - 2.0f && fx <= eq_right + 2.0f) {
                    float eq_cov = 0.0f;
                    for (int b = 0; b < 5; b++) {
                        float bcx = eq_x0 + (float)b * (eq_bar_w + eq_gap) + eq_bar_w * 0.5f;
                        float d_bar = pill_sdf_round_box(fx, fy, bcx, cy, eq_bar_w * 0.5f, eq_hh[b], eq_bar_w * 0.5f);
                        float c = pill_clamp01(0.5f - d_bar);
                        if (c > eq_cov) eq_cov = c;
                    }
                    if (eq_cov > 0.0f) {
                        float ba = eq_cov * (0.55f + 0.45f * level);
                        src_r = src_r * (1.0f - ba) + 248.0f * ba;
                        src_g = src_g * (1.0f - ba) + 113.0f * ba;
                        src_b = src_b * (1.0f - ba) + 113.0f * ba;
                        src_a = src_a * (1.0f - ba) + 1.0f * ba;
                    }
                }

                float eff_a = src_a * pill_cov;
                float new_a = eff_a + sh_a * (1.0f - eff_a);
                if (new_a > 0.0001f) {
                    out_r = (src_r * eff_a) / new_a;
                    out_g = (src_g * eff_a) / new_a;
                    out_b = (src_b * eff_a) / new_a;
                }
                out_a = new_a;
            }

            uint32_t ia = (uint32_t)(pill_clamp01(out_a) * 255.0f + 0.5f);
            uint32_t ir = (uint32_t)(pill_clamp01(out_r / 255.0f) * out_a * 255.0f + 0.5f);
            uint32_t ig = (uint32_t)(pill_clamp01(out_g / 255.0f) * out_a * 255.0f + 0.5f);
            uint32_t ib = (uint32_t)(pill_clamp01(out_b / 255.0f) * out_a * 255.0f + 0.5f);
            if (ir > ia) ir = ia;
            if (ig > ia) ig = ia;
            if (ib > ia) ib = ia;
            row[x] = (ia << 24) | (ir << 16) | (ig << 8) | ib;
        }
    }

    /* Pass 2: Draw grayscale anti-aliased text onto black scratch DIB and composite with alpha intact */
    memset(bits_text, 0, (size_t)surf_w * (size_t)surf_h * 4u);
    RECT tr;
    tr.left = (int)(dot_cx + dot_r + 10.0f * scale);
    tr.top = pad;
    tr.right = pad + pill_w - eq_w - right_pad;
    tr.bottom = pad + pill_h;

    if (display_label[0] != L'\0' && tr.right > tr.left) {
        HGDIOBJ prev_bmp = SelectObject(mem_dc, hbm_text);
        SetBkMode(mem_dc, TRANSPARENT);
        SetTextColor(mem_dc, RGB(255, 255, 255));
        UINT dt_flags = (has_rtl ? (DT_RTLREADING | DT_RIGHT) : DT_LEFT) |
                        DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;
        DrawTextW(mem_dc, display_label, -1, &tr, dt_flags);
        GdiFlush();
        SelectObject(mem_dc, prev_bmp);

        const uint32_t *tpx = (const uint32_t *)bits_text;
        int y0 = tr.top < 0 ? 0 : tr.top;
        int y1 = tr.bottom > surf_h ? surf_h : tr.bottom;
        int x0 = tr.left < 0 ? 0 : tr.left;
        int x1 = tr.right > surf_w ? surf_w : tr.right;

        for (int y = y0; y < y1; y++) {
            size_t off = (size_t)y * (size_t)surf_w;
            for (int x = x0; x < x1; x++) {
                uint32_t tp = tpx[off + (size_t)x];
                uint32_t cov_i = (tp >> 8) & 0xFFu;
                if (cov_i == 0u) continue;
                float cov = (float)cov_i / 255.0f;

                uint32_t dp = dst[off + (size_t)x];
                float da = (float)((dp >> 24) & 0xFFu) / 255.0f;
                float dr = (float)((dp >> 16) & 0xFFu);
                float dg = (float)((dp >> 8) & 0xFFu);
                float db = (float)(dp & 0xFFu);

                float out_a = cov + da * (1.0f - cov);
                float out_r = 244.0f * cov + dr * (1.0f - cov);
                float out_g = 246.0f * cov + dg * (1.0f - cov);
                float out_b = 250.0f * cov + db * (1.0f - cov);

                uint32_t ia = (uint32_t)(pill_clamp01(out_a) * 255.0f + 0.5f);
                uint32_t ir = (uint32_t)(out_r > 255.0f ? 255.0f : (out_r + 0.5f));
                uint32_t ig = (uint32_t)(out_g > 255.0f ? 255.0f : (out_g + 0.5f));
                uint32_t ib = (uint32_t)(out_b > 255.0f ? 255.0f : (out_b + 0.5f));
                if (ir > ia) ir = ia;
                if (ig > ia) ig = ia;
                if (ib > ia) ib = ia;
                dst[off + (size_t)x] = (ia << 24) | (ir << 16) | (ig << 8) | ib;
            }
        }
    }

    if (old_font) SelectObject(mem_dc, old_font);

    /* Pass 3: Present via UpdateLayeredWindow on the active monitor */
    RECT wa;
    HWND fg = GetForegroundWindow();
    HMONITOR mon = fg ? MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST) : NULL;
    if (!mon) {
        POINT cur = { 0, 0 };
        if (GetCursorPos(&cur)) {
            mon = MonitorFromPoint(cur, MONITOR_DEFAULTTONEAREST);
        }
    }
    MONITORINFO mi;
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    if (mon && GetMonitorInfoW(mon, &mi)) {
        wa = mi.rcWork;
    } else if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0)) {
        wa.left = 0;
        wa.top = 0;
        wa.right = GetSystemMetrics(SM_CXSCREEN);
        wa.bottom = GetSystemMetrics(SM_CYSCREEN);
    }

    int margin = MulDiv(22, dpi, 96);
    POINT pt_dst;
    if (pill_pos == TIRAVA_PILL_TOP_CENTER) {
        pt_dst.x = wa.left + ((wa.right - wa.left) - surf_w) / 2;
        pt_dst.y = wa.top - pad + margin;
    } else if (pill_pos == TIRAVA_PILL_BOTTOM_RIGHT) {
        pt_dst.x = wa.right - pill_w - pad - margin;
        pt_dst.y = wa.bottom - pill_h - pad - margin;
    } else {
        pt_dst.x = wa.left + ((wa.right - wa.left) - surf_w) / 2;
        pt_dst.y = wa.bottom - pill_h - pad - margin;
    }
    SIZE sz = { surf_w, surf_h };
    POINT pt_src = { 0, 0 };
    BLENDFUNCTION bf;
    bf.BlendOp = AC_SRC_OVER;
    bf.BlendFlags = 0;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;

    HGDIOBJ old_bmp = SelectObject(mem_dc, hbm_main);
    UpdateLayeredWindow(d->pill_hwnd, screen_dc, &pt_dst, &sz, mem_dc, &pt_src, 0, &bf, ULW_ALPHA);
    SelectObject(mem_dc, old_bmp);

    SetWindowPos(d->pill_hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

    DeleteObject(hbm_text);
    DeleteObject(hbm_main);
    DeleteDC(mem_dc);
    ReleaseDC(NULL, screen_dc);
}

static LRESULT CALLBACK pill_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_NCCREATE: {
            CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
            return TRUE;
        }
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_ERASEBKGND:
            return 1;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

static void create_pill_window(tirava_dictation_t *d, HINSTANCE hinst) {
    HDC screen = GetDC(NULL);
    int dpi = screen ? GetDeviceCaps(screen, LOGPIXELSY) : 96;
    if (screen) ReleaseDC(NULL, screen);
    if (dpi <= 0) dpi = 96;
    d->pill_dpi = dpi;
    d->pill_w = MulDiv(220, dpi, 96);
    d->pill_h = MulDiv(36, dpi, 96);

    /* Grayscale AA (not ClearType) avoids subpixel color fringing on per-pixel alpha surfaces. */
    d->pill_font = CreateFontW(-MulDiv(13, dpi, 96), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    DWORD ex_style = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED;
    d->pill_hwnd = CreateWindowExW(ex_style, kPillClass, L"", WS_POPUP,
                                   0, 0, d->pill_w, d->pill_h,
                                   NULL, NULL, hinst, d);
    /* Do NOT call SetWindowRgn or SetLayeredWindowAttributes: UpdateLayeredWindow handles shape & alpha. */
}

static void render_and_present_caption_bar(tirava_dictation_t *d) {
    if (!d || !d->caption_hwnd) return;

    wchar_t raw_text[512];
    raw_text[0] = L'\0';
    EnterCriticalSection(&d->ov_lock);
    wcsncpy(raw_text, d->cap_text, 511);
    raw_text[511] = L'\0';
    LeaveCriticalSection(&d->ov_lock);

    wchar_t display[520];
    size_t rlen = wcslen(raw_text);
    const size_t kMaxChars = 220u;
    if (rlen > kMaxChars) {
        size_t start = rlen - kMaxChars;
        while (start < rlen && raw_text[start] != L' ') start++;
        if (start < rlen && raw_text[start] == L' ') {
            start++;
        } else {
            start = rlen - kMaxChars;
            if (start < rlen && raw_text[start] >= 0xDC00u && raw_text[start] <= 0xDFFFu) {
                start++;
            }
        }
        _snwprintf(display, 519, L"\x2026 %s", raw_text + start);
        display[519] = L'\0';
    } else {
        wcsncpy(display, raw_text, 511);
        display[511] = L'\0';
    }

    int dpi = d->pill_dpi > 0 ? d->pill_dpi : 96;
    float scale = (float)dpi / 96.0f;
    int pad_x = MulDiv(18, dpi, 96);
    int pad_y = MulDiv(10, dpi, 96);
    int sh_pad = MulDiv(10, dpi, 96);
    int min_w = MulDiv(240, dpi, 96);
    int max_inner_w = MulDiv(700, dpi, 96);
    int max_text_h = MulDiv(84, dpi, 96);

    HDC screen_dc = GetDC(NULL);
    if (!screen_dc) return;
    HDC mem_dc = CreateCompatibleDC(screen_dc);
    if (!mem_dc) {
        ReleaseDC(NULL, screen_dc);
        return;
    }

    bool has_rtl = wide_has_rtl(display);
    UINT fmt_flags = DT_WORDBREAK | DT_NOPREFIX | DT_END_ELLIPSIS |
                     (has_rtl ? (DT_RTLREADING | DT_RIGHT) : DT_CENTER);

    HGDIOBJ old_font = d->caption_font ? SelectObject(mem_dc, d->caption_font) : NULL;
    RECT calc = { 0, 0, max_inner_w, 0 };
    if (display[0] != L'\0') {
        DrawTextW(mem_dc, display, -1, &calc, fmt_flags | DT_CALCRECT);
    } else {
        calc.right = MulDiv(180, dpi, 96);
        calc.bottom = MulDiv(22, dpi, 96);
    }
    int text_w = (int)(calc.right - calc.left);
    int text_h = (int)(calc.bottom - calc.top);
    if (text_h < MulDiv(22, dpi, 96)) text_h = MulDiv(22, dpi, 96);
    if (text_h > max_text_h) text_h = max_text_h;

    int box_w = text_w + 2 * pad_x;
    if (box_w < min_w) box_w = min_w;
    if (box_w > max_inner_w + 2 * pad_x) box_w = max_inner_w + 2 * pad_x;
    int box_h = text_h + 2 * pad_y;

    int surf_w = box_w + 2 * sh_pad;
    int surf_h = box_h + 2 * sh_pad;

    void *bits_main = NULL;
    void *bits_text = NULL;
    HBITMAP hbm_main = create_argb_dib(screen_dc, surf_w, surf_h, &bits_main);
    HBITMAP hbm_text = create_argb_dib(screen_dc, surf_w, surf_h, &bits_text);
    if (!hbm_main || !bits_main || !hbm_text || !bits_text) {
        if (old_font) SelectObject(mem_dc, old_font);
        if (hbm_main) DeleteObject(hbm_main);
        if (hbm_text) DeleteObject(hbm_text);
        DeleteDC(mem_dc);
        ReleaseDC(NULL, screen_dc);
        return;
    }

    uint32_t *dst = (uint32_t *)bits_main;
    float cx = (float)surf_w * 0.5f;
    float cy = (float)surf_h * 0.5f;
    float hw = (float)box_w * 0.5f;
    float hh = (float)box_h * 0.5f;
    float rad = 14.0f * scale;
    if (rad > hh) rad = hh;
    float sh_off_y = 2.0f * scale;
    float sh_sigma = 4.6f * scale;

    for (int y = 0; y < surf_h; y++) {
        for (int x = 0; x < surf_w; x++) {
            float px = (float)x + 0.5f;
            float py = (float)y + 0.5f;

            float sd_sh = pill_sdf_round_box(px, py, cx, cy + sh_off_y, hw, hh, rad);
            float sh_a = 0.0f;
            if (sd_sh > -2.0f) {
                float t = sd_sh / sh_sigma;
                if (t < 0.0f) t = 0.0f;
                sh_a = 0.36f * expf(-t * t * 1.45f);
            }

            float sd = pill_sdf_round_box(px, py, cx, cy, hw, hh, rad);
            float fill_cov = pill_clamp01(0.5f - sd);
            float border_cov = pill_clamp01(1.0f - fabsf(sd + 0.5f * scale) / (0.9f * scale));

            float bg_a = 0.88f * fill_cov;
            float r = (16.0f / 255.0f) * bg_a;
            float g = (18.0f / 255.0f) * bg_a;
            float b = (24.0f / 255.0f) * bg_a;
            float a = bg_a;

            if (sh_a > 0.0f && a < 1.0f) {
                float rem = 1.0f - a;
                a += sh_a * rem;
            }
            if (border_cov > 0.0f && fill_cov > 0.0f) {
                float ba = 0.16f * border_cov * fill_cov;
                r = r * (1.0f - ba) + ba;
                g = g * (1.0f - ba) + ba;
                b = b * (1.0f - ba) + ba;
                a = a + ba * (1.0f - a);
            }

            uint32_t ir = (uint32_t)(pill_clamp01(r) * 255.0f + 0.5f);
            uint32_t ig = (uint32_t)(pill_clamp01(g) * 255.0f + 0.5f);
            uint32_t ib = (uint32_t)(pill_clamp01(b) * 255.0f + 0.5f);
            uint32_t ia = (uint32_t)(pill_clamp01(a) * 255.0f + 0.5f);
            dst[y * surf_w + x] = (ia << 24) | (ir << 16) | (ig << 8) | ib;
        }
    }

    memset(bits_text, 0, (size_t)surf_w * (size_t)surf_h * 4u);
    HGDIOBJ old_tbmp = SelectObject(mem_dc, hbm_text);
    SetBkMode(mem_dc, TRANSPARENT);
    SetTextColor(mem_dc, RGB(255, 255, 255));
    RECT tr;
    tr.left = sh_pad + pad_x;
    tr.top = sh_pad + pad_y;
    tr.right = sh_pad + box_w - pad_x;
    tr.bottom = sh_pad + box_h - pad_y;
    if (display[0] != L'\0') {
        DrawTextW(mem_dc, display, -1, &tr, fmt_flags);
    }
    SelectObject(mem_dc, old_tbmp);
    if (old_font) SelectObject(mem_dc, old_font);

    const uint32_t *tp = (const uint32_t *)bits_text;
    for (int i = 0; i < surf_w * surf_h; i++) {
        uint32_t c = tp[i];
        uint32_t rr = (c >> 16) & 0xFFu;
        uint32_t gg = (c >> 8) & 0xFFu;
        uint32_t bb = c & 0xFFu;
        uint32_t ta = rr;
        if (gg > ta) ta = gg;
        if (bb > ta) ta = bb;
        if (ta == 0) continue;

        float fa = (float)ta / 255.0f;
        uint32_t dc = dst[i];
        float da = (float)((dc >> 24) & 0xFFu) / 255.0f;
        float dr = (float)((dc >> 16) & 0xFFu) / 255.0f;
        float dg = (float)((dc >> 8) & 0xFFu) / 255.0f;
        float db = (float)(dc & 0xFFu) / 255.0f;

        float oa = fa + da * (1.0f - fa);
        float or_ = (244.0f / 255.0f) * fa + dr * (1.0f - fa);
        float og_ = (246.0f / 255.0f) * fa + dg * (1.0f - fa);
        float ob_ = (250.0f / 255.0f) * fa + db * (1.0f - fa);

        uint32_t ir = (uint32_t)(pill_clamp01(or_) * 255.0f + 0.5f);
        uint32_t ig = (uint32_t)(pill_clamp01(og_) * 255.0f + 0.5f);
        uint32_t ib = (uint32_t)(pill_clamp01(ob_) * 255.0f + 0.5f);
        uint32_t ia = (uint32_t)(pill_clamp01(oa) * 255.0f + 0.5f);
        dst[i] = (ia << 24) | (ir << 16) | (ig << 8) | ib;
    }

    POINT cursor = { 0, 0 };
    if (!GetCursorPos(&cursor)) {
        cursor.x = 0;
        cursor.y = 0;
    }
    HMONITOR mon = MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi;
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    RECT wa;
    if (GetMonitorInfoW(mon, &mi)) {
        wa = mi.rcWork;
    } else {
        wa.left = 0;
        wa.top = 0;
        wa.right = GetSystemMetrics(SM_CXSCREEN);
        wa.bottom = GetSystemMetrics(SM_CYSCREEN);
    }

    int bottom_margin = MulDiv(52, dpi, 96);
    POINT pt_dst;
    pt_dst.x = wa.left + ((wa.right - wa.left) - surf_w) / 2;
    pt_dst.y = wa.bottom - box_h - sh_pad - bottom_margin;

    SIZE sz = { surf_w, surf_h };
    POINT pt_src = { 0, 0 };
    BLENDFUNCTION bf;
    bf.BlendOp = AC_SRC_OVER;
    bf.BlendFlags = 0;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;

    HGDIOBJ old_bmp = SelectObject(mem_dc, hbm_main);
    UpdateLayeredWindow(d->caption_hwnd, screen_dc, &pt_dst, &sz, mem_dc, &pt_src, 0, &bf, ULW_ALPHA);
    SelectObject(mem_dc, old_bmp);

    SetWindowPos(d->caption_hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

    DeleteObject(hbm_text);
    DeleteObject(hbm_main);
    DeleteDC(mem_dc);
    ReleaseDC(NULL, screen_dc);
}

static void create_caption_window(tirava_dictation_t *d, HINSTANCE hinst) {
    int dpi = d->pill_dpi > 0 ? d->pill_dpi : 96;
    d->caption_font = CreateFontW(-MulDiv(16, dpi, 96), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    DWORD ex_style = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED;
    d->caption_hwnd = CreateWindowExW(ex_style, kCaptionClass, L"", WS_POPUP,
                                      0, 0, MulDiv(320, dpi, 96), MulDiv(56, dpi, 96),
                                      NULL, NULL, hinst, d);
}

/* ------------------------------------------------------------------------ */
/* Dedicated message-only hotkey & overlay thread                           */
/* ------------------------------------------------------------------------ */

static void *volatile g_mouse_hook_owner = NULL;

static bool is_mouse_hotkey_vk(uint32_t vk) {
    return vk == VK_MBUTTON || vk == VK_XBUTTON1 || vk == VK_XBUTTON2;
}

static uint32_t get_current_mods(void) {
    uint32_t mods = 0;
    if (GetAsyncKeyState(VK_CONTROL) & 0x8000) mods |= TIRAVA_MOD_CONTROL;
    if (GetAsyncKeyState(VK_MENU) & 0x8000)    mods |= TIRAVA_MOD_ALT;
    if (GetAsyncKeyState(VK_SHIFT) & 0x8000)   mods |= TIRAVA_MOD_SHIFT;
    if ((GetAsyncKeyState(VK_LWIN) & 0x8000) || (GetAsyncKeyState(VK_RWIN) & 0x8000)) mods |= TIRAVA_MOD_WIN;
    return mods;
}

static bool any_slot_uses_mouse(const tirava_dictation_t *d) {
    for (int i = 0; i < TIRAVA_HOTKEY_SLOTS; i++) {
        if (d->slots[i].enabled && is_mouse_hotkey_vk(d->slots[i].vk)) {
            return true;
        }
    }
    return false;
}

static void uninstall_mouse_hook(tirava_dictation_t *d) {
    if (!d) return;
    if (d->mouse_hook) {
        UnhookWindowsHookEx(d->mouse_hook);
        d->mouse_hook = NULL;
    }
    InterlockedCompareExchangePointer((PVOID volatile *)&g_mouse_hook_owner, NULL, d);
    d->swallow_x1_slot = -1;
    d->swallow_x2_slot = -1;
    d->swallow_mid_slot = -1;
}

static LRESULT CALLBACK mouse_ll_proc(int nCode, WPARAM wp, LPARAM lp) {
    tirava_dictation_t *d = (tirava_dictation_t *)InterlockedCompareExchangePointer((PVOID volatile *)&g_mouse_hook_owner, NULL, NULL);
    if (nCode == HC_ACTION && d && lp) {
        const MSLLHOOKSTRUCT *ms = (const MSLLHOOKSTRUCT *)lp;
        if ((ms->flags & LLMHF_INJECTED) == 0) {
            uint32_t btn_vk = 0;
            bool is_down = false;
            int *swallow_slot = NULL;

            if (wp == WM_XBUTTONDOWN || wp == WM_XBUTTONUP) {
                WORD xbtn = HIWORD(ms->mouseData);
                if (xbtn == XBUTTON1) {
                    btn_vk = VK_XBUTTON1;
                    swallow_slot = &d->swallow_x1_slot;
                } else if (xbtn == XBUTTON2) {
                    btn_vk = VK_XBUTTON2;
                    swallow_slot = &d->swallow_x2_slot;
                }
                is_down = (wp == WM_XBUTTONDOWN);
            } else if (wp == WM_MBUTTONDOWN || wp == WM_MBUTTONUP) {
                btn_vk = VK_MBUTTON;
                swallow_slot = &d->swallow_mid_slot;
                is_down = (wp == WM_MBUTTONDOWN);
            }

            if (btn_vk != 0 && swallow_slot) {
                if (!is_down) {
                    if (*swallow_slot >= 0) {
                        int s = *swallow_slot;
                        *swallow_slot = -1;
                        HWND hwnd = (HWND)InterlockedCompareExchangePointer((PVOID volatile *)&d->msg_hwnd, NULL, NULL);
                        if (hwnd) {
                            PostMessageW(hwnd, WM_DICT_MOUSE_HOTKEY, (WPARAM)s, (LPARAM)1);
                        }
                        return 1;
                    }
                } else if (!d->suspended) {
                    uint32_t cur_mods = get_current_mods();
                    for (int s = 0; s < TIRAVA_HOTKEY_SLOTS; s++) {
                        if (d->slots[s].enabled && d->slots[s].vk == btn_vk) {
                            uint32_t want_mods = d->slots[s].mods & (TIRAVA_MOD_ALT | TIRAVA_MOD_CONTROL | TIRAVA_MOD_SHIFT | TIRAVA_MOD_WIN);
                            if (cur_mods == want_mods) {
                                *swallow_slot = s;
                                HWND hwnd = (HWND)InterlockedCompareExchangePointer((PVOID volatile *)&d->msg_hwnd, NULL, NULL);
                                if (hwnd) {
                                    PostMessageW(hwnd, WM_DICT_MOUSE_HOTKEY, (WPARAM)s, (LPARAM)0);
                                }
                                return 1;
                            }
                        }
                    }
                }
            }
        }
    }
    return CallNextHookEx(NULL, nCode, wp, lp);
}

static void sync_mouse_hook_on_thread(tirava_dictation_t *d) {
    if (!any_slot_uses_mouse(d)) {
        uninstall_mouse_hook(d);
        return;
    }
    if (!d->mouse_hook) {
        if (InterlockedCompareExchangePointer((PVOID volatile *)&g_mouse_hook_owner, d, NULL) != NULL) {
            return;
        }
        d->mouse_hook = SetWindowsHookExW(WH_MOUSE_LL, mouse_ll_proc, GetModuleHandleW(NULL), 0);
        if (!d->mouse_hook) {
            InterlockedCompareExchangePointer((PVOID volatile *)&g_mouse_hook_owner, NULL, d);
        }
    }
}

static void reregister_slot_silent(tirava_dictation_t *d, int s) {
    UnregisterHotKey(d->msg_hwnd, HOTKEY_ID_BASE + s);
    InterlockedExchange(&d->slot_registered[s], 0);
    if (!d->slots[s].enabled || d->slots[s].vk == 0) return;
    if (is_mouse_hotkey_vk(d->slots[s].vk)) {
        InterlockedExchange(&d->slot_registered[s], d->mouse_hook ? 1 : 0);
    } else {
        UINT win_mods = (UINT)(d->slots[s].mods & (TIRAVA_MOD_ALT | TIRAVA_MOD_CONTROL | TIRAVA_MOD_SHIFT | TIRAVA_MOD_WIN)) | MOD_NOREPEAT;
        if (RegisterHotKey(d->msg_hwnd, HOTKEY_ID_BASE + s, win_mods, (UINT)d->slots[s].vk)) {
            InterlockedExchange(&d->slot_registered[s], 1);
        }
    }
}

static void apply_hotkey_on_thread(tirava_dictation_t *d, set_hk_req_t *req) {
    int slot = req->slot;
    if (slot < 0 || slot >= TIRAVA_HOTKEY_SLOTS) {
        req->ok = false;
        snprintf(req->err, sizeof req->err, "Invalid shortcut slot.");
        return;
    }

    int hk_id = HOTKEY_ID_BASE + slot;
    UnregisterHotKey(d->msg_hwnd, hk_id);
    InterlockedExchange(&d->slot_registered[slot], 0);
    if (d->swallow_x1_slot == slot) d->swallow_x1_slot = -1;
    if (d->swallow_x2_slot == slot) d->swallow_x2_slot = -1;
    if (d->swallow_mid_slot == slot) d->swallow_mid_slot = -1;
    req->err[0] = '\0';
    d->slots[slot] = req->hk;
    bool was_suspended = d->suspended;
    d->suspended = false;

    sync_mouse_hook_on_thread(d);

    if (!req->hk.enabled || req->hk.vk == 0) {
        req->ok = true;
    } else if (is_mouse_hotkey_vk(req->hk.vk)) {
        if (d->mouse_hook) {
            InterlockedExchange(&d->slot_registered[slot], 1);
            req->ok = true;
        } else {
            DWORD code = GetLastError();
            req->ok = false;
            snprintf(req->err, sizeof req->err, "Mouse hook failed (error %lu).", (unsigned long)code);
        }
    } else {
        UINT win_mods = (UINT)(req->hk.mods & (TIRAVA_MOD_ALT | TIRAVA_MOD_CONTROL | TIRAVA_MOD_SHIFT | TIRAVA_MOD_WIN)) | MOD_NOREPEAT;
        if (RegisterHotKey(d->msg_hwnd, hk_id, win_mods, (UINT)req->hk.vk)) {
            InterlockedExchange(&d->slot_registered[slot], 1);
            req->ok = true;
        } else {
            DWORD code = GetLastError();
            req->ok = false;
            if (code == ERROR_HOTKEY_ALREADY_REGISTERED) {
                snprintf(req->err, sizeof req->err, "Shortcut is already used by another app.");
            } else {
                snprintf(req->err, sizeof req->err, "RegisterHotKey failed (error %lu).", (unsigned long)code);
            }
        }
    }

    if (was_suspended) {
        for (int s = 0; s < TIRAVA_HOTKEY_SLOTS; s++) {
            if (s != slot) {
                reregister_slot_silent(d, s);
            }
        }
    }
}

static void suspend_hotkey_on_thread(tirava_dictation_t *d, bool suspend) {
    if (!d || !d->msg_hwnd) return;
    d->suspended = suspend;
    if (suspend) {
        d->swallow_x1_slot = -1;
        d->swallow_x2_slot = -1;
        d->swallow_mid_slot = -1;
        for (int s = 0; s < TIRAVA_HOTKEY_SLOTS; s++) {
            UnregisterHotKey(d->msg_hwnd, HOTKEY_ID_BASE + s);
            InterlockedExchange(&d->slot_registered[s], 0);
        }
    } else {
        sync_mouse_hook_on_thread(d);
        for (int s = 0; s < TIRAVA_HOTKEY_SLOTS; s++) {
            reregister_slot_silent(d, s);
        }
    }
}

static void cleanup_dictation_thread_resources(tirava_dictation_t *d) {
    if (!d) return;
    HWND hwnd = (HWND)InterlockedExchangePointer((PVOID volatile *)&d->msg_hwnd, NULL);
    if (hwnd) {
        for (int s = 0; s < TIRAVA_HOTKEY_SLOTS; s++) {
            UnregisterHotKey(hwnd, HOTKEY_ID_BASE + s);
            InterlockedExchange(&d->slot_registered[s], 0);
        }
    } else {
        for (int s = 0; s < TIRAVA_HOTKEY_SLOTS; s++) {
            InterlockedExchange(&d->slot_registered[s], 0);
        }
    }
    uninstall_mouse_hook(d);
    if (d->pill_hwnd) {
        DestroyWindow(d->pill_hwnd);
        d->pill_hwnd = NULL;
    }
    if (d->pill_font) {
        DeleteObject(d->pill_font);
        d->pill_font = NULL;
    }
    if (d->caption_hwnd) {
        DestroyWindow(d->caption_hwnd);
        d->caption_hwnd = NULL;
    }
    if (d->caption_font) {
        DeleteObject(d->caption_font);
        d->caption_font = NULL;
    }
    if (hwnd && IsWindow(hwnd)) {
        DestroyWindow(hwnd);
    }
}

static void sync_overlay_on_thread(tirava_dictation_t *d) {
    if (!d || !d->pill_hwnd) return;
    bool vis = false;
    EnterCriticalSection(&d->ov_lock);
    d->ov_pending = false;
    vis = d->ov_visible;
    LeaveCriticalSection(&d->ov_lock);

    if (vis) {
        render_and_present_pill(d);
        ShowWindow(d->pill_hwnd, SW_SHOWNOACTIVATE);
    } else {
        ShowWindow(d->pill_hwnd, SW_HIDE);
    }
}

static void sync_caption_on_thread(tirava_dictation_t *d) {
    if (!d || !d->caption_hwnd) return;
    bool vis = false;
    EnterCriticalSection(&d->ov_lock);
    d->cap_pending = false;
    vis = d->cap_visible;
    LeaveCriticalSection(&d->ov_lock);

    if (vis) {
        render_and_present_caption_bar(d);
        ShowWindow(d->caption_hwnd, SW_SHOWNOACTIVATE);
    } else {
        ShowWindow(d->caption_hwnd, SW_HIDE);
    }
}

static LRESULT CALLBACK msg_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    tirava_dictation_t *d = (tirava_dictation_t *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_NCCREATE: {
            CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
            return TRUE;
        }
        case WM_HOTKEY:
            if (d && !d->suspended && d->on_hotkey && wp >= HOTKEY_ID_BASE && wp < HOTKEY_ID_BASE + TIRAVA_HOTKEY_SLOTS) {
                d->on_hotkey((int)(wp - HOTKEY_ID_BASE), false, d->user);
            }
            return 0;
        case WM_DICT_MOUSE_HOTKEY:
            if (d && d->on_hotkey && (lp != 0 || !d->suspended)) {
                d->on_hotkey((int)wp, lp != 0, d->user);
            }
            return 0;
        case WM_DICT_SET_HOTKEY:
            if (d && lp) {
                apply_hotkey_on_thread(d, (set_hk_req_t *)lp);
            }
            return 0;
        case WM_DICT_SUSPEND:
            suspend_hotkey_on_thread(d, wp != 0);
            return 0;
        case WM_DICT_OVERLAY:
            sync_overlay_on_thread(d);
            return 0;
        case WM_DICT_SYNC_CAPTION:
            sync_caption_on_thread(d);
            return 0;
        case WM_DICT_QUIT:
            cleanup_dictation_thread_resources(d);
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

static DWORD WINAPI dictation_thread_proc(LPVOID param) {
    tirava_dictation_t *d = (tirava_dictation_t *)param;
    HINSTANCE hinst = GetModuleHandleW(NULL);

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = msg_wnd_proc;
    wc.hInstance = hinst;
    wc.lpszClassName = kHotkeyClass;
    RegisterClassExW(&wc);

    WNDCLASSEXW pc;
    memset(&pc, 0, sizeof pc);
    pc.cbSize = sizeof pc;
    pc.lpfnWndProc = pill_wnd_proc;
    pc.hInstance = hinst;
    pc.lpszClassName = kPillClass;
    pc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    RegisterClassExW(&pc);

    WNDCLASSEXW cc;
    memset(&cc, 0, sizeof cc);
    cc.cbSize = sizeof cc;
    cc.lpfnWndProc = pill_wnd_proc;
    cc.hInstance = hinst;
    cc.lpszClassName = kCaptionClass;
    cc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    RegisterClassExW(&cc);

    HWND msg_hwnd = CreateWindowExW(0, kHotkeyClass, L"", 0, 0, 0, 0, 0,
                                    HWND_MESSAGE, NULL, hinst, d);
    InterlockedExchangePointer((PVOID volatile *)&d->msg_hwnd, msg_hwnd);
    if (!msg_hwnd) {
        if (d->ready_ev) {
            SetEvent(d->ready_ev);
        }
        return 1;
    }

    create_pill_window(d, hinst);
    create_caption_window(d, hinst);

    if (d->ready_ev) {
        SetEvent(d->ready_ev);
    }

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    cleanup_dictation_thread_resources(d);
    return 0;
}

tirava_dictation_t *tirava_dictation_create(void (*on_hotkey)(int slot, bool is_release, void *user), void *user) {
    tirava_dictation_t *d = (tirava_dictation_t *)calloc(1, sizeof(tirava_dictation_t));
    if (!d) return NULL;

    d->on_hotkey = on_hotkey;
    d->user = user;
    d->swallow_x1_slot = -1;
    d->swallow_x2_slot = -1;
    d->swallow_mid_slot = -1;
    InitializeCriticalSection(&d->ov_lock);

    d->ready_ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!d->ready_ev) {
        DeleteCriticalSection(&d->ov_lock);
        free(d);
        return NULL;
    }

    d->thread = CreateThread(NULL, 0, dictation_thread_proc, d, 0, &d->thread_id);
    if (!d->thread) {
        CloseHandle(d->ready_ev);
        DeleteCriticalSection(&d->ov_lock);
        free(d);
        return NULL;
    }

    HANDLE waits[2] = { d->ready_ev, d->thread };
    WaitForMultipleObjects(2, waits, FALSE, INFINITE);
    CloseHandle(d->ready_ev);
    d->ready_ev = NULL;

    HWND msg_hwnd = (HWND)InterlockedCompareExchangePointer((PVOID volatile *)&d->msg_hwnd, NULL, NULL);
    if (!msg_hwnd) {
        WaitForSingleObject(d->thread, INFINITE);
        CloseHandle(d->thread);
        DeleteCriticalSection(&d->ov_lock);
        free(d);
        return NULL;
    }

    return d;
}

void tirava_dictation_destroy(tirava_dictation_t *d) {
    if (!d) return;
    if (GetCurrentThreadId() == d->thread_id) return;

    PlaySoundW(NULL, NULL, 0);

    HWND hwnd = (HWND)InterlockedExchangePointer((PVOID volatile *)&d->msg_hwnd, NULL);
    if (!hwnd || !PostMessageW(hwnd, WM_DICT_QUIT, 0, 0)) {
        if (d->thread_id != 0) {
            PostThreadMessageW(d->thread_id, WM_QUIT, 0, 0);
        }
    }
    if (d->thread) {
        WaitForSingleObject(d->thread, INFINITE);
        CloseHandle(d->thread);
        d->thread = NULL;
    }
    DeleteCriticalSection(&d->ov_lock);
    free(d);
}

bool tirava_dictation_set_hotkey_slot(tirava_dictation_t *d, int slot, const tirava_hotkey_t *hk, char *err, size_t err_len) {
    if (err && err_len > 0) err[0] = '\0';
    if (!d || !d->msg_hwnd || !hk || slot < 0 || slot >= TIRAVA_HOTKEY_SLOTS) {
        if (err && err_len > 0) snprintf(err, err_len, "Dictation service is not initialized.");
        return false;
    }
    set_hk_req_t req;
    memset(&req, 0, sizeof req);
    req.slot = slot;
    req.hk = *hk;
    SendMessageW(d->msg_hwnd, WM_DICT_SET_HOTKEY, 0, (LPARAM)&req);
    if (!req.ok && err && err_len > 0) {
        snprintf(err, err_len, "%s", req.err);
    }
    return req.ok;
}

bool tirava_dictation_set_hotkey(tirava_dictation_t *d, const tirava_hotkey_t *hk, char *err, size_t err_len) {
    return tirava_dictation_set_hotkey_slot(d, 0, hk, err, err_len);
}

void tirava_dictation_suspend_hotkey(tirava_dictation_t *d, bool suspend) {
    if (!d || !d->msg_hwnd) return;
    SendMessageW(d->msg_hwnd, WM_DICT_SUSPEND, suspend ? 1u : 0u, 0);
}

bool tirava_dictation_is_slot_registered(const tirava_dictation_t *d, int slot) {
    if (!d || slot < 0 || slot >= TIRAVA_HOTKEY_SLOTS) return false;
    return InterlockedCompareExchange((volatile LONG *)&d->slot_registered[slot], 0, 0) != 0;
}

bool tirava_dictation_is_registered(const tirava_dictation_t *d) {
    return tirava_dictation_is_slot_registered(d, 0);
}

void tirava_dictation_set_overlay(tirava_dictation_t *d, bool visible, const char *utf8_label,
                               bool active_red, float audio_level) {
    if (!d) return;
    HWND hwnd = (HWND)InterlockedCompareExchangePointer((PVOID volatile *)&d->msg_hwnd, NULL, NULL);
    if (!hwnd) return;
    bool need_post = false;
    EnterCriticalSection(&d->ov_lock);
    d->ov_visible = visible;
    d->ov_active_red = active_red;
    d->ov_level = pill_clamp01(audio_level);
    if (utf8_label && utf8_label[0]) {
        utf8_to_wide_buf(utf8_label, d->ov_text, 128);
    } else {
        d->ov_text[0] = L'\0';
    }
    if (!d->ov_pending) {
        d->ov_pending = true;
        need_post = true;
    }
    LeaveCriticalSection(&d->ov_lock);
    if (need_post && !PostMessageW(hwnd, WM_DICT_OVERLAY, 0, 0)) {
        EnterCriticalSection(&d->ov_lock);
        d->ov_pending = false;
        LeaveCriticalSection(&d->ov_lock);
    }
}

void tirava_dictation_set_pill_position(tirava_dictation_t *d, tirava_pill_pos_t pos) {
    if (!d) return;
    HWND hwnd = (HWND)InterlockedCompareExchangePointer((PVOID volatile *)&d->msg_hwnd, NULL, NULL);
    bool need_post = false;
    EnterCriticalSection(&d->ov_lock);
    d->ov_pill_pos = pos;
    if (d->ov_visible && hwnd && !d->ov_pending) {
        d->ov_pending = true;
        need_post = true;
    }
    LeaveCriticalSection(&d->ov_lock);
    if (need_post && !PostMessageW(hwnd, WM_DICT_OVERLAY, 0, 0)) {
        EnterCriticalSection(&d->ov_lock);
        d->ov_pending = false;
        LeaveCriticalSection(&d->ov_lock);
    }
}

void tirava_dictation_set_caption_bar(tirava_dictation_t *d, bool visible, const char *utf8_text) {
    if (!d) return;
    HWND hwnd = (HWND)InterlockedCompareExchangePointer((PVOID volatile *)&d->msg_hwnd, NULL, NULL);
    if (!hwnd) return;
    bool need_post = false;
    EnterCriticalSection(&d->ov_lock);
    d->cap_visible = visible;
    if (utf8_text && utf8_text[0]) {
        utf8_to_wide_buf(utf8_text, d->cap_text, 512);
    } else {
        d->cap_text[0] = L'\0';
    }
    if (!d->cap_pending) {
        d->cap_pending = true;
        need_post = true;
    }
    LeaveCriticalSection(&d->ov_lock);
    if (need_post && !PostMessageW(hwnd, WM_DICT_SYNC_CAPTION, 0, 0)) {
        EnterCriticalSection(&d->ov_lock);
        d->cap_pending = false;
        LeaveCriticalSection(&d->ov_lock);
    }
}

/* ------------------------------------------------------------------------ */
/* Soft synthesized audio chimes (in-memory PCM WAV, zero external files)   */
/* ------------------------------------------------------------------------ */

#define CHIME_RATE 44100u
#define CHIME_SAMPLES 8600u
#define CHIME_WAV_BYTES (44u + CHIME_SAMPLES * 2u)

static unsigned char g_chime_start_wav[CHIME_WAV_BYTES];
static unsigned char g_chime_stop_wav[CHIME_WAV_BYTES];
static INIT_ONCE g_chimes_once = INIT_ONCE_STATIC_INIT;

static void write_u16_le(unsigned char *p, uint16_t v) {
    p[0] = (unsigned char)(v & 0xFFu);
    p[1] = (unsigned char)((v >> 8) & 0xFFu);
}

static void write_u32_le(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v & 0xFFu);
    p[1] = (unsigned char)((v >> 8) & 0xFFu);
    p[2] = (unsigned char)((v >> 16) & 0xFFu);
    p[3] = (unsigned char)((v >> 24) & 0xFFu);
}

static void synth_chime_wav(unsigned char *out, double f1, double f2) {
    uint32_t data_bytes = CHIME_SAMPLES * 2u;
    memcpy(out + 0, "RIFF", 4);
    write_u32_le(out + 4, 36u + data_bytes);
    memcpy(out + 8, "WAVEfmt ", 8);
    write_u32_le(out + 16, 16u);
    write_u16_le(out + 20, 1u);
    write_u16_le(out + 22, 1u);
    write_u32_le(out + 24, CHIME_RATE);
    write_u32_le(out + 28, CHIME_RATE * 2u);
    write_u16_le(out + 32, 2u);
    write_u16_le(out + 34, 16u);
    memcpy(out + 36, "data", 4);
    write_u32_le(out + 40, data_bytes);

    const double two_pi = 6.283185307179586;
    const double n1_end = 0.095;
    const double n2_start = 0.068;
    const double n2_end = 0.195;
    const double fade_in = 0.007;

    for (uint32_t i = 0; i < CHIME_SAMPLES; i++) {
        double t = (double)i / (double)CHIME_RATE;
        double sample = 0.0;

        if (t < n1_end) {
            double env = 1.0;
            if (t < fade_in) env = 0.5 - 0.5 * cos(3.141592653589793 * t / fade_in);
            env *= exp(-t * 28.0);
            sample += env * (sin(two_pi * f1 * t) + 0.12 * sin(two_pi * f1 * 2.0 * t));
        }
        if (t >= n2_start && t < n2_end) {
            double lt = t - n2_start;
            double env = 1.0;
            if (lt < fade_in) env = 0.5 - 0.5 * cos(3.141592653589793 * lt / fade_in);
            env *= exp(-lt * 22.0);
            sample += env * (sin(two_pi * f2 * lt) + 0.12 * sin(two_pi * f2 * 2.0 * lt));
        }

        double v = sample * 0.24 * 32767.0;
        if (v > 32767.0) v = 32767.0;
        if (v < -32768.0) v = -32768.0;
        write_u16_le(out + 44u + i * 2u, (uint16_t)(int16_t)v);
    }
}

static BOOL CALLBACK init_chimes_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    synth_chime_wav(g_chime_start_wav, 587.33, 880.00); /* Warm D5 -> A5 */
    synth_chime_wav(g_chime_stop_wav,  783.99, 523.25); /* Soft G5 -> C5 */
    return TRUE;
}

static void ensure_chimes_init(void) {
    InitOnceExecuteOnce(&g_chimes_once, init_chimes_cb, NULL, NULL);
}

void tirava_dictation_play_cue(bool start) {
    ensure_chimes_init();
    const unsigned char *wav = start ? g_chime_start_wav : g_chime_stop_wav;
    PlaySoundW((LPCWSTR)wav, NULL, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}

/* ------------------------------------------------------------------------ */
/* Text injection into active Windows application                           */
/* ------------------------------------------------------------------------ */

static void wait_for_modifiers_released(void) {
    const int mods[] = { VK_CONTROL, VK_MENU, VK_SHIFT, VK_LWIN, VK_RWIN };
    for (int attempt = 0; attempt < 18; attempt++) {
        bool any_down = false;
        for (size_t i = 0; i < sizeof(mods) / sizeof(mods[0]); i++) {
            if (GetAsyncKeyState(mods[i]) & 0x8000) {
                any_down = true;
                break;
            }
        }
        if (!any_down) return;
        Sleep(10);
    }
}

static bool send_unicode_text(const wchar_t *wtext, int char_count) {
    INPUT inputs[128];
    int n = 0;

    for (int i = 0; i < char_count; i++) {
        wchar_t ch = wtext[i];
        if (ch == L'\r') continue;

        if (ch == L'\n') {
            memset(&inputs[n], 0, sizeof(INPUT) * 2);
            inputs[n].type = INPUT_KEYBOARD;
            inputs[n].ki.wVk = VK_RETURN;
            n++;
            inputs[n].type = INPUT_KEYBOARD;
            inputs[n].ki.wVk = VK_RETURN;
            inputs[n].ki.dwFlags = KEYEVENTF_KEYUP;
            n++;
        } else {
            memset(&inputs[n], 0, sizeof(INPUT) * 2);
            inputs[n].type = INPUT_KEYBOARD;
            inputs[n].ki.wScan = (WORD)ch;
            inputs[n].ki.dwFlags = KEYEVENTF_UNICODE;
            n++;
            inputs[n].type = INPUT_KEYBOARD;
            inputs[n].ki.wScan = (WORD)ch;
            inputs[n].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
            n++;
        }

        bool is_high_surr = (ch >= 0xD800u && ch <= 0xDBFFu && i + 1 < char_count);
        if (n >= 126 && !is_high_surr) {
            if (SendInput((UINT)n, inputs, sizeof(INPUT)) != (UINT)n) {
                return false;
            }
            n = 0;
            Sleep(1);
        }
    }

    if (n > 0) {
        if (SendInput((UINT)n, inputs, sizeof(INPUT)) != (UINT)n) {
            return false;
        }
    }
    return true;
}

static bool open_clipboard_retry(void) {
    for (int attempt = 0; attempt < 6; attempt++) {
        if (OpenClipboard(NULL)) return true;
        Sleep(8);
    }
    return false;
}

static bool send_clipboard_paste(const wchar_t *wtext, int char_count) {
    wchar_t *saved_text = NULL;
    bool had_saved = false;

    if (!open_clipboard_retry()) {
        return false;
    }

    HANDLE prev = GetClipboardData(CF_UNICODETEXT);
    if (prev) {
        SIZE_T sz = GlobalSize(prev);
        size_t max_w = sz / sizeof(wchar_t);
        const wchar_t *p = (const wchar_t *)GlobalLock(prev);
        if (p) {
            size_t len = 0;
            while (len < max_w && p[len] != L'\0') len++;
            saved_text = (wchar_t *)malloc((len + 1) * sizeof(wchar_t));
            if (saved_text) {
                if (len > 0) memcpy(saved_text, p, len * sizeof(wchar_t));
                saved_text[len] = L'\0';
                had_saved = true;
            }
            GlobalUnlock(prev);
        }
    }

    size_t bytes = (size_t)(char_count + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) {
        CloseClipboard();
        free(saved_text);
        return false;
    }
    wchar_t *dst = (wchar_t *)GlobalLock(mem);
    if (!dst) {
        GlobalFree(mem);
        CloseClipboard();
        free(saved_text);
        return false;
    }
    memcpy(dst, wtext, (size_t)char_count * sizeof(wchar_t));
    dst[char_count] = L'\0';
    GlobalUnlock(mem);

    if (!EmptyClipboard() || !SetClipboardData(CF_UNICODETEXT, mem)) {
        GlobalFree(mem);
        CloseClipboard();
        free(saved_text);
        return false;
    }
    CloseClipboard();

    INPUT inputs[4];
    memset(inputs, 0, sizeof inputs);
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = VK_CONTROL;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = 'V';
    inputs[2].type = INPUT_KEYBOARD;
    inputs[2].ki.wVk = 'V';
    inputs[2].ki.dwFlags = KEYEVENTF_KEYUP;
    inputs[3].type = INPUT_KEYBOARD;
    inputs[3].ki.wVk = VK_CONTROL;
    inputs[3].ki.dwFlags = KEYEVENTF_KEYUP;
    UINT sent = SendInput(4, inputs, sizeof(INPUT));

    Sleep(90);

    if (had_saved && saved_text) {
        if (open_clipboard_retry()) {
            size_t sbytes = (wcslen(saved_text) + 1) * sizeof(wchar_t);
            HGLOBAL smem = GlobalAlloc(GMEM_MOVEABLE, sbytes);
            if (smem) {
                wchar_t *sdst = (wchar_t *)GlobalLock(smem);
                if (sdst) {
                    memcpy(sdst, saved_text, sbytes);
                    GlobalUnlock(smem);
                    if (!EmptyClipboard() || !SetClipboardData(CF_UNICODETEXT, smem)) {
                        GlobalFree(smem);
                    }
                } else {
                    GlobalFree(smem);
                }
            }
            CloseClipboard();
        }
    }
    free(saved_text);
    return (sent == 4u);
}

static void send_backspaces(size_t count) {
    INPUT inputs[128];
    while (count > 0) {
        size_t batch = (count > 64) ? 64 : count;
        int n = 0;
        for (size_t i = 0; i < batch; i++) {
            memset(&inputs[n], 0, sizeof(INPUT) * 2);
            inputs[n].type = INPUT_KEYBOARD;
            inputs[n].ki.wVk = VK_BACK;
            n++;
            inputs[n].type = INPUT_KEYBOARD;
            inputs[n].ki.wVk = VK_BACK;
            inputs[n].ki.dwFlags = KEYEVENTF_KEYUP;
            n++;
        }
        SendInput((UINT)n, inputs, sizeof(INPUT));
        count -= batch;
        if (count > 0) {
            Sleep(1);
        }
    }
}

bool tirava_dictation_apply_delta(size_t backspaces, const char *utf8_suffix, tirava_type_mode_t mode) {
    bool has_suffix = (utf8_suffix != NULL && utf8_suffix[0] != '\0');
    if (backspaces == 0 && !has_suffix) {
        return true;
    }

    wait_for_modifiers_released();

    if (backspaces > 0) {
        send_backspaces(backspaces);
    }

    if (!has_suffix) {
        return true;
    }

    int char_count = 0;
    wchar_t *wtext = utf8_to_wide_alloc(utf8_suffix, &char_count);
    if (!wtext || char_count <= 0) {
        free(wtext);
        return false;
    }

    bool ok = false;
    if (mode == TIRAVA_TYPE_CLIPBOARD_PASTE) {
        ok = send_clipboard_paste(wtext, char_count);
    } else {
        ok = send_unicode_text(wtext, char_count);
    }

    free(wtext);
    return ok;
}

bool tirava_dictation_type_text(const char *utf8_text, tirava_type_mode_t mode) {
    if (!utf8_text || utf8_text[0] == '\0') return false;

    int char_count = 0;
    wchar_t *wtext = utf8_to_wide_alloc(utf8_text, &char_count);
    if (!wtext || char_count <= 0) {
        free(wtext);
        return false;
    }

    wait_for_modifiers_released();

    bool ok = false;
    if (mode == TIRAVA_TYPE_CLIPBOARD_PASTE) {
        ok = send_clipboard_paste(wtext, char_count);
    } else {
        ok = send_unicode_text(wtext, char_count);
    }

    free(wtext);
    return ok;
}

/* ------------------------------------------------------------------------ */
/* Hotkey formatting & interactive key capture                              */
/* ------------------------------------------------------------------------ */

static void vk_to_name(uint32_t vk, char *out, size_t cap) {
    if (!out || cap == 0) return;
    if (vk >= 'A' && vk <= 'Z') {
        snprintf(out, cap, "%c", (char)vk);
        return;
    }
    if (vk >= '0' && vk <= '9') {
        snprintf(out, cap, "%c", (char)vk);
        return;
    }
    if (vk >= VK_F1 && vk <= VK_F24) {
        snprintf(out, cap, "F%u", (unsigned)(vk - VK_F1 + 1));
        return;
    }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
        snprintf(out, cap, "Num%u", (unsigned)(vk - VK_NUMPAD0));
        return;
    }
    switch (vk) {
        case VK_XBUTTON1:   snprintf(out, cap, "Mouse4"); return;
        case VK_XBUTTON2:   snprintf(out, cap, "Mouse5"); return;
        case VK_MBUTTON:    snprintf(out, cap, "MiddleClick"); return;
        case VK_SPACE:      snprintf(out, cap, "Space"); return;
        case VK_TAB:        snprintf(out, cap, "Tab"); return;
        case VK_RETURN:     snprintf(out, cap, "Enter"); return;
        case VK_BACK:       snprintf(out, cap, "Backspace"); return;
        case VK_INSERT:     snprintf(out, cap, "Insert"); return;
        case VK_DELETE:     snprintf(out, cap, "Delete"); return;
        case VK_HOME:       snprintf(out, cap, "Home"); return;
        case VK_END:        snprintf(out, cap, "End"); return;
        case VK_PRIOR:      snprintf(out, cap, "PgUp"); return;
        case VK_NEXT:       snprintf(out, cap, "PgDn"); return;
        case VK_PAUSE:      snprintf(out, cap, "Pause"); return;
        case VK_CAPITAL:    snprintf(out, cap, "CapsLock"); return;
        case VK_SCROLL:     snprintf(out, cap, "ScrollLock"); return;
        case VK_SNAPSHOT:   snprintf(out, cap, "PrtSc"); return;
        case VK_MULTIPLY:   snprintf(out, cap, "Num*"); return;
        case VK_ADD:        snprintf(out, cap, "Num+"); return;
        case VK_SUBTRACT:   snprintf(out, cap, "Num-"); return;
        case VK_DECIMAL:    snprintf(out, cap, "Num."); return;
        case VK_DIVIDE:     snprintf(out, cap, "Num/"); return;
        case VK_OEM_3:      snprintf(out, cap, "`"); return;
        case VK_OEM_MINUS:  snprintf(out, cap, "-"); return;
        case VK_OEM_PLUS:   snprintf(out, cap, "="); return;
        case VK_OEM_1:      snprintf(out, cap, ";"); return;
        case VK_OEM_COMMA:  snprintf(out, cap, ","); return;
        case VK_OEM_PERIOD: snprintf(out, cap, "."); return;
        case VK_OEM_2:      snprintf(out, cap, "/"); return;
        case VK_OEM_4:      snprintf(out, cap, "["); return;
        case VK_OEM_5:      snprintf(out, cap, "\\"); return;
        case VK_OEM_6:      snprintf(out, cap, "]"); return;
        case VK_OEM_7:      snprintf(out, cap, "'"); return;
        default: break;
    }

    UINT scan = MapVirtualKeyW((UINT)vk, MAPVK_VK_TO_VSC);
    if (scan != 0) {
        wchar_t wname[64];
        LONG lparam = (LONG)(scan << 16);
        if (GetKeyNameTextW(lparam, wname, 64) > 0) {
            if (WideCharToMultiByte(CP_UTF8, 0, wname, -1, out, (int)cap, NULL, NULL) > 0) {
                return;
            }
        }
    }
    snprintf(out, cap, "Key 0x%02X", (unsigned)vk);
}

static void fmt_append(char *out, size_t cap, size_t *pos, const char *text) {
    if (!out || !pos || !text || *pos >= cap) return;
    int w = snprintf(out + *pos, cap - *pos, "%s", text);
    if (w < 0) return;
    if ((size_t)w >= cap - *pos) {
        *pos = cap;
    } else {
        *pos += (size_t)w;
    }
}

void tirava_dictation_format_hotkey(const tirava_hotkey_t *hk, char *out, size_t cap) {
    if (!out || cap == 0) return;
    if (!hk || hk->vk == 0) {
        snprintf(out, cap, "Unset");
        return;
    }

    char key[64];
    vk_to_name(hk->vk, key, sizeof key);

    out[0] = '\0';
    size_t pos = 0;
    if (hk->mods & TIRAVA_MOD_CONTROL) fmt_append(out, cap, &pos, "Ctrl + ");
    if (hk->mods & TIRAVA_MOD_ALT)     fmt_append(out, cap, &pos, "Alt + ");
    if (hk->mods & TIRAVA_MOD_SHIFT)   fmt_append(out, cap, &pos, "Shift + ");
    if (hk->mods & TIRAVA_MOD_WIN)     fmt_append(out, cap, &pos, "Win + ");
    fmt_append(out, cap, &pos, key);
}

static bool is_modifier_vk(uint32_t vk) {
    return vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
           vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
           vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU ||
           vk == VK_LWIN || vk == VK_RWIN;
}

static bool is_standalone_allowed_vk(uint32_t vk) {
    return is_mouse_hotkey_vk(vk) ||
           (vk >= VK_F1 && vk <= VK_F24) ||
           vk == VK_INSERT || vk == VK_PAUSE ||
           vk == VK_CAPITAL || vk == VK_SCROLL || vk == VK_SNAPSHOT ||
           vk == VK_OEM_3 ||
           vk == VK_HOME || vk == VK_END || vk == VK_PRIOR || vk == VK_NEXT ||
           (vk >= VK_NUMPAD0 && vk <= VK_DIVIDE) ||
           (vk >= 0xB0u && vk <= 0xB7u); /* media / launch keys */
}

void tirava_dictation_capture_init(uint8_t prev_down[256]) {
    if (!prev_down) return;
    for (int vk = 0; vk < 256; vk++) {
        SHORT st = GetAsyncKeyState(vk); /* flush stale 0x0001 bit */
        prev_down[vk] = (st & 0x8000) ? 1u : 0u;
    }
}

bool tirava_dictation_capture_poll(uint8_t prev_down[256], tirava_hotkey_t *out_hk,
                                bool *out_canceled, uint32_t *out_held_mods,
                                bool *out_need_modifier) {
    if (out_canceled) *out_canceled = false;
    if (out_need_modifier) *out_need_modifier = false;
    if (!prev_down) return false;

    uint32_t mods = 0;
    if (GetAsyncKeyState(VK_CONTROL) & 0x8000) mods |= TIRAVA_MOD_CONTROL;
    if (GetAsyncKeyState(VK_MENU) & 0x8000)    mods |= TIRAVA_MOD_ALT;
    if (GetAsyncKeyState(VK_SHIFT) & 0x8000)   mods |= TIRAVA_MOD_SHIFT;
    if ((GetAsyncKeyState(VK_LWIN) & 0x8000) || (GetAsyncKeyState(VK_RWIN) & 0x8000)) mods |= TIRAVA_MOD_WIN;
    if (out_held_mods) *out_held_mods = mods;

    bool captured = false;
    tirava_hotkey_t result;
    memset(&result, 0, sizeof result);

    /* Scan mouse middle/side buttons (4..6) and real keyboard keys (8..0xE4),
     * skipping LBUTTON/RBUTTON/CANCEL (1..3), undefined 0x07, and IME pseudo keys (>= 0xE5). */
    for (int vk = VK_MBUTTON; vk < 0xE5; vk++) {
        if (vk == 0x07) continue;
        SHORT st = GetAsyncKeyState(vk);
        uint8_t down = (st & 0x8000) ? 1u : 0u;
        bool tapped = (st & 0x0001) != 0;
        bool pressed_now = ((down != 0) && (prev_down[vk] == 0)) || ((prev_down[vk] == 0) && tapped);
        prev_down[vk] = down;

        if (!pressed_now || captured) continue;

        if (vk == VK_ESCAPE) {
            if (out_canceled) *out_canceled = true;
            return true;
        }
        if (is_modifier_vk((uint32_t)vk)) {
            continue;
        }
        /* Reject plain letters/digits without any modifier so normal typing is never hijacked. */
        if (mods == 0 && !is_standalone_allowed_vk((uint32_t)vk)) {
            if (out_need_modifier) *out_need_modifier = true;
            continue;
        }

        result.mods = mods;
        result.vk = (uint32_t)vk;
        result.enabled = true;
        captured = true;
    }

    if (captured && out_hk) {
        *out_hk = result;
        return true;
    }
    return false;
}
