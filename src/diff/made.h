/*
 * Names that a run has made up: logs with a date, temporary directories, caches with a number.
 * They are different every time, and that means nothing.
 *
 * A program cannot open a file with a random name that it has not made or found in a list. So
 * only the names of files that the run itself has made are looked at. `libssl.so.3` and
 * `libssl.so.1.1` stay two different libraries.
 */
#ifndef RUNTELL_MADE_H
#define RUNTELL_MADE_H

#include "map.h"
#include "text.h"
#include "tree.h"

#include "runtell/record.h"

#include <stdbool.h>

typedef struct rt_made {
    rt_tree tree; /* what the run has made; `origin` of a node is the pattern of its name */
    rt_map names; /* hash of a name with a pattern -> index in `patterns` */
    const char **patterns;
    size_t pattern_count;
    size_t pattern_capacity;
    rt_map ports; /* of this computer, chosen by the system for the run */
    long day;     /* when the run was, or -1 */
    bool failed;
} rt_made;

/* Free it even if this fails. */
rt_status rt_made_collect(rt_made *made, const rt_record *record, rt_error *err);
void rt_made_free(rt_made *made);

/*
 * Finds names that only look made up next to those of the other run: "cmTC_f3a86" in one and
 * "cmTC_8d5d2" in the other, in the same directory.
 */
rt_status rt_made_match(rt_made *a, rt_made *b, rt_error *err);

/* $TMP, /tmp. The path itself or anything below. */
bool rt_is_temporary_place(const char *path);

/* Whether the run has made this file or directory, or one above it. */
bool rt_made_by_run(const rt_made *made, const char *path);

/*
 * Appends the path or the argument with a pattern instead of each name that was made up:
 * "$PROJECT/logs/run-#-#-#.log". Two of them with the same pattern count as the same. Returns
 * false if there was nothing to replace.
 */
bool rt_made_path(const rt_made *made, const char *path, rt_text *out);
bool rt_made_argument(const rt_made *made, const char *argument, rt_text *out);

/*
 * Appends an argument with a pattern instead of what looks random, long numbers, and dates from
 * about when the run was. `--retries=3` and `--since=2020-01-01` are no accident. With `numbers`
 * all of them are, for commands such as `kill`.
 */
void rt_made_loosely(const rt_made *made, const char *argument, bool numbers, rt_text *out);

bool rt_made_port(const rt_made *made, int port);

/*
 * Appends the pattern of a name: `#` for a number, `*` for characters that look random.
 * In a directory for temporary files everything long does. False if nothing does. For tests.
 */
bool rt_made_pattern(const char *name, size_t length, bool temporary, rt_text *out);

#endif
