/* A hash table from numbers to numbers, and the hashes for other tables. */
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

/*
 * A hash that is another one in every run: names and numbers in a record can be chosen so
 * that they would all get the same place in a table. `start` is 0 or the hash of what
 * belongs in front.
 */
uint64_t rt_hash(uint64_t start, const void *data, size_t size);

#endif
