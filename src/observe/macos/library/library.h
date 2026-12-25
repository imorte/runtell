/*
 * The library that is loaded into observed programs.
 *
 * It replaces functions of the system library with ones that call the original and
 * then report. dyld applies this to every call in the process, also to those that
 * libc makes itself, but not to calls from this library. So hooks sit on the
 * functions closest to the kernel: fopen needs none, because it calls open.
 *
 * Rules for everything in here: call the original with exactly what the program
 * passed, look at its arguments only once the kernel has accepted them, leave errno
 * as the original set it, no heap, no locks, no descriptors left open.
 */
#ifndef RUNTELL_MACOS_LIBRARY_H
#define RUNTELL_MACOS_LIBRARY_H

#include "plan.h"
#include "runtell/event.h"

#include <stdint.h>

#define RT_INTERPOSE(hook, original)                                                    \
    __attribute__((used, section("__DATA,__interpose"))) static const struct {          \
        const void *with, *what;                                                        \
    } interpose_##hook = {(const void *)(uintptr_t)(hook), (const void *)(uintptr_t)(original)}

/* False before the library is set up, without a session, and inside a quiet call. */
bool rt_observing(void);

/*
 * Between these two nothing this thread does is reported: for functions that make
 * several calls to do one thing. They nest.
 */
void rt_quiet_begin(void);
void rt_quiet_end(void);

/* Fills in the process and the time unless they are set. Preserves errno. */
void rt_emit(rt_event *event);

/* Reports a child that runs the same program, from either side of the fork. */
void rt_report_fork(uint64_t child, uint64_t parent, uint64_t time_us);

/* The program found out something about a path. `error` is 0 or errno. In files.c. */
void rt_report_probe(const char *path, int error);

/* Only starts are of interest in runtell-start, not what it looks at. */
bool rt_is_starter(void);

/* For starting programs. False if Runtell has ended and removed the session. */
bool rt_current_session(rt_session *out);

/*
 * Asks Runtell to look how a process ends, for when nobody else may report it.
 * Waits, though not for long, until that is the case if `wait` is set.
 */
void rt_ask_for_watch(uint64_t pid, bool wait);

/* Path behind `path` as seen from `fd`; `path` itself if it is absolute. NULL if unknown. */
const char *rt_locate(int fd, const char *path, char buffer[RT_PATH_SIZE]);

#endif
