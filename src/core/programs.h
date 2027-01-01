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

/*
 * A program that starts others and then replaces itself, as shells do with the last command
 * of a script, stays the parent of what it has started. The program that takes over has an
 * rt_process of its own, as if it was one more child.
 */
typedef struct rt_process {
    size_t parent; /* index, or RT_NO_PROCESS */
    size_t depth;  /* how many parents it has, but no more than a small limit */
    size_t starter; /* the parent without that limit */
    rt_program *first; /* NULL if the start was not seen */
    rt_program *last;
    const rt_event *exit; /* NULL if it was not seen */
    bool has_children;
    bool took_over; /* the same process as its parent */
} rt_process;

#define RT_NO_PROCESS ((size_t)-1)

typedef struct rt_programs {
    rt_arena arena;
    rt_map by_number;
    rt_process *list; /* in order of appearance */
    size_t count;
    size_t capacity;
    size_t unseen;    /* processes with events but without a start */
    size_t took_over; /* in the list, but not processes of their own */
} rt_programs;

/* Free it even if this fails. */
rt_status rt_programs_collect(rt_programs *p, const rt_record *record, rt_error *err);
void rt_programs_free(rt_programs *p);

/* The path of the program the process ran last, or NULL if it was not seen. */
const char *rt_programs_path(const rt_programs *p, uint64_t process);

/* What the user has typed or would type: for a script not the shell that runs it. Can be NULL. */
const char *const *rt_program_arguments(const rt_event *process);

/* The name the user knows it by: `sh`, even if that is a link to dash. */
const char *rt_program_path(const rt_event *process);

/* Its last path component, optionally followed by the arguments. */
void rt_show_program(rt_text *out, const rt_event *e, bool arguments, size_t columns);

/* The program a gap is about. */
const char *rt_gap_name(const rt_programs *p, const rt_event *gap);

/*
 * Whether something could be missing in the lists because of a gap. Programs such as `date` do
 * nothing that would be in them, `env` only starts another program, and `xcodebuild -find` only
 * prints a path.
 */
bool rt_gap_matters(const rt_programs *p, const rt_event *gap);

/*
 * Shows who started what, one line per process, or fewer than `lines` lines with
 * similar processes put together. With RT_NO_LIMIT nothing is left out.
 */
void rt_programs_show(rt_programs *p, rt_text *out, size_t lines);

#endif
