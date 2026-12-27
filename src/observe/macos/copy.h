/*
 * Copies of system tools that can be observed.
 *
 * macOS keeps our library out of its own programs because of their signature. A copy
 * with an ad hoc signature is the same program without that protection. Runtell makes
 * one when a tool is needed for the first time, and keeps it for the next runs. It gets
 * exactly the arguments that the original would have got.
 */
#ifndef RUNTELL_MACOS_COPY_H
#define RUNTELL_MACOS_COPY_H

#include "support.h"

/*
 * What there can be a copy of: shells, because they start programs, env, because so many
 * scripts begin with it, and the tools that scripts use to change files.
 */
#define RT_COPY_SOURCES 20
#define RT_COPY_FILE_TOOLS 7 /* the first of them */
extern const char *const rt_copy_sources[RT_COPY_SOURCES];

/*
 * The program to copy if somebody wants to start `path`: /bin/bash for /bin/sh, which
 * only starts the shell that the system has selected. NULL for everything else.
 */
const char *rt_copy_source(const char *path);

/* The name of the copy: the last part of the path of its source. */
const char *rt_copy_name(const char *source);

/*
 * For programs: where the copy is, after asking Runtell to make it if necessary. False
 * if there is none. `runtell` is its process id: programs can outlive it, and the
 * directory as well, and must not wait then. Only uses system calls.
 */
bool rt_copy_request(const char *session_dir, uint64_t runtell, const char *source,
                     char out[RT_PATH_SIZE]);

/* For Runtell: makes the copy and tries it out, or takes the one that was kept. False if it
 * does not work here. */
bool rt_copy_make(const char *session_dir, const char *library, const char *source);

/*
 * Trying a copy takes a moment, because the system examines new programs, but it examines
 * several at the same time. A script that needs one file tool mostly needs others too. If
 * `source` is one, this begins with all of them, and rt_copy_make has less to wait for.
 */
void rt_copy_begin(const char *session_dir, const char *library, const char *source);

/* Waits for the trials that nobody has waited for. They cannot be stopped, see copy_make.c. */
void rt_copy_finish(const char *session_dir);

/* The source with that name, or NULL. */
const char *rt_copy_source_named(const char *name);

#endif
