/*
 * Copies of system tools that can be observed.
 *
 * macOS keeps our library out of its own programs because of their signature. A copy
 * with an ad hoc signature is the same program without that protection. Runtell makes
 * one in the session directory when a tool is needed for the first time; it gets
 * exactly the arguments that the original would have got.
 */
#ifndef RUNTELL_MACOS_COPY_H
#define RUNTELL_MACOS_COPY_H

#include "support.h"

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

/* For Runtell: makes the copy and tries it out. False if it does not work here. */
bool rt_copy_make(const char *session_dir, const char *library, const char *source);

/* The source with that name, or NULL. */
const char *rt_copy_source_named(const char *name);

#endif
