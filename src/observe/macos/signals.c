#include "signals.h"

#include <crt_externs.h>
#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <string.h>
#include <sys/event.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

/* The kernel signals a group one process after the other; the witness may come last. */
#define SAME_SIGNAL_US 20000
#define SAME_SIGNAL_STEP_US 500

static const int numbers[RT_SIGNALS] = {SIGHUP,  SIGINT,  SIGQUIT, SIGTERM, SIGUSR1, SIGUSR2,
                                        SIGALRM, SIGTSTP, SIGTTIN, SIGTTOU, SIGCONT};

struct rt_signal_counts {
    _Atomic(unsigned) of[NSIG];
};

static void do_nothing(int number) {
    (void)number;
}

/* ---- The witness ---- */

static struct rt_signal_counts *seen; /* in the witness */

static void count(int number) {
    atomic_fetch_add(&seen->of[number], 1);
}

static void set_handlers(void (*handler)(int)) {
    struct sigaction action;
    memset(&action, 0, sizeof action);
    action.sa_handler = handler;
    action.sa_flags = SA_RESTART;
    sigemptyset(&action.sa_mask);
    for (size_t i = 0; i < RT_SIGNALS; i++) sigaction(numbers[i], &action, NULL);
}

/*
 * The witness has got the arguments of Runtell and with them those of the command. A script
 * that looks with `pgrep -f` whether it is already running must not find them there.
 */
static void forget_arguments(void) {
    char **argv = *_NSGetArgv();
    for (int i = 1; i < *_NSGetArgc(); i++) memset(argv[i], 0, strlen(argv[i]));
}

/* Counts until Runtell has closed its end of the pipe, or is gone. */
static void testify(struct rt_signal_counts *counts, int end) {
    sigset_t others;
    char byte;
    seen = counts;
    forget_arguments();
    set_handlers(count);
    sigfillset(&others);
    for (size_t i = 0; i < RT_SIGNALS; i++) sigdelset(&others, numbers[i]);
    sigprocmask(SIG_SETMASK, &others, NULL);
    while (read(end, &byte, 1) < 0 && errno == EINTR) continue;
    _exit(0);
}

static void start_witness(rt_signals *s) {
    int ends[2];
    sigset_t all, before;
    void *shared = mmap(NULL, sizeof *s->counts, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON,
                        -1, 0);
    if (shared == MAP_FAILED) return;
    if (pipe(ends) != 0) {
        munmap(shared, sizeof *s->counts);
        return;
    }
    sigfillset(&all);
    sigprocmask(SIG_BLOCK, &all, &before); /* so that it does not miss any */
    pid_t pid = fork();
    if (pid == 0) {
        close(ends[1]);
        testify(shared, ends[0]);
    }
    sigprocmask(SIG_SETMASK, &before, NULL);
    close(ends[0]);
    if (pid < 0) {
        close(ends[1]);
        munmap(shared, sizeof *s->counts);
        return;
    }
    fcntl(ends[1], F_SETFD, FD_CLOEXEC);
    s->witness = pid;
    s->end = ends[1];
    s->counts = shared;
}

/* Whether the witness has got it since the last time we asked. */
static bool witness_has(rt_signals *s, int number) {
    unsigned now = s->counts ? atomic_load(&s->counts->of[number]) : 0;
    if (now == s->known[number]) return false;
    s->known[number] = now;
    return true;
}

/* ---- For Runtell ---- */

void rt_signals_open(rt_signals *s, int queue) {
    struct sigaction action;
    struct kevent change;
    memset(s, 0, sizeof *s);
    sigemptyset(&s->early);
    memset(&action, 0, sizeof action);
    action.sa_handler = do_nothing;
    action.sa_flags = SA_RESTART;
    sigemptyset(&action.sa_mask);
    start_witness(s);
    for (size_t i = 0; i < RT_SIGNALS; i++) {
        /* Under nohup and the like the command must go on ignoring the signal. */
        if (sigaction(numbers[i], NULL, &s->before[i]) != 0) continue;
        if (s->before[i].sa_handler == SIG_IGN) continue;
        EV_SET(&change, numbers[i], EVFILT_SIGNAL, EV_ADD, 0, 0, 0);
        if (kevent(queue, &change, 1, NULL, 0, NULL) != 0) continue;
        s->taken[i] = sigaction(numbers[i], &action, NULL) == 0;
    }
    EV_SET(&change, SIGCHLD, EVFILT_SIGNAL, EV_ADD, 0, 0, 0);
    kevent(queue, &change, 1, NULL, 0, NULL);
}

void rt_signals_close(rt_signals *s) {
    for (size_t i = 0; i < RT_SIGNALS; i++) {
        if (s->taken[i]) sigaction(numbers[i], &s->before[i], NULL);
        s->taken[i] = false;
    }
    if (!s->witness) return;
    close(s->end);
    while (waitpid(s->witness, NULL, 0) < 0 && errno == EINTR) continue;
    munmap(s->counts, sizeof *s->counts);
    s->counts = NULL;
    s->witness = 0;
}

void rt_signals_pass_on(rt_signals *s, int number, pid_t child) {
    for (int waited = 0; waited < SAME_SIGNAL_US; waited += SAME_SIGNAL_STEP_US) {
        if (witness_has(s, number)) return;
        if (!s->witness) break;
        usleep(SAME_SIGNAL_STEP_US);
    }
    kill(child, number);
}

void rt_signals_keep(rt_signals *s, int number) {
    sigaddset(&s->early, number);
}

void rt_signals_pass_on_kept(rt_signals *s, pid_t child) {
    for (size_t i = 0; i < RT_SIGNALS; i++) {
        if (sigismember(&s->early, numbers[i]) != 1) continue;
        witness_has(s, numbers[i]); /* or the next one would be taken for this one */
        kill(child, numbers[i]);
    }
}
