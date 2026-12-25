#include "map.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

typedef struct rt_map_slot {
    uint64_t key;
    size_t value;
    bool used;
} rt_map_slot;

/* The slot of the key, or the free slot where it belongs. */
static rt_map_slot *slot_of(rt_map_slot *slots, size_t capacity, uint64_t key) {
    uint64_t hash = (key ^ key >> 32) * 0x9E3779B97F4A7C15u;
    size_t i = (size_t)(hash >> 20) & (capacity - 1);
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
