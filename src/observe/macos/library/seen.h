/*
 * Sets of numbers that only grow, to report a thing once. No lock and no allocation, so they
 * work in signal handlers too.
 */
#ifndef RUNTELL_MACOS_SEEN_H
#define RUNTELL_MACOS_SEEN_H

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#define RT_SEEN_START 0xcbf29ce484222325u
#define RT_SEEN_PROBES 32

typedef enum rt_seen { RT_SEEN_NEW, RT_SEEN_BEFORE, RT_SEEN_FULL } rt_seen;

/* A number that stands for some bytes (FNV-1a). Begin with RT_SEEN_START. */
static inline uint64_t rt_seen_mix(uint64_t key, const void *data, size_t size) {
    const unsigned char *p = data;
    for (size_t i = 0; i < size; i++) key = (key ^ p[i]) * 0x100000001b3u;
    return key;
}

/* `size` is a power of two. */
static inline rt_seen rt_seen_add(_Atomic(uint64_t) *set, size_t size, uint64_t key) {
    if (key == 0) key = 1; /* 0 is an empty place */
    size_t at = (size_t)(key ^ key >> 32);
    for (size_t i = 0; i < RT_SEEN_PROBES; i++) {
        _Atomic(uint64_t) *place = &set[(at + i) & (size - 1)];
        uint64_t found = atomic_load_explicit(place, memory_order_relaxed);
        if (found == 0 && atomic_compare_exchange_strong(place, &found, key)) return RT_SEEN_NEW;
        if (found == key) return RT_SEEN_BEFORE;
    }
    return RT_SEEN_FULL;
}

#endif
