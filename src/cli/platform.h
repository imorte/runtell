/* What the program needs from the system. One implementation for Unix, one for Windows. */
#ifndef RUNTELL_PLATFORM_H
#define RUNTELL_PLATFORM_H

#include "contents.h"
#include "paths.h"

#include "runtell/error.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

/* As in the header of a record. */
const char *rt_os_name(void);
const char *rt_arch_name(void);

/*
 * The current directory, or NULL if it has none. This and the other strings here are UTF-8
 * and freed by the caller.
 */
char *rt_current_directory(void);

/* The home, project and temporary directories, under all names they are known by. */
void rt_find_places(rt_paths *paths);

/* `<directory of this program>/../lib/runtell`, or NULL. */
char *rt_library_directory(void);

/*
 * Everybody can see the arguments of a running program with `ps`. Returns a copy to work
 * with and wipes the original, except for the name of the program.
 */
char **rt_take_arguments(int argc, char **argv);

/*
 * From now on Ctrl+C is for the command only. The command itself must not inherit this,
 * so signals are caught and not ignored.
 */
void rt_hold_signals(void);

/*
 * Files that live as long as a run, in the temporary directory. Only the user can look into
 * them:
 *
 *   runtell-XXXXXX/              `path`
 *     runtell.lock               locked while Runtell lives
 *     session/                   `directory`, empty, for the observer
 */
typedef struct rt_session {
    char *path;
    char *directory;
    intptr_t lock; /* a descriptor or a handle */
} rt_session;

/*
 * Also deletes what earlier runs have left behind because they were killed: such files hold
 * arguments before secrets were hidden in them. That is not worth waiting for, so it stops
 * after a moment, and it never fails.
 */
rt_status rt_session_create(rt_session *session, rt_error *err);

/* Deletes everything and frees the strings. Returns false if something is left. */
bool rt_session_remove(rt_session *session);

/*
 * The size of a file, and a fingerprint of what is in it unless `hash` is NULL, see
 * rt_content_fingerprint. False if it cannot be read or is not an ordinary file: a pipe is not
 * even opened, and a file that is only in the cloud is not downloaded.
 */
bool rt_measure_file(const char *path, bool whole, uint64_t *size, char *hash);

/*
 * The command has ended. From now on a closed pipe or a file size limit must not kill us:
 * they give an error that can be reported. Must not be called earlier, because the command
 * would inherit it.
 */
void rt_survive_write_errors(void);

/* Whether both paths lead to the same file, however they are written. False if one is not there. */
bool rt_is_same_file(const char *a, const char *b);

/*
 * Where a record goes. An ordinary file can be read only by the user, is written under
 * another name and appears under its own only once it is complete. A pipe, a terminal or
 * something like /dev/stdout stays open from the check on: opening it again could block for
 * ever or erase what the command has written.
 */
typedef struct rt_output {
    FILE *file;      /* open for writing after rt_output_open */
    char *path;      /* NULL if it is not an ordinary file */
    char *temporary;
} rt_output;

/* Finds out before the command runs whether its record can be written. */
rt_status rt_output_check(rt_output *o, const char *path, rt_error *err);
rt_status rt_output_open(rt_output *o, rt_error *err);

/*
 * Must follow a successful check. If `keep` is false, no trace of the file remains, and
 * rt_output_open need not have been called.
 */
rt_status rt_output_close(rt_output *o, bool keep, rt_error *err);

/*
 * Prepares a stream for the summary and says whether to use colours. Call
 * rt_terminal_end when done.
 */
bool rt_terminal_begin(FILE *stream);
void rt_terminal_end(void);

#endif
