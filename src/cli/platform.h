/* What the program needs from the system. One implementation for Unix, one for Windows. */
#ifndef RUNTELL_PLATFORM_H
#define RUNTELL_PLATFORM_H

#include "paths.h"

#include "runtell/error.h"

#include <stdbool.h>
#include <stdio.h>

/* As in the header of a record. */
const char *rt_os_name(void);
const char *rt_arch_name(void);

/*
 * The current directory, or NULL if it has none. This and the other strings here are UTF-8 and freed by
 * the caller.
 */
char *rt_current_directory(void);

/* The home, project and temporary directories, under all names they are known by. */
void rt_find_places(rt_paths *paths);

/* `<directory of this program>/../lib/runtell`, or NULL. */
char *rt_library_directory(void);

/*
 * From now on Ctrl+C is for the command only. The command itself must not inherit this,
 * so signals are caught and not ignored.
 */
void rt_hold_signals(void);

/* A new directory that only the user can look into. */
rt_status rt_session_create(char **directory, rt_error *err);

/* Deletes it with everything inside. Returns false if something is left. */
bool rt_session_remove(const char *directory);

/*
 * A file that only the user can read. It is written under another name and appears under
 * its own only once it is complete.
 */
typedef struct rt_private_file {
    FILE *file;
    char *path;
    char *temporary; /* NULL when writing straight to something like /dev/stdout */
} rt_private_file;

rt_status rt_private_file_open(rt_private_file *f, const char *path, rt_error *err);

/* Must follow a successful open. If `keep` is false, no trace of the file remains. */
rt_status rt_private_file_close(rt_private_file *f, bool keep, rt_error *err);

/*
 * Prepares a stream for the summary and says whether to use colours. Call
 * rt_terminal_end when done.
 */
bool rt_terminal_begin(FILE *stream);
void rt_terminal_end(void);

#endif
