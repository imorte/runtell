#include "map.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct rt_map_slot {
    uint64_t key;
    size_t value;
    bool used;
} rt_map_slot;

/* Something nobody can know beforehand: the time, and where the system has put us. */
static uint64_t seed(void) {
    static uint64_t value;
    if (!value) {
        struct timespec now = {0, 0};
        timespec_get(&now, TIME_UTC);
        value = (uint64_t)now.tv_nsec * 0x9E3779B97F4A7C15u ^ (uint64_t)now.tv_sec ^
                (uint64_t)(uintptr_t)&now << 20 ^ (uint64_t)(uintptr_t)&value;
        value |= 1; /* not 0 */
    }
    return value;
}

static uint64_t mix(uint64_t h) {
    h = (h ^ h >> 32) * 0xD6E8FEB86659FD93u;
    h = (h ^ h >> 32) * 0xD6E8FEB86659FD93u;
    return h ^ h >> 32;
}

uint64_t rt_hash(uint64_t start, const void *data, size_t size) {
    const unsigned char *p = data;
    uint64_t h = mix(start ^ seed()) ^ size;
    for (; size >= 8; size -= 8, p += 8) {
        uint64_t part;
        memcpy(&part, p, 8);
        h = mix(h ^ part) + seed();
    }
    uint64_t rest = 0;
    for (size_t i = 0; i < size; i++) rest |= (uint64_t)p[i] << 8 * i;
    return mix(h ^ rest);
}

/* The slot of the key, or the free slot where it belongs. */
static rt_map_slot *slot_of(rt_map_slot *slots, size_t capacity, uint64_t key) {
    size_t i = (size_t)mix(key ^ seed()) & (capacity - 1);
    while (slots[i].used && slots[i].key != key) i = (i + 1) & (capacity - 1);
    return &slots[i];
}

size_t *rt_map_find(const rt_map *map, uint64_t key) {
    if (map->capacity == 0) return NULL;
    rt_map_slot *slot = slot_of(map->slots, map->capacity, key);
    return slot->used ? &slot->value : NULL;
}

static bool grow(rt_map *map) {
    size_t capacity = map->capacity ? map->capacity * 2 : 64;
    rt_map_slot *slots = calloc(capacity, sizeof *slots);
    if (!slots) return false;
    for (size_t i = 0; i < map->capacity; i++) {
        const rt_map_slot *old = &map->slots[i];
        if (old->used) *slot_of(slots, capacity, old->key) = *old;
    }
    free(map->slots);
    map->slots = slots;
    map->capacity = capacity;
    return true;
}

size_t *rt_map_add(rt_map *map, uint64_t key, size_t value) {
    size_t *found = rt_map_find(map, key);
    if (found) return found;
    if (map->count >= map->capacity / 2 && !grow(map)) return NULL;
    rt_map_slot *slot = slot_of(map->slots, map->capacity, key);
    slot->key = key;
    slot->value = value;
    slot->used = true;
    map->count++;
    return &slot->value;
}

void rt_map_free(rt_map *map) {
    free(map->slots);
    memset(map, 0, sizeof *map);
}
