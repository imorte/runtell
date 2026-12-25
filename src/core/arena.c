#include "arena.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#define CHUNK_SIZE ((size_t)64 * 1024)

/* MSVC's C mode has no max_align_t. */
typedef union align_unit {
    long long i;
    long double d;
    void *p;
    void (*f)(void);
} align_unit;

struct rt_arena_chunk {
    rt_arena_chunk *next;
    size_t used;
    size_t size;
    align_unit data[];
};

void *rt_arena_alloc(rt_arena *arena, size_t size) {
    const size_t unit = sizeof(align_unit);
    if (size == 0) size = 1;
    if (size > SIZE_MAX - sizeof(rt_arena_chunk) - unit) return NULL;

    rt_arena_chunk *chunk = arena->head;
#ifdef RT_ARENA_EXACT
    /* One chunk per allocation, so that sanitizers notice overruns. */
    bool fits = false;
    size_t capacity = size;
#else
    size = (size + unit - 1) / unit * unit;
    bool fits = chunk && chunk->size - chunk->used >= size;
    size_t capacity = size > CHUNK_SIZE ? size : CHUNK_SIZE;
#endif
    if (!fits) {
        chunk = malloc(sizeof *chunk + capacity);
        if (!chunk) return NULL;
        chunk->next = arena->head;
        chunk->used = 0;
        chunk->size = capacity;
        arena->head = chunk;
    }
    void *result = (char *)chunk->data + chunk->used;
    chunk->used += size;
    return result;
}

void rt_arena_free(rt_arena *arena) {
    rt_arena_chunk *chunk = arena->head;
    while (chunk) {
        rt_arena_chunk *next = chunk->next;
        free(chunk);
        chunk = next;
    }
    arena->head = NULL;
}
