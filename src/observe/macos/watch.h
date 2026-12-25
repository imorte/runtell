/*
 * Learns how processes end that are not our children, and whose parent, a shell for
 * example, cannot be observed.
 *
 * Such a process asks for it by making the directory <session>/watch/<process id>.
 * We remove that directory once we are watching.
 */
#ifndef RUNTELL_MACOS_WATCH_H
#define RUNTELL_MACOS_WATCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/syslimits.h>
#include <sys/types.h>

typedef struct rt_exit {
    pid_t pid;
    int status; /* as from waitpid */
    uint64_t time_us;
} rt_exit;

typedef struct rt_watch {
    int queue;
    int directory;
    char path[PATH_MAX];
    rt_exit *exits; /* in order of time */
    size_t count, capacity;
} rt_watch;

/* False if this is not possible. Closing is still allowed then. */
bool rt_watch_open(rt_watch *w, const char *session_dir);

/* False if the process has already ended. */
bool rt_watch_process(rt_watch *w, pid_t pid);
void rt_watch_close(rt_watch *w);

/*
 * Handles what has happened, waiting for at most `timeout_us`, or without limit if
 * it is negative. True if `child` has ended; the caller still has to wait for it.
 */
bool rt_watch_step(rt_watch *w, pid_t child, int64_t timeout_us);

#endif
