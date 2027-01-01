#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <stdlib.h>
#include <string.h>

#include "tirava_sys.h"

static INIT_ONCE g_qpc_once = INIT_ONCE_STATIC_INIT;
static double g_qpc_inv_freq = 0.0;

static BOOL CALLBACK init_qpc_freq(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    LARGE_INTEGER freq;
    if (QueryPerformanceFrequency(&freq) && freq.QuadPart > 0) {
        g_qpc_inv_freq = 1.0 / (double)freq.QuadPart;
    }
    return TRUE;
}

double tirava_sys_monotonic_sec(void) {
    InitOnceExecuteOnce(&g_qpc_once, init_qpc_freq, NULL, NULL);
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    return (double)counter.QuadPart * g_qpc_inv_freq;
}

static uint32_t clamp_u32(uint32_t v, uint32_t lo, uint32_t hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

void tirava_sys_detect_cpu(tirava_cpu_info_t *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));

    SYSTEM_INFO si;
    GetSystemInfo(&si);
    uint32_t logical = (si.dwNumberOfProcessors > 0) ? (uint32_t)si.dwNumberOfProcessors : 1u;
    out->logical_cpus = logical;

    ULONG buf_len = 0;
    GetSystemCpuSetInformation(NULL, 0, &buf_len, GetCurrentProcess(), 0);
    if (buf_len == 0 || GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
        out->physical_pcores = logical;
        out->recommended_threads = clamp_u32(logical, 1u, 6u);
        return;
    }

    uint8_t *buf = (uint8_t *)malloc(buf_len);
    if (!buf) {
        out->physical_pcores = logical;
        out->recommended_threads = clamp_u32(logical, 1u, 6u);
        return;
    }

    if (!GetSystemCpuSetInformation((PSYSTEM_CPU_SET_INFORMATION)buf, buf_len, &buf_len, GetCurrentProcess(), 0)) {
        free(buf);
        out->physical_pcores = logical;
        out->recommended_threads = clamp_u32(logical, 1u, 6u);
        return;
    }

    /* Pass 1: find min and max EfficiencyClass (higher class = faster P-core). */
    BYTE min_eff = 255;
    BYTE max_eff = 0;
    uint32_t logical_seen = 0;

    ULONG offset = 0;
    while (offset < buf_len) {
        PSYSTEM_CPU_SET_INFORMATION info = (PSYSTEM_CPU_SET_INFORMATION)(buf + offset);
        if (info->Size == 0) break;
        if (info->Type == CpuSetInformation) {
            BYTE eff = info->CpuSet.EfficiencyClass;
            if (eff < min_eff) min_eff = eff;
            if (eff > max_eff) max_eff = eff;
            logical_seen++;
        }
        offset += info->Size;
    }

    if (logical_seen > 0) {
        out->logical_cpus = logical_seen;
    }
    out->is_hybrid = (logical_seen > 0 && min_eff != max_eff);

    /* Pass 2: pick one CPU Set ID per physical P-core (deduplicate SMT siblings by Group+CoreIndex). */
    typedef struct core_key {
        WORD group;
        BYTE core_index;
    } core_key_t;

    core_key_t seen_cores[TIRAVA_MAX_PCORE_SETS];
    uint32_t seen_count = 0;
    uint32_t pcore_total = 0;

    offset = 0;
    while (offset < buf_len) {
        PSYSTEM_CPU_SET_INFORMATION info = (PSYSTEM_CPU_SET_INFORMATION)(buf + offset);
        if (info->Size == 0) break;
        if (info->Type == CpuSetInformation && info->CpuSet.EfficiencyClass == max_eff) {
            WORD grp = info->CpuSet.Group;
            BYTE cidx = info->CpuSet.CoreIndex;
            bool duplicate = false;
            for (uint32_t i = 0; i < seen_count; i++) {
                if (seen_cores[i].group == grp && seen_cores[i].core_index == cidx) {
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate) {
                pcore_total++;
                if (seen_count < TIRAVA_MAX_PCORE_SETS) {
                    seen_cores[seen_count].group = grp;
                    seen_cores[seen_count].core_index = cidx;
                    out->pcore_cpu_set_ids[seen_count] = (uint32_t)info->CpuSet.Id;
                    seen_count++;
                }
            }
        }
        offset += info->Size;
    }

    free(buf);

    out->pcore_cpu_set_count = seen_count;
    out->physical_pcores = (pcore_total > 0) ? pcore_total : out->logical_cpus;
    out->recommended_threads = clamp_u32(out->physical_pcores, 1u, 6u);
}

bool tirava_sys_pin_current_thread_pcores(const tirava_cpu_info_t *info) {
    if (!info || !info->is_hybrid || info->pcore_cpu_set_count == 0) {
        return false;
    }
    return SetThreadSelectedCpuSets(GetCurrentThread(),
                                    (const ULONG *)info->pcore_cpu_set_ids,
                                    (ULONG)info->pcore_cpu_set_count) != FALSE;
}

bool tirava_sys_pin_process_pcores(const tirava_cpu_info_t *info) {
    if (!info || !info->is_hybrid || info->pcore_cpu_set_count == 0) {
        return false;
    }
    return SetProcessDefaultCpuSets(GetCurrentProcess(),
                                    (const ULONG *)info->pcore_cpu_set_ids,
                                    (ULONG)info->pcore_cpu_set_count) != FALSE;
}
