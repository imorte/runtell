/* Whether a program can get our library without noticing. When in doubt it does not. */
#ifndef RUNTELL_LINUX_LIBRARY_H
#define RUNTELL_LINUX_LIBRARY_H

#include "stack.h"

#include <limits.h>

typedef struct rt_library {
    char path[PATH_MAX]; /* empty if there is none */
    bool for_everyone;   /* every user can read it */
    char *rights;        /* what we ourselves may do, see library.c */
    char *label;
} rt_library;

/* `directory` as in rt_run_options. */
void rt_library_find(rt_library *library, const char *directory);

/* `stack` is that of the program that the process starts. */
bool rt_library_fits(const rt_library *library, pid_t pid, const rt_stack *stack, bool own_view);

#endif
