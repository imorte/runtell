#include "signals.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/signalfd.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* Enough to send a signal to every member of a group, or to one member and then to all. */
#define MOMENT_MS 20

#define BIT(signal) ((rt_signal_set)1 << ((signal)-1))
#define STOPS (BIT(SIGSTOP) | BIT(SIGTSTP) | BIT(SIGTTIN) | BIT(SIGTTOU))

static const rt_signal_set all = ~(rt_signal_set)0;

static void set_mask(const rt_signal_set *set, rt_signal_set *old) {
    syscall(SYS_rt_sigprocmask, SIG_SETMASK, set, old, sizeof *set);
}

static void pause_ms(long ms) {
    const struct timespec t = {0, ms * 1000000};
    nanosleep(&t, NULL);
}

/* ---- Processes of our own ---- */

/* The new process ends with this one and keeps no file open. */
static pid_t fork_helper(void) {
    pid_t parent = getpid(), pid = fork();
    if (pid != 0) return pid > 0 ? pid : 0;
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    if (getppid() != parent) _exit(0);
#ifdef SYS_close_range
    syscall(SYS_close_range, 0u, ~0u, 0u);
#endif
    return -1;
}

static void end_helper(pid_t pid) {
    if (pid <= 0) return;
    kill(pid, SIGKILL);
    while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {
    }
}

/* Reads a field of /proc/<pid>/status. */
static bool read_status(pid_t pid, const char *field, char *value, size_t size) {
    char name[32], line[256];
    size_t length = strlen(field);
    bool found = false;
    snprintf(name, sizeof name, "/proc/%d/status", (int)pid);
    FILE *f = fopen(name, "re");
    if (!f) return false;
    while (!found && fgets(line, sizeof line, f)) {
        found = strncmp(line, field, length) == 0;
        if (found) snprintf(value, size, "%s", line + length);
    }
    fclose(f);
    return found;
}

/*
 * A signal does not tell whether it was sent to one process or to a whole group. The
 * witness answers that. It is in our group, nobody knows it, and it never takes a signal:
 * whatever waits for it was sent to the group. The command itself cannot be asked. It may
 * have taken the signal already, in ways that a tracer does not see.
 */
static pid_t start_witness(void) {
    pid_t pid = fork_helper();
    while (pid < 0) pause();
    return pid;
}

static rt_signal_set seen_by(pid_t witness) {
    char text[32];
    if (!witness || !read_status(witness, "ShdPnd:", text, sizeof text)) return 0;
    return strtoull(text, NULL, 16);
}

/* Starts over with one that has seen nothing. Returns the old one. */
static pid_t replace_witness(rt_signals *s) {
    pid_t old = s->witness;
    s->witness = start_witness();
    return old;
}

/* ---- Holding ---- */

bool rt_signals_hold(rt_signals *s) {
    struct sigaction action = {.sa_handler = SIG_DFL};
    set_mask(&all, &s->old_mask);
    sigaction(SIGCHLD, &action, &s->old_child); /* if it is ignored, waitpid fails */
    s->fd = (int)syscall(SYS_signalfd4, -1, &all, sizeof all, SFD_CLOEXEC | SFD_NONBLOCK);
    if (s->fd >= 0) {
        s->witness = start_witness();
        return true;
    }
    int error = errno;
    rt_signals_release(s);
    errno = error;
    return false;
}

void rt_signals_release(rt_signals *s) {
    const struct timespec now = {0, 0};
    end_helper(s->witness);
    s->witness = 0;
    while (syscall(SYS_rt_sigtimedwait, &all, NULL, &now, sizeof all) > 0) {
    }
    sigaction(SIGCHLD, &s->old_child, NULL);
    set_mask(&s->old_mask, NULL);
    if (s->fd >= 0) close(s->fd);
    s->fd = -1;
}

void rt_signals_restore_for_command(const rt_signals *s) {
    struct sigaction action;
    sigaction(SIGCHLD, &s->old_child, NULL);
    /* A signal must not run Runtell's handlers here. Ignored ones stay ignored. */
    for (int signal = 1; signal < NSIG; signal++) {
        if (sigaction(signal, NULL, &action) != 0 || action.sa_handler == SIG_IGN) continue;
        memset(&action, 0, sizeof action);
        sigaction(signal, &action, NULL);
    }
    set_mask(&s->old_mask, NULL);
}

/* ---- Passing on ---- */

typedef struct arrived {
    rt_signal_set sent;   /* by some process */
    rt_signal_set system; /* by the system: from the terminal, or about us */
    bool any;             /* something that the witness may have got as well */
} arrived;

/* As the system does it: continuing makes it forget earlier stops, and the other way. */
static void add(rt_signal_set *set, int signal) {
    if (signal == SIGCONT) *set &= ~STOPS;
    if (BIT(signal) & STOPS) *set &= ~BIT(SIGCONT);
    *set |= BIT(signal);
}

static void take(rt_signals *s, arrived *a, pid_t command, pid_t helper) {
    struct signalfd_siginfo info;
    while (read(s->fd, &info, sizeof info) == (ssize_t)sizeof info) {
        int signal = (int)info.ssi_signo;
        pid_t sender = (pid_t)info.ssi_pid;
        bool from_system = info.ssi_code > 0;
        if (from_system) add(&a->system, signal);
        if (!from_system || signal != SIGCHLD) a->any = true;
        /* What the command sends is for its group or its parent, never for itself. */
        if (!from_system && (!sender || (sender != command && sender != helper))) {
            add(&a->sent, signal);
        }
    }
}

rt_signal_set rt_signals_before_command(rt_signals *s) {
    arrived a = {0, 0, false};
    take(s, &a, 0, 0);
    if (a.any) end_helper(replace_witness(s));
    return (a.sent | a.system) & ~BIT(SIGCHLD);
}

rt_signal_set rt_signals_for_command(rt_signals *s, pid_t command, pid_t helper) {
    arrived a = {0, 0, false};
    take(s, &a, command, helper);
    if (!a.any) return 0;
    pause_ms(MOMENT_MS);
    if (!s->witness || seen_by(s->witness)) {
        /* In this order nothing that arrives meanwhile is missed or counted twice. */
        pid_t old = replace_witness(s);
        take(s, &a, command, helper);
        a.sent &= ~seen_by(old);
        end_helper(old);
    } else {
        take(s, &a, command, helper);
    }
    /* We set no timer. This one is from before Runtell started, meant for the command. */
    return a.sent | (a.system & BIT(SIGALRM));
}

void rt_signals_send(rt_signal_set set, pid_t command) {
    for (int signal = 1; signal <= 64; signal++) {
        if (set & BIT(signal)) kill(command, signal);
    }
}

/* ---- Stopping ---- */

static bool is_stopped(pid_t pid) {
    char state[32];
    if (!read_status(pid, "State:\t", state, sizeof state)) return false;
    return state[0] == 'T' || state[0] == 't'; /* the second one: while it is traced */
}

/* Whoever continues the command may not know about Runtell, so somebody has to watch. */
void rt_signals_stop_with(pid_t command) {
    if (!is_stopped(command)) return;
    pid_t runtell = getpid(), watcher = fork_helper();
    if (watcher < 0) {
        setsid();
        while (is_stopped(command) || !is_stopped(runtell)) pause_ms(MOMENT_MS);
        kill(runtell, SIGCONT);
        _exit(0);
    }
    if (!watcher) return;
    kill(runtell, SIGSTOP);
    end_helper(watcher);
}
