/* A hash table from numbers to numbers. */
#ifndef RUNTELL_MAP_H
#define RUNTELL_MAP_H

#include <stddef.h>
#include <stdint.h>

typedef struct rt_map {
    struct rt_map_slot *slots;
    size_t count;
    size_t capacity;
} rt_map;

/*
 * Both return where the value is stored, valid until the next rt_map_add.
 * rt_map_find returns NULL if there is no such key. rt_map_add adds a missing key
 * with the given value, leaves an existing one alone, and returns NULL only when
 * out of memory.
 */
size_t *rt_map_find(const rt_map *map, uint64_t key);
size_t *rt_map_add(rt_map *map, uint64_t key, size_t value);
void rt_map_free(rt_map *map);

#endif
