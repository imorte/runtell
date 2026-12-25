/*
 * Signals that Runtell gets while the command runs.
 *
 * The command is in our process group. Ctrl+C, or a signal to the whole group, reaches it
 * without our help, and many programs take a second one as an order to stop at once. A
 * signal sent to Runtell alone is meant for the command and has to be passed on. The two
 * cases look the same to us, so there is a witness: a process in the same group that does
 * nothing but count the signals it gets.
 */
#ifndef RUNTELL_MACOS_SIGNALS_H
#define RUNTELL_MACOS_SIGNALS_H

#include <signal.h>
#include <stdbool.h>
#include <sys/types.h>

#define RT_SIGNALS 11

typedef struct rt_signals {
    struct sigaction before[RT_SIGNALS];
    bool taken[RT_SIGNALS];
    int queue;
    pid_t witness; /* 0 if there is none */
    int end;       /* closing it ends the witness */
    struct rt_signal_counts *counts;
    unsigned known[NSIG];
    sigset_t early; /* came before there was a command */
} rt_signals;

/* Reports signals to the kqueue. Handlers, unlike SIG_IGN, are not inherited by programs. */
void rt_signals_open(rt_signals *s, int queue);
void rt_signals_close(rt_signals *s);

void rt_signals_pass_on(rt_signals *s, int number, pid_t child);

/*
 * Stops Runtell because the command has stopped, so that the shell that has started us
 * notices. Returns when it goes on. A Ctrl+Z that we have not looked at until then is over:
 * passed on now, it would stop the command again.
 */
void rt_signals_stop(rt_signals *s);

/* Making a copy takes a moment. A Ctrl+C in that time is kept for the command. */
void rt_signals_keep(rt_signals *s, int number);
void rt_signals_pass_on_kept(rt_signals *s, pid_t child);

#endif
