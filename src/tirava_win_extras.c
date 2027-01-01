#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef COBJMACROS
#define COBJMACROS
#endif
#ifndef CINTERFACE
#define CINTERFACE
#endif
#ifndef PSAPI_VERSION
#define PSAPI_VERSION 2
#endif
#include <windows.h>
#include <shellapi.h>
#include <psapi.h>

#pragma warning(push, 0)
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <uiautomationclient.h>
#include "yyjson.h"
#pragma warning(pop)

#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tirava_win_extras.h"

#define WM_TRAY_SHOW_POPOVER (WM_APP + 24)

static const wchar_t *kRunKeyPath = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t *kRunValueName = L"Tirava";
static const wchar_t *kMutexName = L"Local\\Tirava_SingleInstance_v1";
static const wchar_t *kTrayClassName = L"TiravaTrayWindowClass";

/* ------------------------------------------------------------------------ */
/* Run at Windows startup (HKCU)                                            */
/* ------------------------------------------------------------------------ */

bool tirava_startup_is_enabled(void) {
    HKEY hkey = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, KEY_READ, &hkey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD cb = 0;
    LONG rc = RegQueryValueExW(hkey, kRunValueName, NULL, &type, NULL, &cb);
    RegCloseKey(hkey);
    return (rc == ERROR_SUCCESS && type == REG_SZ && cb > sizeof(wchar_t));
}

bool tirava_startup_set_enabled(bool enable) {
    HKEY hkey = NULL;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, NULL, 0, KEY_WRITE, NULL, &hkey, NULL) != ERROR_SUCCESS) {
        return false;
    }
    bool ok = false;
    if (enable) {
        wchar_t exe[1024];
        DWORD len = GetModuleFileNameW(NULL, exe, 1024);
        if (len > 0 && len < 1024) {
            wchar_t cmd[1032];
            int cn = _snwprintf(cmd, 1032, L"\"%s\"", exe);
            if (cn > 0 && cn < 1032) {
                DWORD cb = (DWORD)((wcslen(cmd) + 1) * sizeof(wchar_t));
                ok = (RegSetValueExW(hkey, kRunValueName, 0, REG_SZ, (const BYTE *)cmd, cb) == ERROR_SUCCESS);
            }
        }
    } else {
        LONG rc = RegDeleteValueW(hkey, kRunValueName);
        ok = (rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND);
    }
    RegCloseKey(hkey);
    return ok;
}

/* ------------------------------------------------------------------------ */
/* Single instance                                                          */
/* ------------------------------------------------------------------------ */

bool tirava_single_instance_acquire(void **out_handle) {
    if (out_handle) *out_handle = NULL;
    HANDLE mtx = CreateMutexW(NULL, FALSE, kMutexName);
    if (!mtx) return true; /* fail-open rather than blocking launch */
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mtx);
        HWND tray_hwnd = FindWindowW(kTrayClassName, NULL);
        if (tray_hwnd) {
            PostMessageW(tray_hwnd, WM_TRAY_SHOW_POPOVER, 0, 0);
        }
        return false;
    }
    if (out_handle) *out_handle = (void *)mtx;
    return true;
}

void tirava_single_instance_release(void *handle) {
    if (handle) {
        CloseHandle((HANDLE)handle);
    }
}

/* ------------------------------------------------------------------------ */
/* System audio auto-duck / mute via WASAPI                                 */
/* ------------------------------------------------------------------------ */

static const GUID kCLSID_MMDeviceEnumerator = {
    0xBCDE0395u, 0xE52Fu, 0x467Cu, { 0x8Eu, 0x3Du, 0xC4u, 0x57u, 0x92u, 0x91u, 0x69u, 0x2Eu }
};
static const GUID kIID_IMMDeviceEnumerator = {
    0xA95664D2u, 0x9614u, 0x4F35u, { 0xA7u, 0x46u, 0xDEu, 0x8Du, 0xB6u, 0x36u, 0x17u, 0xE6u }
};
static const GUID kIID_IAudioEndpointVolume = {
    0x5CDF2C82u, 0x841Eu, 0x4546u, { 0x97u, 0x22u, 0x0Cu, 0xF7u, 0x40u, 0x78u, 0x22u, 0x9Au }
};

static INIT_ONCE g_duck_lock_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION g_duck_lock;
static bool g_duck_active = false;
static BOOL g_orig_muted = FALSE;
static float g_orig_scalar = 1.0f;
static tirava_duck_mode_t g_duck_applied = TIRAVA_DUCK_OFF;
static wchar_t g_duck_device_id[256];

static BOOL CALLBACK init_duck_lock_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    InitializeCriticalSection(&g_duck_lock);
    return TRUE;
}

static void ensure_duck_lock(void) {
    InitOnceExecuteOnce(&g_duck_lock_once, init_duck_lock_cb, NULL, NULL);
}

static IAudioEndpointVolume *open_volume_endpoint(const wchar_t *device_id,
                                                  wchar_t *out_id, size_t out_id_cap,
                                                  bool *out_uninit) {
    if (out_uninit) *out_uninit = false;
    if (out_id && out_id_cap > 0) out_id[0] = L'\0';
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (hr == S_OK || hr == S_FALSE) {
        if (out_uninit) *out_uninit = true;
    }

    IMMDeviceEnumerator *enumerator = NULL;
    hr = CoCreateInstance(&kCLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL,
                          &kIID_IMMDeviceEnumerator, (void **)&enumerator);
    if (FAILED(hr) || !enumerator) {
        if (out_uninit && *out_uninit) { CoUninitialize(); *out_uninit = false; }
        return NULL;
    }

    IMMDevice *device = NULL;
    if (device_id && device_id[0]) {
        hr = IMMDeviceEnumerator_GetDevice(enumerator, device_id, &device);
    } else {
        hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator, eRender, eConsole, &device);
    }
    IMMDeviceEnumerator_Release(enumerator);
    if (FAILED(hr) || !device) {
        if (out_uninit && *out_uninit) { CoUninitialize(); *out_uninit = false; }
        return NULL;
    }

    if (out_id && out_id_cap > 0) {
        LPWSTR id_str = NULL;
        if (SUCCEEDED(IMMDevice_GetId(device, &id_str)) && id_str) {
            wcsncpy(out_id, id_str, out_id_cap - 1);
            out_id[out_id_cap - 1] = L'\0';
            CoTaskMemFree(id_str);
        }
    }

    IAudioEndpointVolume *vol = NULL;
    hr = IMMDevice_Activate(device, &kIID_IAudioEndpointVolume, CLSCTX_ALL, NULL, (void **)&vol);
    IMMDevice_Release(device);
    if (FAILED(hr) || !vol) {
        if (out_id && out_id_cap > 0) out_id[0] = L'\0';
        if (out_uninit && *out_uninit) { CoUninitialize(); *out_uninit = false; }
        return NULL;
    }
    return vol;
}

void tirava_audio_duck_begin(tirava_duck_mode_t mode) {
    if (mode == TIRAVA_DUCK_OFF) return;
    ensure_duck_lock();
    EnterCriticalSection(&g_duck_lock);
    if (g_duck_active) {
        LeaveCriticalSection(&g_duck_lock);
        return;
    }

    bool uninit = false;
    wchar_t dev_id[256];
    IAudioEndpointVolume *vol = open_volume_endpoint(NULL, dev_id, 256, &uninit);
    if (!vol) {
        LeaveCriticalSection(&g_duck_lock);
        return;
    }

    BOOL muted = FALSE;
    float scalar = 1.0f;
    if (SUCCEEDED(IAudioEndpointVolume_GetMute(vol, &muted)) &&
        SUCCEEDED(IAudioEndpointVolume_GetMasterVolumeLevelScalar(vol, &scalar))) {
        g_orig_muted = muted;
        g_orig_scalar = scalar;
        if (!muted) {
            if (mode == TIRAVA_DUCK_MUTE) {
                if (SUCCEEDED(IAudioEndpointVolume_SetMute(vol, TRUE, NULL))) {
                    g_duck_active = true;
                    g_duck_applied = TIRAVA_DUCK_MUTE;
                    wcsncpy(g_duck_device_id, dev_id, 255);
                    g_duck_device_id[255] = L'\0';
                }
            } else if (mode == TIRAVA_DUCK_LOWER) {
                float lowered = scalar * 0.20f;
                if (lowered < 0.0f) lowered = 0.0f;
                if (SUCCEEDED(IAudioEndpointVolume_SetMasterVolumeLevelScalar(vol, lowered, NULL))) {
                    g_duck_active = true;
                    g_duck_applied = TIRAVA_DUCK_LOWER;
                    wcsncpy(g_duck_device_id, dev_id, 255);
                    g_duck_device_id[255] = L'\0';
                }
            }
        }
    }

    IAudioEndpointVolume_Release(vol);
    if (uninit) CoUninitialize();
    LeaveCriticalSection(&g_duck_lock);
}

void tirava_audio_duck_end(void) {
    ensure_duck_lock();
    EnterCriticalSection(&g_duck_lock);
    if (!g_duck_active) {
        LeaveCriticalSection(&g_duck_lock);
        return;
    }

    bool uninit = false;
    IAudioEndpointVolume *vol = open_volume_endpoint(g_duck_device_id, NULL, 0, &uninit);
    if (vol) {
        if (g_duck_applied == TIRAVA_DUCK_MUTE) {
            IAudioEndpointVolume_SetMute(vol, g_orig_muted, NULL);
        } else if (g_duck_applied == TIRAVA_DUCK_LOWER) {
            IAudioEndpointVolume_SetMasterVolumeLevelScalar(vol, g_orig_scalar, NULL);
        }
        IAudioEndpointVolume_Release(vol);
    }
    if (uninit) CoUninitialize();

    g_duck_active = false;
    g_duck_applied = TIRAVA_DUCK_OFF;
    g_duck_device_id[0] = L'\0';
    LeaveCriticalSection(&g_duck_lock);
}

/* ------------------------------------------------------------------------ */
/* Dictation history (%APPDATA%\Tirava\history.json)                        */
/* ------------------------------------------------------------------------ */

static char *hist_dup_trimmed(const char *s) {
    if (!s) return NULL;
    while (*s && isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) n--;
    if (n == 0) return NULL;
    char *out = (char *)malloc(n + 1);
    if (!out) return NULL;
    memcpy(out, s, n);
    out[n] = '\0';
    return out;
}

static bool get_history_path_utf8(char *out, size_t cap, bool ensure_dir) {
    wchar_t appdata[512];
    DWORD n = GetEnvironmentVariableW(L"APPDATA", appdata, 512);
    if (n == 0 || n >= 512) return false;
    wchar_t dir[640];
    _snwprintf(dir, 640, L"%s\\Tirava", appdata);
    dir[639] = L'\0';
    if (ensure_dir) {
        CreateDirectoryW(dir, NULL);
    }
    wchar_t wpath[768];
    _snwprintf(wpath, 768, L"%s\\history.json", dir);
    wpath[767] = L'\0';
    return WideCharToMultiByte(CP_UTF8, 0, wpath, -1, out, (int)cap, NULL, NULL) > 0;
}

void tirava_history_free(tirava_history_t *h) {
    if (!h) return;
    for (int i = 0; i < h->count; i++) {
        free(h->items[i].text);
        h->items[i].text = NULL;
    }
    h->count = 0;
}

void tirava_history_load(tirava_history_t *h) {
    if (!h) return;
    tirava_history_free(h);

    char path_utf8[1024];
    if (!get_history_path_utf8(path_utf8, sizeof path_utf8, false)) return;

    wchar_t wpath[1024];
    if (MultiByteToWideChar(CP_UTF8, 0, path_utf8, -1, wpath, 1024) <= 0) return;

    HANDLE hf = CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE) return;

    LARGE_INTEGER fsz;
    if (!GetFileSizeEx(hf, &fsz) || fsz.QuadPart <= 0 || fsz.QuadPart > 4 * 1024 * 1024) {
        CloseHandle(hf);
        return;
    }
    size_t sz = (size_t)fsz.QuadPart;
    char *buf = (char *)malloc(sz + 1);
    if (!buf) {
        CloseHandle(hf);
        return;
    }
    DWORD got = 0;
    BOOL ok = ReadFile(hf, buf, (DWORD)sz, &got, NULL);
    CloseHandle(hf);
    if (!ok || got == 0) {
        free(buf);
        return;
    }
    buf[got] = '\0';

    yyjson_doc *doc = yyjson_read(buf, (size_t)got, 0);
    free(buf);
    if (!doc) return;

    yyjson_val *root = yyjson_doc_get_root(doc);
    if (yyjson_is_arr(root)) {
        size_t idx = 0, max = 0;
        yyjson_val *item = NULL;
        yyjson_arr_foreach(root, idx, max, item) {
            if (h->count >= TIRAVA_HISTORY_MAX) break;
            if (!yyjson_is_obj(item)) continue;
            const char *txt = yyjson_get_str(yyjson_obj_get(item, "text"));
            const char *lang = yyjson_get_str(yyjson_obj_get(item, "lang"));
            const char *ts = yyjson_get_str(yyjson_obj_get(item, "time"));
            char *dup = hist_dup_trimmed(txt);
            if (!dup) continue;
            tirava_history_item_t *slot = &h->items[h->count++];
            slot->text = dup;
            snprintf(slot->lang, sizeof slot->lang, "%s", lang ? lang : "");
            snprintf(slot->timestamp, sizeof slot->timestamp, "%s", ts ? ts : "");
        }
    }
    yyjson_doc_free(doc);
}

void tirava_history_save(const tirava_history_t *h) {
    if (!h) return;

    char path_utf8[1024];
    if (!get_history_path_utf8(path_utf8, sizeof path_utf8, true)) return;

    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    if (!doc) return;
    yyjson_mut_val *arr = yyjson_mut_arr(doc);
    if (!arr) {
        yyjson_mut_doc_free(doc);
        return;
    }
    yyjson_mut_doc_set_root(doc, arr);

    int safe_count = h->count;
    if (safe_count < 0) safe_count = 0;
    if (safe_count > TIRAVA_HISTORY_MAX) safe_count = TIRAVA_HISTORY_MAX;

    for (int i = 0; i < safe_count; i++) {
        if (!h->items[i].text) continue;
        yyjson_mut_val *obj = yyjson_mut_arr_add_obj(doc, arr);
        if (!obj ||
            !yyjson_mut_obj_add_str(doc, obj, "text", h->items[i].text) ||
            !yyjson_mut_obj_add_str(doc, obj, "lang", h->items[i].lang) ||
            !yyjson_mut_obj_add_str(doc, obj, "time", h->items[i].timestamp)) {
            yyjson_mut_doc_free(doc);
            return;
        }
    }

    size_t out_len = 0;
    char *json = yyjson_mut_write(doc, YYJSON_WRITE_PRETTY, &out_len);
    yyjson_mut_doc_free(doc);
    if (!json) return;

    wchar_t wpath[1024];
    wchar_t wtmp[1040];
    if (MultiByteToWideChar(CP_UTF8, 0, path_utf8, -1, wpath, 1024) > 0) {
        int tn = _snwprintf(wtmp, 1040, L"%s.tmp", wpath);
        if (tn > 0 && tn < 1040) {
            HANDLE hf = CreateFileW(wtmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            if (hf != INVALID_HANDLE_VALUE) {
                size_t total_written = 0;
                bool write_ok = true;
                while (total_written < out_len) {
                    size_t chunk = out_len - total_written;
                    if (chunk > (1u * 1024u * 1024u)) chunk = 1u * 1024u * 1024u;
                    DWORD written = 0;
                    if (!WriteFile(hf, json + total_written, (DWORD)chunk, &written, NULL) || written == 0) {
                        write_ok = false;
                        break;
                    }
                    total_written += written;
                }
                CloseHandle(hf);
                if (write_ok) {
                    if (!MoveFileExW(wtmp, wpath, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                        DeleteFileW(wtmp);
                    }
                } else {
                    DeleteFileW(wtmp);
                }
            }
        }
    }
    free(json);
}

void tirava_history_push(tirava_history_t *h, const char *utf8_text, const char *lang) {
    if (!h || !utf8_text) return;
    char *dup = hist_dup_trimmed(utf8_text);
    if (!dup) return;

    if (h->count > 0 && h->items[0].text && strcmp(h->items[0].text, dup) == 0) {
        free(dup);
        return;
    }

    if (h->count >= TIRAVA_HISTORY_MAX) {
        free(h->items[TIRAVA_HISTORY_MAX - 1].text);
        h->count = TIRAVA_HISTORY_MAX - 1;
    }
    for (int i = h->count; i > 0; i--) {
        h->items[i] = h->items[i - 1];
    }

    SYSTEMTIME st;
    GetLocalTime(&st);
    tirava_history_item_t *slot = &h->items[0];
    slot->text = dup;
    snprintf(slot->lang, sizeof slot->lang, "%s", (lang && lang[0]) ? lang : "");
    snprintf(slot->timestamp, sizeof slot->timestamp, "%02u:%02u · %02u/%02u",
             (unsigned)st.wHour, (unsigned)st.wMinute, (unsigned)st.wMonth, (unsigned)st.wDay);
    h->count++;

    tirava_history_save(h);
}

void tirava_history_remove(tirava_history_t *h, int index) {
    if (!h || index < 0 || index >= h->count) return;
    free(h->items[index].text);
    for (int i = index; i + 1 < h->count; i++) {
        h->items[i] = h->items[i + 1];
    }
    h->count--;
    h->items[h->count].text = NULL;
    tirava_history_save(h);
}

void tirava_history_clear(tirava_history_t *h) {
    if (!h) return;
    tirava_history_free(h);
    tirava_history_save(h);
}

/* ------------------------------------------------------------------------ */
/* Utility helpers: open folders, reset settings, live RAM usage            */
/* ------------------------------------------------------------------------ */

bool tirava_open_folder(const char *utf8_path) {
    if (!utf8_path || !utf8_path[0]) return false;
    wchar_t wpath[1024];
    if (MultiByteToWideChar(CP_UTF8, 0, utf8_path, -1, wpath, 1024) <= 0) return false;
    CreateDirectoryW(wpath, NULL);
    DWORD attr = GetFileAttributesW(wpath);
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        return false;
    }
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    bool uninit = (hr == S_OK || hr == S_FALSE);
    HINSTANCE r = ShellExecuteW(NULL, L"explore", wpath, NULL, NULL, SW_SHOWNORMAL);
    if (uninit) CoUninitialize();
    return ((intptr_t)r > 32);
}

bool tirava_get_appdata_dir(char *out_utf8, size_t cap) {
    if (!out_utf8 || cap == 0) return false;
    out_utf8[0] = '\0';
    wchar_t appdata[512];
    DWORD n = GetEnvironmentVariableW(L"APPDATA", appdata, 512);
    if (n == 0 || n >= 512) return false;
    wchar_t dir[640];
    int dn = _snwprintf(dir, 640, L"%s\\Tirava", appdata);
    if (dn <= 0 || dn >= 640) return false;
    CreateDirectoryW(dir, NULL);
    if (WideCharToMultiByte(CP_UTF8, 0, dir, -1, out_utf8, (int)cap, NULL, NULL) <= 0) {
        out_utf8[0] = '\0';
        return false;
    }
    return true;
}

void tirava_delete_settings_ini(void) {
    wchar_t appdata[512];
    DWORD n = GetEnvironmentVariableW(L"APPDATA", appdata, 512);
    if (n == 0 || n >= 512) return;
    wchar_t ini[768];
    _snwprintf(ini, 768, L"%s\\Tirava\\settings.ini", appdata);
    ini[767] = L'\0';
    DeleteFileW(ini);
}

double tirava_get_process_ram_mib(void) {
    PROCESS_MEMORY_COUNTERS pmc;
    memset(&pmc, 0, sizeof pmc);
    pmc.cb = sizeof pmc;
    if (!K32GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc)) {
        return 0.0;
    }
    return (double)pmc.WorkingSetSize / (1024.0 * 1024.0);
}

/* ------------------------------------------------------------------------ */
/* Text-box focus detection (UI Automation) & clipboard helper              */
/* ------------------------------------------------------------------------ */

static const GUID kCLSID_CUIAutomation = {
    0xFF48DBA4u, 0x60EFu, 0x4201u, { 0xAAu, 0x87u, 0x54u, 0x10u, 0x3Eu, 0xEFu, 0x59u, 0x4Eu }
};
static const GUID kIID_IUIAutomation = {
    0x30CBE57Du, 0xD9D0u, 0x452Au, { 0xABu, 0x13u, 0x7Au, 0xC5u, 0xACu, 0x48u, 0x25u, 0xEEu }
};
static const GUID kIID_IUIAutomationValuePattern = {
    0xA94CD8B1u, 0x0844u, 0x4CD6u, { 0x9Du, 0x2Du, 0x64u, 0x05u, 0x37u, 0xABu, 0x39u, 0xE9u }
};

static bool is_shell_window_class(const wchar_t *cls) {
    static const wchar_t *const kShellClasses[] = {
        L"Shell_TrayWnd",
        L"Shell_SecondaryTrayWnd",
        L"Progman",
        L"WorkerW",
        L"NotifyIconOverflowWindow",
        L"TaskListThumbnailWnd"
    };
    for (size_t i = 0; i < sizeof(kShellClasses) / sizeof(kShellClasses[0]); i++) {
        if (_wcsicmp(cls, kShellClasses[i]) == 0) {
            return true;
        }
    }
    return false;
}

static bool is_non_text_control_type(CONTROLTYPEID ct) {
    if (ct == 50000 || ct == 50002 || ct == 50037 || ct == 50038) {
        return true;
    }
    if (ct >= 50005 && ct <= 50024) {
        return true;
    }
    return false;
}

tirava_text_focus_t tirava_check_text_focus(void *self_hwnd) {
    HWND fg = GetForegroundWindow();
    if (!fg || fg == (HWND)self_hwnd) {
        return TIRAVA_FOCUS_NONE;
    }

    wchar_t cls[64];
    cls[0] = L'\0';
    if (GetClassNameW(fg, cls, 64) > 0 && is_shell_window_class(cls)) {
        return TIRAVA_FOCUS_NONE;
    }

    DWORD tid = GetWindowThreadProcessId(fg, NULL);
    GUITHREADINFO gti;
    memset(&gti, 0, sizeof gti);
    gti.cbSize = sizeof gti;
    if (tid != 0 && GetGUIThreadInfo(tid, &gti) && gti.hwndCaret != NULL) {
        return TIRAVA_FOCUS_TEXT;
    }

    HRESULT hr_co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    bool need_uninit = (hr_co == S_OK || hr_co == S_FALSE);
    if (FAILED(hr_co) && hr_co != RPC_E_CHANGED_MODE) {
        return TIRAVA_FOCUS_UNSURE;
    }

    tirava_text_focus_t result = TIRAVA_FOCUS_UNSURE;
    IUIAutomation *uia = NULL;
    IUIAutomationElement *elem = NULL;

    HRESULT hr = CoCreateInstance(&kCLSID_CUIAutomation, NULL, CLSCTX_INPROC_SERVER,
                                  &kIID_IUIAutomation, (void **)&uia);
    if (FAILED(hr) || !uia) {
        goto cleanup;
    }

    hr = IUIAutomation_GetFocusedElement(uia, &elem);
    if (FAILED(hr) || !elem) {
        goto cleanup;
    }

    CONTROLTYPEID ct = 0;
    if (FAILED(IUIAutomationElement_get_CurrentControlType(elem, &ct))) {
        ct = 0;
    }

    bool has_value = false;
    bool value_ro = true;
    IUnknown *val_unk = NULL;
    if (SUCCEEDED(IUIAutomationElement_GetCurrentPattern(elem, 10002 /* UIA_ValuePatternId */, &val_unk)) && val_unk) {
        IUIAutomationValuePattern *vp = NULL;
        if (SUCCEEDED(IUnknown_QueryInterface(val_unk, &kIID_IUIAutomationValuePattern, (void **)&vp)) && vp) {
            BOOL ro = TRUE;
            if (SUCCEEDED(IUIAutomationValuePattern_get_CurrentIsReadOnly(vp, &ro))) {
                has_value = true;
                value_ro = (ro != FALSE);
            }
            IUIAutomationValuePattern_Release(vp);
        }
        IUnknown_Release(val_unk);
    }

    bool has_tp2 = false;
    IUnknown *tp2_unk = NULL;
    if (SUCCEEDED(IUIAutomationElement_GetCurrentPattern(elem, 10024 /* UIA_TextPattern2Id */, &tp2_unk)) && tp2_unk) {
        has_tp2 = true;
        IUnknown_Release(tp2_unk);
    }

    if (is_non_text_control_type(ct)) {
        result = TIRAVA_FOCUS_NONE;
    } else if (ct == 50004 /* Edit */ || ct == 50030 /* Document */) {
        result = (has_value && value_ro) ? TIRAVA_FOCUS_NONE : TIRAVA_FOCUS_TEXT;
    } else if (has_value && !value_ro) {
        result = TIRAVA_FOCUS_TEXT;
    } else if (has_tp2) {
        result = TIRAVA_FOCUS_TEXT;
    } else {
        result = TIRAVA_FOCUS_UNSURE;
    }

cleanup:
    if (elem) IUIAutomationElement_Release(elem);
    if (uia) IUIAutomation_Release(uia);
    if (need_uninit) CoUninitialize();
    return result;
}

bool tirava_copy_text_to_clipboard(const char *utf8_text) {
    if (!utf8_text || !utf8_text[0]) {
        return false;
    }
    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8_text, -1, NULL, 0);
    if (wlen <= 0) {
        return false;
    }

    HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, (size_t)wlen * sizeof(wchar_t));
    if (!hmem) {
        return false;
    }
    wchar_t *dst = (wchar_t *)GlobalLock(hmem);
    if (!dst) {
        GlobalFree(hmem);
        return false;
    }
    if (MultiByteToWideChar(CP_UTF8, 0, utf8_text, -1, dst, wlen) <= 0) {
        GlobalUnlock(hmem);
        GlobalFree(hmem);
        return false;
    }
    GlobalUnlock(hmem);

    bool opened = false;
    for (int attempt = 0; attempt < 6; attempt++) {
        if (OpenClipboard(NULL)) {
            opened = true;
            break;
        }
        Sleep(12);
    }
    if (!opened) {
        GlobalFree(hmem);
        return false;
    }

    EmptyClipboard();
    HANDLE res = SetClipboardData(CF_UNICODETEXT, hmem);
    CloseClipboard();
    if (!res) {
        GlobalFree(hmem);
        return false;
    }
    return true;
}

/* ------------------------------------------------------------------------ */
/* Persistent configurable voice commands (voice_commands.json)             */
/* ------------------------------------------------------------------------ */

static bool get_voice_cmds_path_utf8(char *out, size_t cap, bool ensure_dir) {
    wchar_t appdata[512];
    DWORD n = GetEnvironmentVariableW(L"APPDATA", appdata, 512);
    if (n == 0 || n >= 512) return false;
    wchar_t dir[640];
    int dn = _snwprintf(dir, 640, L"%s\\Tirava", appdata);
    if (dn <= 0 || dn >= 640) return false;
    if (ensure_dir) {
        CreateDirectoryW(dir, NULL);
    }
    wchar_t wpath[768];
    int pn = _snwprintf(wpath, 768, L"%s\\voice_commands.json", dir);
    if (pn <= 0 || pn >= 768) return false;
    return WideCharToMultiByte(CP_UTF8, 0, wpath, -1, out, (int)cap, NULL, NULL) > 0;
}

static void vcmd_trim_copy(const char *src, char *dst, size_t cap) {
    if (!dst || cap == 0) return;
    dst[0] = '\0';
    if (!src) return;
    while (*src && (*src == ' ' || *src == '\t' || *src == '\r' || *src == '\n')) {
        src++;
    }
    size_t len = strlen(src);
    while (len > 0 && (src[len - 1] == ' ' || src[len - 1] == '\t' ||
                       src[len - 1] == '\r' || src[len - 1] == '\n')) {
        len--;
    }
    if (len >= cap) len = cap - 1;
    if (len > 0) memcpy(dst, src, len);
    dst[len] = '\0';
}

static void vcmd_unescape(const char *src, char *dst, size_t cap) {
    if (!dst || cap == 0) return;
    dst[0] = '\0';
    if (!src) return;
    size_t out = 0;
    for (size_t i = 0; src[i] != '\0' && out + 1 < cap; i++) {
        if (src[i] == '\\' && src[i + 1] != '\0') {
            char next = src[i + 1];
            if (next == 'n') {
                dst[out++] = '\n';
                i++;
                continue;
            }
            if (next == 't') {
                dst[out++] = '\t';
                i++;
                continue;
            }
            if (next == '\\') {
                dst[out++] = '\\';
                i++;
                continue;
            }
        }
        dst[out++] = src[i];
    }
    dst[out] = '\0';
}

static bool vcmd_infer_no_space_before(const char *s) {
    if (!s || !s[0]) return false;
    unsigned char c = (unsigned char)s[0];
    if (c == '.' || c == ',' || c == '!' || c == '?' || c == ';' ||
        c == ':' || c == ')' || c == '\n') {
        return true;
    }
    /* UTF-8 Persian/Arabic comma (U+060C), semicolon (U+061B), question mark (U+061F) */
    if (c == 0xD8 && s[1] != '\0') {
        unsigned char c2 = (unsigned char)s[1];
        if (c2 == 0x8C || c2 == 0x9B || c2 == 0x9F) return true;
    }
    return false;
}

static bool vcmd_infer_no_space_after(const char *s) {
    if (!s || !s[0]) return false;
    size_t len = strlen(s);
    char c = s[len - 1];
    return (c == '\n' || c == '(');
}

static const char *vcmd_kind_to_str(tirava_voice_cmd_kind_t k) {
    switch (k) {
        case TIRAVA_VCMD_DEL_WORD: return "del_word";
        case TIRAVA_VCMD_DEL_SEG:  return "del_seg";
        default:                return "insert";
    }
}

static tirava_voice_cmd_kind_t vcmd_kind_from_str(const char *s) {
    if (s) {
        if (strcmp(s, "del_word") == 0) return TIRAVA_VCMD_DEL_WORD;
        if (strcmp(s, "del_seg") == 0)  return TIRAVA_VCMD_DEL_SEG;
    }
    return TIRAVA_VCMD_INSERT;
}

typedef struct vcmd_default_row {
    const char *phrase;
    const char *out_other;
    const char *out_fa;
    bool no_sp_before;
    bool no_sp_after;
    tirava_voice_cmd_kind_t kind;
} vcmd_default_row_t;

static const vcmd_default_row_t kDefaultVoiceCmds[] = {
    /* Persian multi-word & single-word rules (normalized Arabic/Persian forms) */
    { "\xD9\xBE\xD8\xA7\xD8\xB1\xD8\xA7\xDA\xAF\xD8\xB1\xD8\xA7\xD9\x81 \xD8\xAC\xD8\xAF\xDB\x8C\xD8\xAF", "\n\n", "\n\n", true, true, TIRAVA_VCMD_INSERT },
    { "\xD8\xAE\xD8\xB7 \xD8\xAC\xD8\xAF\xDB\x8C\xD8\xAF", "\n", "\n", true, true, TIRAVA_VCMD_INSERT },
    { "\xD8\xB3\xD8\xB7\xD8\xB1 \xD8\xAC\xD8\xAF\xDB\x8C\xD8\xAF", "\n", "\n", true, true, TIRAVA_VCMD_INSERT },
    { "\xD8\xAE\xD8\xB7 \xD8\xA8\xD8\xB9\xD8\xAF\xDB\x8C", "\n", "\n", true, true, TIRAVA_VCMD_INSERT },
    { "\xD8\xB9\xD9\x84\xD8\xA7\xD9\x85\xD8\xAA \xD8\xB3\xD9\x88\xD8\xA7\xD9\x84", "?", "\xD8\x9F", true, false, TIRAVA_VCMD_INSERT },
    { "\xD8\xB9\xD9\x84\xD8\xA7\xD9\x85\xD8\xAA \xD8\xAA\xD8\xB9\xD8\xAC\xD8\xA8", "!", "!", true, false, TIRAVA_VCMD_INSERT },
    { "\xD9\x86\xD9\x82\xD8\xB7\xD9\x87 \xD9\x88\xDB\x8C\xD8\xB1\xDA\xAF\xD9\x88\xD9\x84", ";", "\xD8\x9B", true, false, TIRAVA_VCMD_INSERT },
    { "\xD8\xAF\xD9\x88 \xD9\x86\xD9\x82\xD8\xB7\xD9\x87", ":", ":", true, false, TIRAVA_VCMD_INSERT },
    { "\xD8\xAF\xD9\x88\xD9\x86\xD9\x82\xD8\xB7\xD9\x87", ":", ":", true, false, TIRAVA_VCMD_INSERT },
    { "\xD9\xBE\xD8\xB1\xD8\xA7\xD9\x86\xD8\xAA\xD8\xB2 \xD8\xA8\xD8\xA7\xD8\xB2", "(", "(", false, true, TIRAVA_VCMD_INSERT },
    { "\xD9\xBE\xD8\xB1\xD8\xA7\xD9\x86\xD8\xAA\xD8\xB2 \xD8\xA8\xD8\xB3\xD8\xAA\xD9\x87", ")", ")", true, false, TIRAVA_VCMD_INSERT },
    { "\xD8\xAE\xD8\xB7 \xD8\xAA\xDB\x8C\xD8\xB1\xD9\x87", "-", "-", false, false, TIRAVA_VCMD_INSERT },
    { "\xD8\xAD\xD8\xB0\xD9\x81 \xD8\xAC\xD9\x85\xD9\x84\xD9\x87", "", "", false, false, TIRAVA_VCMD_DEL_SEG },
    { "\xD9\xBE\xD8\xA7\xDA\xA9 \xDA\xA9\xD8\xB1\xD8\xAF\xD9\x86 \xD8\xAC\xD9\x85\xD9\x84\xD9\x87", "", "", false, false, TIRAVA_VCMD_DEL_SEG },
    { "\xD8\xAD\xD8\xB0\xD9\x81 \xDA\xA9\xD9\x84\xD9\x85\xD9\x87", "", "", false, false, TIRAVA_VCMD_DEL_WORD },
    { "\xD9\xBE\xD8\xA7\xDA\xA9 \xDA\xA9\xD8\xB1\xD8\xAF\xD9\x86 \xDA\xA9\xD9\x84\xD9\x85\xD9\x87", "", "", false, false, TIRAVA_VCMD_DEL_WORD },
    { "\xD9\x88\xDB\x8C\xD8\xB1\xDA\xAF\xD9\x88\xD9\x84", ",", "\xD8\x8C", true, false, TIRAVA_VCMD_INSERT },
    { "\xDA\xA9\xD8\xA7\xD9\x85\xD8\xA7", ",", "\xD8\x8C", true, false, TIRAVA_VCMD_INSERT },
    { "\xD9\x86\xD9\x82\xD8\xB7\xD9\x87", ".", ".", true, false, TIRAVA_VCMD_INSERT },

    /* English rules */
    { "new paragraph", "\n\n", "\n\n", true, true, TIRAVA_VCMD_INSERT },
    { "new line", "\n", "\n", true, true, TIRAVA_VCMD_INSERT },
    { "next line", "\n", "\n", true, true, TIRAVA_VCMD_INSERT },
    { "question mark", "?", "\xD8\x9F", true, false, TIRAVA_VCMD_INSERT },
    { "exclamation mark", "!", "!", true, false, TIRAVA_VCMD_INSERT },
    { "exclamation point", "!", "!", true, false, TIRAVA_VCMD_INSERT },
    { "open parenthesis", "(", "(", false, true, TIRAVA_VCMD_INSERT },
    { "open paren", "(", "(", false, true, TIRAVA_VCMD_INSERT },
    { "close parenthesis", ")", ")", true, false, TIRAVA_VCMD_INSERT },
    { "close paren", ")", ")", true, false, TIRAVA_VCMD_INSERT },
    { "full stop", ".", ".", true, false, TIRAVA_VCMD_INSERT },
    { "semicolon", ";", "\xD8\x9B", true, false, TIRAVA_VCMD_INSERT },
    { "colon", ":", ":", true, false, TIRAVA_VCMD_INSERT },
    { "comma", ",", "\xD8\x8C", true, false, TIRAVA_VCMD_INSERT },
    { "period", ".", ".", true, false, TIRAVA_VCMD_INSERT },
    { "hyphen", "-", "-", false, false, TIRAVA_VCMD_INSERT },
    { "dash", "-", "-", false, false, TIRAVA_VCMD_INSERT },
    { "delete last sentence", "", "", false, false, TIRAVA_VCMD_DEL_SEG },
    { "delete sentence", "", "", false, false, TIRAVA_VCMD_DEL_SEG },
    { "scratch that", "", "", false, false, TIRAVA_VCMD_DEL_SEG },
    { "delete last word", "", "", false, false, TIRAVA_VCMD_DEL_WORD },
    { "delete word", "", "", false, false, TIRAVA_VCMD_DEL_WORD },
    { "undo word", "", "", false, false, TIRAVA_VCMD_DEL_WORD }
};

void tirava_voice_cmds_load_defaults(tirava_voice_cmd_list_t *list) {
    if (!list) return;
    memset(list, 0, sizeof *list);
    size_t n = sizeof(kDefaultVoiceCmds) / sizeof(kDefaultVoiceCmds[0]);
    if (n > TIRAVA_VOICE_CMD_MAX) n = TIRAVA_VOICE_CMD_MAX;
    for (size_t i = 0; i < n; i++) {
        tirava_voice_cmd_t *dst = &list->items[list->count++];
        snprintf(dst->phrase, sizeof dst->phrase, "%s", kDefaultVoiceCmds[i].phrase);
        snprintf(dst->ins_other, sizeof dst->ins_other, "%s", kDefaultVoiceCmds[i].out_other);
        snprintf(dst->ins_fa, sizeof dst->ins_fa, "%s", kDefaultVoiceCmds[i].out_fa);
        dst->kind = kDefaultVoiceCmds[i].kind;
        dst->no_space_before = kDefaultVoiceCmds[i].no_sp_before;
        dst->no_space_after = kDefaultVoiceCmds[i].no_sp_after;
        dst->enabled = true;
    }
}

void tirava_voice_cmds_load(tirava_voice_cmd_list_t *list) {
    if (!list) return;
    memset(list, 0, sizeof *list);

    char path_utf8[1024];
    if (!get_voice_cmds_path_utf8(path_utf8, sizeof path_utf8, false)) {
        tirava_voice_cmds_load_defaults(list);
        return;
    }

    wchar_t wpath[1024];
    if (MultiByteToWideChar(CP_UTF8, 0, path_utf8, -1, wpath, 1024) <= 0) {
        tirava_voice_cmds_load_defaults(list);
        return;
    }

    HANDLE hf = CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE) {
        tirava_voice_cmds_load_defaults(list);
        return;
    }

    LARGE_INTEGER fsz;
    if (!GetFileSizeEx(hf, &fsz) || fsz.QuadPart <= 0 || fsz.QuadPart > 1024 * 1024) {
        CloseHandle(hf);
        tirava_voice_cmds_load_defaults(list);
        return;
    }
    size_t sz = (size_t)fsz.QuadPart;
    char *buf = (char *)malloc(sz + 1);
    if (!buf) {
        CloseHandle(hf);
        tirava_voice_cmds_load_defaults(list);
        return;
    }
    DWORD got = 0;
    BOOL ok = ReadFile(hf, buf, (DWORD)sz, &got, NULL);
    CloseHandle(hf);
    if (!ok || got == 0) {
        free(buf);
        tirava_voice_cmds_load_defaults(list);
        return;
    }
    buf[got] = '\0';

    yyjson_doc *doc = yyjson_read(buf, (size_t)got, 0);
    free(buf);
    if (!doc) {
        tirava_voice_cmds_load_defaults(list);
        return;
    }

    yyjson_val *root = yyjson_doc_get_root(doc);
    if (!yyjson_is_arr(root)) {
        yyjson_doc_free(doc);
        tirava_voice_cmds_load_defaults(list);
        return;
    }

    size_t idx = 0, max = 0;
    yyjson_val *item = NULL;
    yyjson_arr_foreach(root, idx, max, item) {
        if (list->count >= TIRAVA_VOICE_CMD_MAX) break;
        if (!yyjson_is_obj(item)) continue;
        const char *phrase = yyjson_get_str(yyjson_obj_get(item, "phrase"));
        if (!phrase || !phrase[0]) continue;

        tirava_voice_cmd_t *dst = &list->items[list->count];
        memset(dst, 0, sizeof *dst);
        vcmd_trim_copy(phrase, dst->phrase, sizeof dst->phrase);
        if (!dst->phrase[0]) continue;

        const char *out_s = yyjson_get_str(yyjson_obj_get(item, "out"));
        const char *out_fa_s = yyjson_get_str(yyjson_obj_get(item, "out_fa"));
        const char *kind_s = yyjson_get_str(yyjson_obj_get(item, "kind"));
        yyjson_val *nsp_b = yyjson_obj_get(item, "no_sp_before");
        yyjson_val *nsp_a = yyjson_obj_get(item, "no_sp_after");
        yyjson_val *en_v = yyjson_obj_get(item, "enabled");

        dst->kind = vcmd_kind_from_str(kind_s);
        snprintf(dst->ins_other, sizeof dst->ins_other, "%s", out_s ? out_s : "");
        snprintf(dst->ins_fa, sizeof dst->ins_fa, "%s", out_fa_s ? out_fa_s : (out_s ? out_s : ""));
        dst->no_space_before = yyjson_is_bool(nsp_b) ? yyjson_get_bool(nsp_b) : vcmd_infer_no_space_before(dst->ins_other);
        dst->no_space_after = yyjson_is_bool(nsp_a) ? yyjson_get_bool(nsp_a) : vcmd_infer_no_space_after(dst->ins_other);
        dst->enabled = yyjson_is_bool(en_v) ? yyjson_get_bool(en_v) : true;
        list->count++;
    }
    yyjson_doc_free(doc);
}

bool tirava_voice_cmds_save(const tirava_voice_cmd_list_t *list) {
    if (!list) return false;

    char path_utf8[1024];
    if (!get_voice_cmds_path_utf8(path_utf8, sizeof path_utf8, true)) return false;

    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    if (!doc) return false;
    yyjson_mut_val *arr = yyjson_mut_arr(doc);
    if (!arr) {
        yyjson_mut_doc_free(doc);
        return false;
    }
    yyjson_mut_doc_set_root(doc, arr);

    int safe_count = list->count;
    if (safe_count < 0) safe_count = 0;
    if (safe_count > TIRAVA_VOICE_CMD_MAX) safe_count = TIRAVA_VOICE_CMD_MAX;

    for (int i = 0; i < safe_count; i++) {
        const tirava_voice_cmd_t *c = &list->items[i];
        if (!c->phrase[0]) continue;
        yyjson_mut_val *obj = yyjson_mut_obj(doc);
        if (!obj) {
            yyjson_mut_doc_free(doc);
            return false;
        }
        if (!yyjson_mut_obj_add_str(doc, obj, "phrase", c->phrase) ||
            !yyjson_mut_obj_add_str(doc, obj, "out", c->ins_other) ||
            !yyjson_mut_obj_add_str(doc, obj, "out_fa", c->ins_fa) ||
            !yyjson_mut_obj_add_str(doc, obj, "kind", vcmd_kind_to_str(c->kind)) ||
            !yyjson_mut_obj_add_bool(doc, obj, "no_sp_before", c->no_space_before) ||
            !yyjson_mut_obj_add_bool(doc, obj, "no_sp_after", c->no_space_after) ||
            !yyjson_mut_obj_add_bool(doc, obj, "enabled", c->enabled) ||
            !yyjson_mut_arr_append(arr, obj)) {
            yyjson_mut_doc_free(doc);
            return false;
        }
    }

    size_t len = 0;
    char *json = yyjson_mut_write(doc, YYJSON_WRITE_PRETTY, &len);
    yyjson_mut_doc_free(doc);
    if (!json) return false;

    bool saved = false;
    wchar_t wpath[1024];
    wchar_t wtmp[1032];
    if (MultiByteToWideChar(CP_UTF8, 0, path_utf8, -1, wpath, 1024) > 0) {
        int tn = _snwprintf(wtmp, 1032, L"%s.tmp", wpath);
        if (tn > 0 && tn < 1032) {
            HANDLE hf = CreateFileW(wtmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            if (hf != INVALID_HANDLE_VALUE) {
                bool write_ok = true;
                size_t total_written = 0;
                while (total_written < len) {
                    size_t remain = len - total_written;
                    DWORD chunk = (remain > 0x40000000u) ? 0x40000000u : (DWORD)remain;
                    DWORD written = 0;
                    if (!WriteFile(hf, json + total_written, chunk, &written, NULL) || written == 0) {
                        write_ok = false;
                        break;
                    }
                    total_written += written;
                }
                CloseHandle(hf);
                if (write_ok) {
                    if (MoveFileExW(wtmp, wpath, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                        saved = true;
                    } else {
                        DeleteFileW(wtmp);
                    }
                } else {
                    DeleteFileW(wtmp);
                }
            }
        }
    }
    free(json);
    return saved;
}

bool tirava_voice_cmds_upsert(tirava_voice_cmd_list_t *list, int edit_index,
                           const char *phrase, const char *replacement,
                           tirava_voice_cmd_kind_t kind) {
    if (!list || !phrase) return false;

    char clean_phrase[96];
    vcmd_trim_copy(phrase, clean_phrase, sizeof clean_phrase);
    if (!clean_phrase[0]) return false;

    char unesc[96];
    unesc[0] = '\0';
    if (kind == TIRAVA_VCMD_INSERT) {
        vcmd_unescape(replacement ? replacement : "", unesc, sizeof unesc);
        if (!unesc[0]) return false;
    }

    int target_idx = -1;
    bool keep_enabled = true;
    if (edit_index >= 0 && edit_index < list->count) {
        target_idx = edit_index;
        keep_enabled = list->items[edit_index].enabled;
    } else {
        for (int i = 0; i < list->count; i++) {
            if (_stricmp(list->items[i].phrase, clean_phrase) == 0) {
                target_idx = i;
                keep_enabled = list->items[i].enabled;
                break;
            }
        }
    }

    if (target_idx < 0) {
        if (list->count >= TIRAVA_VOICE_CMD_MAX) return false;
        for (int i = list->count; i > 0; i--) {
            list->items[i] = list->items[i - 1];
        }
        list->count++;
        target_idx = 0;
    }

    tirava_voice_cmd_t *dst = &list->items[target_idx];
    snprintf(dst->phrase, sizeof dst->phrase, "%s", clean_phrase);
    if (kind == TIRAVA_VCMD_INSERT) {
        snprintf(dst->ins_other, sizeof dst->ins_other, "%s", unesc);
        snprintf(dst->ins_fa, sizeof dst->ins_fa, "%s", unesc);
        dst->no_space_before = vcmd_infer_no_space_before(unesc);
        dst->no_space_after = vcmd_infer_no_space_after(unesc);
    } else {
        dst->ins_other[0] = '\0';
        dst->ins_fa[0] = '\0';
        dst->no_space_before = false;
        dst->no_space_after = false;
    }
    dst->kind = kind;
    dst->enabled = keep_enabled;

    tirava_voice_cmds_save(list);
    return true;
}

void tirava_voice_cmds_remove(tirava_voice_cmd_list_t *list, int index) {
    if (!list || index < 0 || index >= list->count) return;
    for (int i = index; i + 1 < list->count; i++) {
        list->items[i] = list->items[i + 1];
    }
    list->count--;
    memset(&list->items[list->count], 0, sizeof list->items[list->count]);
    tirava_voice_cmds_save(list);
}

void tirava_voice_cmds_reset(tirava_voice_cmd_list_t *list) {
    if (!list) return;
    tirava_voice_cmds_load_defaults(list);
    tirava_voice_cmds_save(list);
}
