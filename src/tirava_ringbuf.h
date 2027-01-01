#ifndef TIRAVA_RINGBUF_H
#define TIRAVA_RINGBUF_H

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/*
 * Lock-free single-producer single-consumer (SPSC) float ring buffer.
 * Uses Win32 barriers/interlocked ops so MSVC C99 builds cleanly without
 * /experimental:c11atomics.
 * Capacity must be a power of two (default: 1 << 18 = ~16.4s at 16 kHz).
 */
typedef struct tirava_ringbuf {
    float *buf;
    uint32_t capacity;
    uint32_t mask;
    volatile LONG write_pos;
    volatile LONG read_pos;
    volatile LONG dropped_samples;
} tirava_ringbuf_t;

static inline bool tirava_rb_init(tirava_ringbuf_t *rb, uint32_t capacity_pow2) {
    if (!rb || capacity_pow2 < 2 || (capacity_pow2 & (capacity_pow2 - 1u)) != 0) {
        return false;
    }
    rb->buf = (float *)calloc(capacity_pow2, sizeof(float));
    if (!rb->buf) return false;
    rb->capacity = capacity_pow2;
    rb->mask = capacity_pow2 - 1u;
    rb->write_pos = 0;
    rb->read_pos = 0;
    rb->dropped_samples = 0;
    return true;
}

static inline void tirava_rb_free(tirava_ringbuf_t *rb) {
    if (!rb) return;
    free(rb->buf);
    memset(rb, 0, sizeof(*rb));
}

static inline void tirava_rb_reset(tirava_ringbuf_t *rb) {
    if (!rb) return;
    InterlockedExchange(&rb->read_pos, 0);
    InterlockedExchange(&rb->write_pos, 0);
    InterlockedExchange(&rb->dropped_samples, 0);
}

static inline uint32_t tirava_rb_available(const tirava_ringbuf_t *rb) {
    if (!rb || !rb->buf) return 0;
    uint32_t w = (uint32_t)InterlockedCompareExchange((volatile LONG *)&rb->write_pos, 0, 0);
    uint32_t r = (uint32_t)InterlockedCompareExchange((volatile LONG *)&rb->read_pos, 0, 0);
    return w - r;
}

/* Producer thread only (real-time audio callback). Never blocks. Drops excess incoming samples if full. */
static inline size_t tirava_rb_write(tirava_ringbuf_t *rb, const float *src, size_t count) {
    if (!rb || !rb->buf || !src || count == 0) return 0;

    uint32_t w = (uint32_t)rb->write_pos;
    uint32_t r = (uint32_t)InterlockedCompareExchange(&rb->read_pos, 0, 0);
    uint32_t used = w - r;
    uint32_t free_space = rb->capacity - used;

    size_t to_write = count;
    if (to_write > free_space) {
        size_t dropped = to_write - free_space;
        InterlockedExchangeAdd(&rb->dropped_samples, (LONG)dropped);
        to_write = free_space;
    }
    if (to_write == 0) return 0;

    uint32_t idx = w & rb->mask;
    size_t first = rb->capacity - idx;
    if (first > to_write) first = to_write;
    memcpy(rb->buf + idx, src, first * sizeof(float));
    if (to_write > first) {
        memcpy(rb->buf, src + first, (to_write - first) * sizeof(float));
    }

    MemoryBarrier();
    InterlockedExchange(&rb->write_pos, (LONG)(w + (uint32_t)to_write));
    return to_write;
}

/* Consumer thread only (ASR worker thread). */
static inline size_t tirava_rb_read(tirava_ringbuf_t *rb, float *dst, size_t max_count) {
    if (!rb || !rb->buf || !dst || max_count == 0) return 0;

    uint32_t r = (uint32_t)rb->read_pos;
    uint32_t w = (uint32_t)InterlockedCompareExchange(&rb->write_pos, 0, 0);
    MemoryBarrier();

    uint32_t avail = w - r;
    size_t to_read = max_count;
    if (to_read > avail) to_read = avail;
    if (to_read == 0) return 0;

    uint32_t idx = r & rb->mask;
    size_t first = rb->capacity - idx;
    if (first > to_read) first = to_read;
    memcpy(dst, rb->buf + idx, first * sizeof(float));
    if (to_read > first) {
        memcpy(dst + first, rb->buf, (to_read - first) * sizeof(float));
    }

    MemoryBarrier();
    InterlockedExchange(&rb->read_pos, (LONG)(r + (uint32_t)to_read));
    return to_read;
}

#endif /* TIRAVA_RINGBUF_H */
