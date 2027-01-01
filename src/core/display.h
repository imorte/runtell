/* How things from a record look on the screen. Everything here is safe to print. */
#ifndef RUNTELL_DISPLAY_H
#define RUNTELL_DISPLAY_H

#include "text.h"
#include "tree.h"

#include <stdint.h>

#define RT_NO_LIMIT ((size_t)-1)

/* The project directory becomes `.`. A directory gets a slash at the end. */
void rt_show_path(rt_text *out, const char *path, bool directory);

/*
 * Shows a string from a record as it is, but with secrets hidden: a record that somebody sends
 * can have been made by any program.
 */
void rt_show_string(rt_text *out, const char *s);

/* The same, cut off after `columns` characters. */
void rt_show_shortened(rt_text *out, const char *s, size_t columns);

/*
 * The value of a variable, cut off as well. Often only the name, which has `length` characters,
 * tells that it is a secret.
 */
void rt_show_value(rt_text *out, const char *name, size_t length, const char *value,
                   size_t columns);

/* The last name in a path. */
const char *rt_base_name(const char *path);

/* Mask the whole path before dropping its directories. */
void rt_show_base_name(rt_text *out, const char *path);

/*
 * Shows a command as one would type it, cut off after `columns` characters. `name`
 * replaces the first argument if it is not NULL.
 */
void rt_show_command(rt_text *out, const char *name, const char *const *argv, size_t columns);

/* "97 ms", "3.4 s", "2 min 5 s" */
void rt_show_duration(rt_text *out, uint64_t microseconds);

/* "exit code 1" or "killed by SIGKILL". `signal` is NULL if there was none. */
void rt_show_exit(rt_text *out, int64_t code, const char *signal);

/* "1 file", "2 files". `many` is NULL if it is `one` with an "s". */
void rt_show_count(rt_text *out, size_t count, const char *one, const char *many);

/*
 * Shows the files in a tree in at most `lines` lines, putting files that are near each
 * other together: "./dist/ (12 files)". Each line starts with `prefix`. Returns how many
 * lines there are, which does not matter with RT_NO_LIMIT.
 *
 * Files are the nodes with RT_SHOW_FILE. RT_SHOW_WHOLE is for directories that are never
 * taken apart. A node with RT_SHOW_ALONE has a line of its own as long as there is one left.
 * After those come the ones with RT_SHOW_KNOWN, nearest to the top first; they share a line
 * only with their variants: "./.mocharc.* (6 variants)". `one` and `many` are what to call
 * the files, as in rt_show_count.
 */
enum { RT_SHOW_FILE = 1, RT_SHOW_WHOLE = 2, RT_SHOW_ALONE = 4, RT_SHOW_KNOWN = 8 };
size_t rt_show_files(rt_text *out, rt_tree *files, const char *prefix, const char *one,
                     const char *many, size_t lines);

#endif
