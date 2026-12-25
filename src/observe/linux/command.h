/* Finding the command and starting it. */
#ifndef RUNTELL_LINUX_COMMAND_H
#define RUNTELL_LINUX_COMMAND_H

#include "tracer.h"

#include "runtell/error.h"

#include <signal.h>
#include <stdnoreturn.h>

typedef struct rt_command {
    const char *const *argv;
    const char **script_argv; /* the same for /bin/sh, for a script without #! */

    /* Where it may be, in the order to try. NULL-terminated. */
    char **paths;

    /* The one that should work, or NULL. */
    const char *path;
} rt_command;

rt_status rt_command_find(rt_command *c, const char *const *argv, rt_error *err);
void rt_command_free(rt_command *c);

/*
 * True if the program gets privileges from its file, like sudo, and would not get
 * them when observed.
 */
bool rt_command_needs_privileges(const rt_command *c);

typedef struct rt_start {
    const rt_command *command;
    rt_shared *shared;
    const struct sock_fprog *filter;
    pid_t tracer;
    int link;     /* to the tracer, -1 to start without one */
    int failure;  /* gets errno as an int if the command cannot be started */
    sigset_t signals;             /* to restore: blocked signals */
    struct sigaction child_action; /* to restore: what SIGCHLD does */
} rt_start;

/* Runs in the new process and becomes the command. */
noreturn void rt_command_run(const rt_start *s);

/* Turns `error`, the errno from above, into a message. */
rt_status rt_command_failed(const rt_command *c, int error, rt_error *err);

#endif
