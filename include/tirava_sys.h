#ifndef TIRAVA_SYS_H
#define TIRAVA_SYS_H

#include "tirava_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Detect logical CPUs, physical performance cores (P-cores), and hybrid topology. */
void tirava_sys_detect_cpu(tirava_cpu_info_t *out);

/* Pin the calling thread to one logical CPU per physical P-core (hybrid CPUs only). */
bool tirava_sys_pin_current_thread_pcores(const tirava_cpu_info_t *info);

/* Set process default CPU sets to P-cores (hybrid CPUs only), inherited by worker pools. */
bool tirava_sys_pin_process_pcores(const tirava_cpu_info_t *info);

/* Monotonic clock in seconds. */
double tirava_sys_monotonic_sec(void);

#ifdef __cplusplus
}
#endif

#endif /* TIRAVA_SYS_H */
