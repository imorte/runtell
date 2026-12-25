/*
 * Signals while the command runs. It has our terminal and our process group, so it gets
 * most signals itself. Those that were sent to Runtell alone are passed on.
 */
#ifndef RUNTELL_LINUX_SIGNALS_H
#define RUNTELL_LINUX_SIGNALS_H

#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

/* The system's own form of sigset_t. The C library hides two signals. */
typedef uint64_t rt_signal_set;

typedef struct rt_signals {
    int fd;        /* becomes readable when a signal arrives */
    pid_t witness; /* gets the signals that go to the whole group, 0: none */
    rt_signal_set old_mask;
    struct sigaction old_child; /* what SIGCHLD did */
} rt_signals;

/* Blocks everything, so that nothing can end or stop Runtell but SIGKILL and SIGSTOP. */
bool rt_signals_hold(rt_signals *s);

/* Forgets what has arrived in the meantime and restores the old state. */
void rt_signals_release(rt_signals *s);

/* In the new process that becomes the command. */
void rt_signals_restore_for_command(const rt_signals *s);

/*
 * What arrived before the command existed. It could not get any of it, so all of it has
 * to be passed on.
 */
rt_signal_set rt_signals_before_command(rt_signals *s);

/*
 * What arrived now and has to be passed on. Takes a moment if there may be something.
 * `helper` is a process of ours whose signals do not count, or 0.
 */
rt_signal_set rt_signals_for_command(rt_signals *s, pid_t command, pid_t helper);

void rt_signals_send(rt_signal_set set, pid_t command);

/*
 * The command was stopped and there is no tracer that would notice when it continues:
 * stops Runtell for as long.
 */
void rt_signals_stop_with(pid_t command);

#endif
