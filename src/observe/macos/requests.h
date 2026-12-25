/*
 * What Runtell does while the command runs: it waits for signals, for the end of
 * processes, and for requests from observed programs, see channel.h.
 *
 * A process asks to be watched if nobody else can report how it ends: it cannot do that
 * itself, or its parent cannot be observed.
 */
#ifndef RUNTELL_MACOS_REQUESTS_H
#define RUNTELL_MACOS_REQUESTS_H

#include "runtell/error.h"
#include "signals.h"
#include "support.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

typedef struct rt_exit {
    pid_t pid;
    int status; /* as from waitpid */
    uint64_t time_us;
} rt_exit;

typedef struct rt_requests {
    int queue;
    int directory;
    char path[RT_PATH_SIZE];
    const char *session_dir;
    const char *library;
    rt_signals *signals;
    rt_exit *exits; /* in order of time */
    size_t count, capacity;
} rt_requests;

/* The strings stay in use until rt_requests_close, which is also allowed after a failure. */
rt_status rt_requests_open(rt_requests *r, const char *session_dir, const char *library,
                           rt_signals *signals, rt_error *err);
void rt_requests_close(rt_requests *r);

/* False if the process has already ended. */
bool rt_requests_watch(rt_requests *r, pid_t pid);

/*
 * Handles what has happened, waiting for at most `timeout_us`. Passes signals on to
 * `child`, or keeps them if it is 0. True if `child` has ended, with its status, or stopped; the
 * caller still has to wait for it.
 */
bool rt_requests_step(rt_requests *r, pid_t child, int64_t timeout_us, int *status);

#endif
