#include "library.h"

#define TRIES 16

uint64_t rt_hash(uint64_t hash, const void *data, size_t size) {
    const unsigned char *bytes = data;
    for (size_t i = 0; i < size; i++) hash = (hash ^ bytes[i]) * 1099511628211ull;
    return hash;
}

static uint64_t load(volatile LONG64 *slot) {
#ifdef _WIN64
    return (uint64_t)*slot;
#else
    return (uint64_t)InterlockedCompareExchange64(slot, 0, 0); /* both halves at once */
#endif
}

/* 0 means that a slot is empty. */
static uint64_t key_of(uint64_t hash) {
    hash ^= hash >> 32;
    return hash ? hash : 1;
}

bool rt_has_seen(rt_seen *set, uint64_t hash) {
    const uint64_t key = key_of(hash);
    for (size_t i = 0; i < TRIES; i++) {
        uint64_t found = load(&set->slots[(key + i) % RT_SEEN_SLOTS]);
        if (found == key) return true;
        if (!found) return false;
    }
    return false;
}

bool rt_first_time(rt_seen *set, uint64_t hash) {
    const uint64_t key = key_of(hash);
    for (size_t i = 0; i < TRIES; i++) {
        volatile LONG64 *slot = &set->slots[(key + i) % RT_SEEN_SLOTS];
        uint64_t found = load(slot);
        if (!found) found = (uint64_t)InterlockedCompareExchange64(slot, (LONG64)key, 0);
        if (!found) return true;
        if (found == key) return false;
    }
    InterlockedExchange64(&set->slots[key % RT_SEEN_SLOTS], (LONG64)key);
    return true;
}
