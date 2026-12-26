/*
 * Who did what and when, in one run or in two that are compared: what the timeline of a report
 * is drawn from.
 *
 * The summary and the comparison say what matters. This adds the times, and which program it
 * was.
 */
#ifndef RUNTELL_TRACE_H
#define RUNTELL_TRACE_H

#include "arena.h"
#include "made.h"
#include "map.h"
#include "network.h"
#include "programs.h"
#include "variables.h"

#include "runtell/record.h"

#include <stdbool.h>

#define RT_NONE ((size_t)-1)

/* What is known about a run already. It must live as long as the trace. */
typedef struct rt_trace_source {
    const rt_record *record;
    const rt_programs *programs;
    const rt_network *network;
    const rt_variables *variables;
    const rt_made *made;   /* NULL for a single run */
    const size_t *partner; /* the same, see rt_side */
} rt_trace_source;

typedef enum rt_trace_kind {
    RT_TRACE_FILE,
    RT_TRACE_NET,
    RT_TRACE_VARIABLE,
    RT_TRACE_KINDS
} rt_trace_kind;

/* What came of all that a program did with one file, host or variable. */
typedef struct rt_trace_seen {
    size_t word; /* index of "read" or "not found", or RT_NONE if it did not ask */
    uint64_t time;

    /* Until all events were seen. */
    uint64_t refused_at;
    uint8_t rank;
    uint8_t done;
} rt_trace_seen;

typedef struct rt_trace_entry {
    size_t row;
    size_t name; /* index */
    rt_trace_kind kind;
    bool matters; /* otherwise it is a file of the system, a cache, or the like */
    size_t next;  /* the next one with this name, or RT_NONE */
    rt_trace_seen runs[2];
} rt_trace_entry;

/* How busy a program was in each part of its time. */
#define RT_TRACE_PARTS 64

typedef struct rt_trace_run {
    const rt_process *process; /* NULL if it did not run */
    uint64_t start;
    uint64_t end;
    size_t events;
    uint32_t parts[RT_TRACE_PARTS];
} rt_trace_run;

/* A program, or the same one in both runs. */
typedef struct rt_trace_row {
    size_t parent;   /* index of a row before this one, or RT_NONE */
    bool is_missing; /* it ran only once, and nothing took its place in the other run */
    rt_trace_run runs[2];
} rt_trace_row;

typedef struct rt_trace_name {
    const char *text; /* safe to show */
    size_t length;
    size_t first; /* entry with this name, or RT_NONE */
} rt_trace_name;

typedef struct rt_trace {
    rt_arena arena;
    int runs; /* 1 or 2 */
    uint64_t end; /* of the last event */

    rt_trace_row *rows; /* parents first, and those of one parent by the time they started */
    size_t row_count;
    size_t *row_of[2]; /* by index of a process */

    rt_trace_name *names; /* also words */
    size_t name_count;
    size_t name_capacity;
    rt_map by_name;

    rt_trace_entry *entries; /* by row and kind, what matters first, then by time */
    size_t entry_count;
    size_t entry_capacity;
    bool failed;
} rt_trace;

/* `runs` is how many sources there are. Free it even if this fails. */
rt_status rt_trace_collect(rt_trace *t, const rt_trace_source *sources, int runs, rt_error *err);
void rt_trace_free(rt_trace *t);

/* The index of a name, which is added if there is none like it. */
size_t rt_trace_name_of(rt_trace *t, const char *text, size_t length);

/*
 * The entry with this name where the runs have seen `words`, or as much of that as there is.
 * Either word can be NULL. Returns RT_NONE if nobody had to do with it.
 */
size_t rt_trace_find(const rt_trace *t, const char *name, size_t length,
                     const char *const words[2]);

/*
 * Puts the entries in order again after `matters` of some has changed. From then on they have
 * other indexes, and rt_trace_find does not work any more.
 */
void rt_trace_sort(rt_trace *t);

#endif
