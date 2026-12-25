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
#define SAME_SIGNAL_US 10000
#define ANSWER_TIMEOUT_US 1000000
#define STEP_US 200

static const int numbers[RT_SIGNALS] = {SIGHUP,  SIGINT,  SIGQUIT, SIGTERM, SIGUSR1, SIGUSR2,
                                        SIGALRM, SIGTSTP, SIGTTIN, SIGTTOU, SIGCONT};

struct rt_signal_counts {
    _Atomic(unsigned) of[NSIG];
    _Atomic(unsigned) answers;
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

/*
 * Counts until Runtell has closed its end of the pipe, or is gone. Answers every byte: by
 * then it has also counted all signals that were waiting for it to run.
 */
static void testify(struct rt_signal_counts *counts, int end) {
    sigset_t others;
    char byte;
    seen = counts;
    forget_arguments();
    set_handlers(count);
    sigfillset(&others);
    for (size_t i = 0; i < RT_SIGNALS; i++) sigdelset(&others, numbers[i]);
    sigprocmask(SIG_SETMASK, &others, NULL);
    for (;;) {
        ssize_t n = read(end, &byte, 1);
        if (n == 1) atomic_fetch_add(&counts->answers, 1);
        else if (n == 0 || errno != EINTR) _exit(0);
    }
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
    fcntl(ends[1], F_SETNOSIGPIPE, 1);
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

/* On a busy machine it can take long until the witness runs at all. */
static void wait_for_witness(rt_signals *s) {
    unsigned before = atomic_load(&s->counts->answers);
    if (write(s->end, "", 1) != 1) return;
    for (int waited = 0; waited < ANSWER_TIMEOUT_US; waited += STEP_US) {
        if (atomic_load(&s->counts->answers) != before) return;
        usleep(STEP_US);
    }
}

/* ---- For Runtell ---- */

void rt_signals_open(rt_signals *s, int queue) {
    struct sigaction action;
    struct kevent change;
    memset(s, 0, sizeof *s);
    s->queue = queue;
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
    if (s->witness) {
        for (int waited = 0; waited < SAME_SIGNAL_US; waited += STEP_US) {
            if (witness_has(s, number)) return;
            usleep(STEP_US);
        }
        wait_for_witness(s);
        if (witness_has(s, number)) return;
    }
    kill(child, number);
}

void rt_signals_stop(rt_signals *s) {
    static const int stops[] = {SIGTSTP, SIGTTIN, SIGTTOU};
    raise(SIGSTOP);
    for (size_t i = 0; i < sizeof stops / sizeof *stops; i++) {
        struct kevent change[2];
        EV_SET(&change[0], stops[i], EVFILT_SIGNAL, EV_DELETE, 0, 0, 0);
        EV_SET(&change[1], stops[i], EVFILT_SIGNAL, EV_ADD, 0, 0, 0);
        if (kevent(s->queue, &change[0], 1, NULL, 0, NULL) == 0) {
            kevent(s->queue, &change[1], 1, NULL, 0, NULL);
        }
    }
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
