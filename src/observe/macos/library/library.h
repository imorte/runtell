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
#include <sys/socket.h>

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

/*
 * Around every call that changes the disk: if the process ends before the call could be
 * reported, the record says that something is missing. Preserve errno.
 */
void *rt_change_begin(void);
void rt_change_end(void *mark);

/* Fills in the process and the time unless they are set. Preserves errno. */
void rt_emit(rt_event *event);

/* Reports a child that runs the same program, from either side of the fork. */
void rt_report_fork(uint64_t child, uint64_t parent, uint64_t time_us);

/*
 * Admits that something was missed: a combination of rt_lost. Once per process and
 * combination, because a program that does it once tends to do it all the time.
 */
void rt_report_lost(unsigned lost);

/* The program found out something about a path. `error` is 0 or errno. In files.c. */
void rt_report_probe(const char *path, int error);

/* What we know before a call. Has to be passed on to a function that reports the result. */
typedef struct rt_change {
    rt_existed existed;
    void *mark; /* see rt_change_begin */
    bool swaps; /* two files change places */
} rt_change;

rt_change rt_before_change(rt_existed existed);
rt_existed rt_look_before_open(int dir, const char *path, int flags);
rt_change rt_before_open(int dir, const char *path, int flags);
rt_change rt_before_rename(int to_dir, const char *to, unsigned flags);

/* What a direct system call did, for syscalls.c. In files.c. */
void rt_report_file(rt_change change, rt_file_op op, int fd, const char *path, int error);
void rt_report_open(rt_change change, int fd, int dir, const char *path, int flags);
void rt_report_listing(int fd);
void rt_report_rename(rt_change change, int from_dir, const char *from, int to_dir,
                      const char *to, int error);

/* A file that the system opens for a new program. The path is absolute. */
void rt_report_open_for(uint64_t proc, uint64_t time_us, const char *path, int flags, int error,
                        rt_existed existed);

/* The same in processes.c: the hooks themselves, and the end of a child. */
int rt_hook_bind(int fd, const struct sockaddr *address, socklen_t length);
int rt_hook_execve(const char *path, char *const *argv, char *const *envp);
void rt_hook_exit(int code) __attribute__((noreturn));
void rt_report_waited(pid_t pid, int status);

/* For starting programs. False if Runtell has ended and removed the session. */
bool rt_current_session(rt_session *out);

/*
 * Whether a path belongs to Runtell: nothing that the program would find without us.
 * macOS looks around next to a program when it starts, so for a copy we do see that.
 */
bool rt_is_own_path(const char *path);

/* Asks Runtell to look how a process ends, for when nobody else may report it. */
void rt_ask_for_watch(uint64_t pid);

/*
 * Path behind `path` as seen from `fd`; `path` itself if it is absolute. NULL if the
 * system cannot tell, for one because it is longer than PATH_MAX; reports that as lost.
 * Afterwards give back the buffer, which can be NULL.
 */
const char *rt_locate(int fd, const char *path, char **buffer);

#endif
