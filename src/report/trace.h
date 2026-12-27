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

    /* The last time that it did not work, or RT_NONE if it has worked since then. */
    size_t bad_word;
    uint64_t bad_at;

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
    rt_trace_seen runs[2];
} rt_trace_entry;

/* A program did this with that name, and when: first, but for deleting it is the last time. */
typedef struct rt_trace_moment {
    size_t name; /* index */
    size_t row;
    uint64_t what; /* hash of a word, see rt_trace_find */
    uint64_t time;
    int side;
} rt_trace_moment;

typedef struct rt_trace_run {
    const rt_process *process; /* NULL if it did not run */
    uint64_t start;
    uint64_t end;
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
    rt_map by_name; /* hash -> index; a file can have two */

    rt_trace_entry *entries; /* by row and kind, what matters first, then by time */
    size_t entry_count;
    size_t entry_capacity;
    size_t *named; /* indexes of the entries, by name and row */

    rt_trace_moment *moments; /* by name, run, what happened, and row */
    size_t moment_count;
    size_t moment_capacity;
    bool failed;
} rt_trace;

/* `runs` is how many sources there are. Free it even if this fails. */
rt_status rt_trace_collect(rt_trace *t, const rt_trace_source *sources, int runs, rt_error *err);
void rt_trace_free(rt_trace *t);

/* A place in the timeline. */
typedef struct rt_trace_place {
    size_t row;
    size_t entry; /* what was found there, or RT_NONE */
    uint64_t time[2];
    bool has_time[2];
} rt_trace_place;

/*
 * Finds who did what `words` say with a file, host or variable: the same program in both runs if
 * there is one, and the first to do it. The words are "written", "deleted" (here the last one
 * counts), "renamed", "created", "maybe changed", "loaded", "read", "not found", "no access",
 * "not allowed", "failed", the last two also with " to read" or " to change", those of
 * rt_network_verb, "set" and "not set". NULL if there is nothing to look for in that run.
 *
 * If nobody did that, nothing is found, or with `loose` whatever was done with it. Then a word
 * can be any text, such as "2.1 kB".
 */
bool rt_trace_find(const rt_trace *t, const char *name, size_t length,
                   const char *const words[2], bool loose, rt_trace_place *found);

/*
 * The same for the first name that starts with `start`. If not `deep`, there must not be another
 * slash in it.
 */
bool rt_trace_find_below(const rt_trace *t, const char *start, size_t length, bool deep,
                         const char *const words[2], rt_trace_place *found);

/*
 * What is talked about matters in each program that has to do with it, not only in the one where
 * it was found: the last one that asked for a variable can be the one that fails.
 */
void rt_trace_matters(rt_trace *t, const rt_trace_place *found);

/*
 * Puts the entries in order again after `matters` of some has changed. From then on they have
 * other indexes, and nothing can be found any more.
 */
void rt_trace_sort(rt_trace *t);

#endif
