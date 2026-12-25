/* Memory that is allocated piece by piece and freed all at once. */
#ifndef RUNTELL_ARENA_H
#define RUNTELL_ARENA_H

#include <stddef.h>

typedef struct rt_arena_chunk rt_arena_chunk;

typedef struct rt_arena {
    rt_arena_chunk *head;
} rt_arena;

/* Returns NULL when out of memory. Aligned for any type, not zeroed. */
void *rt_arena_alloc(rt_arena *arena, size_t size);
void rt_arena_free(rt_arena *arena);

#endif
