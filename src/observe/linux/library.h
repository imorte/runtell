/* Whether a program can get our library without noticing. When in doubt it does not. */
#ifndef RUNTELL_LINUX_LIBRARY_H
#define RUNTELL_LINUX_LIBRARY_H

#include "stack.h"

#include "runtell/error.h"

#include <limits.h>

typedef struct rt_library {
    char path[PATH_MAX]; /* empty if there is none */
    char *unusable;      /* its path if no program can load it, until that is reported */
    bool copied;         /* it is a copy in the session directory, gone after the run */
    bool for_everyone;   /* every user can read it */
    char *rights;        /* what we ourselves may do, see library.c */
    char *label;
} rt_library;

/*
 * Fails if the file is not there at all: then Runtell was not installed completely, and
 * without a word the names of hosts would be missing everywhere.
 */
rt_status rt_library_check(const char *directory, rt_error *err);

/* The directories as in rt_run_options. */
void rt_library_find(rt_library *library, const char *directory, const char *session_dir);

/* `stack` is that of the program that the process starts. */
bool rt_library_fits(const rt_library *library, pid_t pid, const rt_stack *stack, bool own_view);

#endif
