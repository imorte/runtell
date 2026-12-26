/* The processes of a record and which one started which. */
#ifndef RUNTELL_PROGRAMS_H
#define RUNTELL_PROGRAMS_H

#include "arena.h"
#include "map.h"
#include "text.h"

#include "runtell/record.h"

#include <stdbool.h>

/* One program that ran in a process. */
typedef struct rt_program {
    const rt_event *event;
    struct rt_program *next; /* what the process replaced itself with */
    struct rt_program *previous;
} rt_program;

typedef struct rt_process {
    size_t parent; /* index, or RT_NO_PROCESS */
    size_t depth;  /* how many parents it has, but no more than a small limit */
    rt_program *first; /* NULL if the start was not seen */
    rt_program *last;
    const rt_event *exit; /* NULL if it was not seen */
} rt_process;

#define RT_NO_PROCESS ((size_t)-1)

typedef struct rt_programs {
    rt_arena arena;
    rt_map by_number;
    rt_process *list; /* in order of appearance */
    size_t count;
    size_t capacity;
    size_t unseen; /* processes with events but without a start */
} rt_programs;

/* Free it even if this fails. */
rt_status rt_programs_collect(rt_programs *p, const rt_record *record, rt_error *err);
void rt_programs_free(rt_programs *p);

/* The path of the program the process ran last, or NULL if it was not seen. */
const char *rt_programs_path(const rt_programs *p, uint64_t process);

/*
 * Shows who started what, one line per process, or fewer than `lines` lines with
 * similar processes put together. With RT_NO_LIMIT nothing is left out.
 */
void rt_programs_show(rt_programs *p, rt_text *out, size_t lines);

#endif
