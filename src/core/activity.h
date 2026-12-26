/*
 * What happened to each file, worked out from the file events of a record.
 *
 * Programs rarely do the obvious thing: they write a temporary file and rename it,
 * move a directory away and delete it, look for a file in ten places. This keeps
 * only the outcome.
 */
#ifndef RUNTELL_ACTIVITY_H
#define RUNTELL_ACTIVITY_H

#include "tree.h"

#include "runtell/record.h"

/* Bits in `flags` of a node in `used`. */
enum {
    RT_USED_READ = 1 << 0,
    RT_USED_LOADED = 1 << 1,
    RT_USED_LISTED = 1 << 2,
    RT_USED_CHECKED = 1 << 3,
    RT_USED_WRITTEN = 1 << 4,  /* or anything else that changes the disk */
    RT_USED_READ_OWN = 1 << 5, /* read what was written during the run */
    RT_USED_OK = (1 << 6) - 1,

    RT_USED_TEMPORARY = 1 << 6, /* written and deleted again */

    RT_USED_NOT_OPENED = 1 << 7, /* it does not exist, and the program wanted its contents */
    RT_USED_NOT_LOADED = 1 << 8, /* the same for a library */
    RT_USED_NOT_THERE = 1 << 9,  /* it does not exist, the program only asked */
    RT_USED_MISSING = RT_USED_NOT_OPENED | RT_USED_NOT_LOADED | RT_USED_NOT_THERE,

    /* Refused, and not done later either. */
    RT_USED_READ_DENIED = 1 << 10,
    RT_USED_WRITE_DENIED = 1 << 11,
    RT_USED_DELETE_DENIED = 1 << 12, /* or moving it away */
    RT_USED_CHECK_DENIED = 1 << 13,  /* the program only asked, and the answer was no */

    RT_USED_READ_FAILED = 1 << 14,
    RT_USED_WRITE_FAILED = 1 << 15,

    RT_USED_TEMPORARY_DIRECTORY = 1 << 16 /* made and deleted again */
};

/* In `flags` of a node in `changes`: something was here before the run. */
#define RT_CHANGE_EXISTED 1u

/* `state` of a node in `changes`. */
typedef enum rt_change {
    RT_CHANGE_NONE,
    RT_CHANGE_OPENED,  /* for reading and writing; nobody knows if it was written to */
    RT_CHANGE_WRITTEN,
    RT_CHANGE_MADE,    /* a new directory */
    RT_CHANGE_DELETED,
    RT_CHANGE_RENAMED  /* `origin` is the old path */
} rt_change;

typedef struct rt_activity {
    rt_tree used;    /* every path in the record */
    rt_tree changes; /* how the disk differs after the run */
} rt_activity;

/* Free it even if this fails. */
rt_status rt_activity_collect(rt_activity *a, const rt_record *record, rt_error *err);
/*
 * Opening a file for reading and writing is reported as two events with the same time, and `i`
 * is the first of them. That is all there is to see: later writes to an open file are not
 * reported.
 */
bool rt_is_open_for_both(const rt_record *record, size_t i);

void rt_activity_free(rt_activity *a);

#endif
