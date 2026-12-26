/*
 * Changes the order in which the tracer hears about threads. The system does not promise
 * any, but the unusual ones come up only once in thousands of runs. Linked into a second
 * `observe` in place of waitpid.
 *
 * RUNTELL_TEST_ORDER:
 *   parent-last   a parent tells about its child after the child has ended
 *   parent-first  a child is not heard of before its parent has told about it
 *   random        any order
 * RUNTELL_TEST_KILL: `child` kills every new process before it is heard of, `parent` kills
 * every process that has started another one before it can tell, `both` does both.
 * RUNTELL_TEST_END=unseen: nobody hears that a thread is about to end, only that it has.
 */
#include <errno.h>
#include <linux/ptrace.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

pid_t __real_waitpid(pid_t pid, int *status, int options);
pid_t __wrap_waitpid(pid_t pid, int *status, int options);

/* A status waits no longer than this, so that programs that need each other go on. */
#define PATIENCE_MS 20

typedef struct held {
    pid_t tid;
    int status;
    pid_t child; /* that this tells about, or 0 */
    long since_ms;
} held;

#define MAX_HELD 4096
#define MAX_TID (1 << 22)

static held list[MAX_HELD];
static size_t count;
static bool end_held; /* one of them is the end of a thread */
static unsigned char known[MAX_TID + 1]; /* bits: heard of, told about by a parent, ended */

enum { HEARD = 1, TOLD = 2, ENDED = 4 };

static bool is(const char *variable, const char *value) {
    const char *set = getenv(variable);
    return set && strcmp(set, value) == 0;
}

static long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static bool is_process(pid_t tid) {
    return syscall(SYS_tgkill, (long)tid, (long)tid, 0L) == 0;
}

/* Takes one more status from the system. False if it was made to disappear. */
static bool hold(pid_t tid, int status) {
    unsigned event = WIFSTOPPED(status) ? (unsigned)status >> 16 : 0;
    unsigned long child = 0;
    if (event == PTRACE_EVENT_EXIT && is("RUNTELL_TEST_END", "unseen")) {
        syscall(SYS_ptrace, PTRACE_CONT, (long)tid, 0L, 0L);
        return false;
    }
    bool first = !(known[tid] & HEARD), command = first && count == 0 && !known[0];
    known[0] = 1;
    known[tid] |= HEARD;
    if (event == PTRACE_EVENT_FORK || event == PTRACE_EVENT_VFORK || event == PTRACE_EVENT_CLONE) {
        syscall(SYS_ptrace, PTRACE_GETEVENTMSG, (long)tid, 0L, &child);
        if (is("RUNTELL_TEST_KILL", "parent") || is("RUNTELL_TEST_KILL", "both")) {
            kill(tid, SIGKILL);
            return false;
        }
    }
    if (first && !command && event == PTRACE_EVENT_STOP && is_process(tid) &&
        (is("RUNTELL_TEST_KILL", "child") || is("RUNTELL_TEST_KILL", "both"))) {
        kill(tid, SIGKILL);
        return false;
    }
    if (count == MAX_HELD) abort();
    if (!WIFSTOPPED(status)) end_held = true;
    list[count++] = (held){tid, status, (pid_t)child, now_ms()};
    return true;
}

/* What was held for the same thread before has to come first. */
static bool is_next_of_thread(size_t i) {
    for (size_t k = 0; k < i; k++) {
        if (list[k].tid == list[i].tid) return false;
    }
    return true;
}

static bool may_go(size_t i) {
    const held *h = &list[i];
    if (!is_next_of_thread(i)) return false;
    if (now_ms() - h->since_ms >= PATIENCE_MS) return true;
    if (is("RUNTELL_TEST_ORDER", "parent-last")) return !h->child || known[h->child] & ENDED;
    if (is("RUNTELL_TEST_ORDER", "parent-first")) return i == 0 || known[h->tid] & TOLD;
    return true;
}

static pid_t release(size_t i, int *status) {
    held h = list[i];
    count--;
    memmove(&list[i], &list[i + 1], (count - i) * sizeof *list);
    if (h.child) known[h.child] |= TOLD;
    if (!WIFSTOPPED(h.status)) {
        known[h.tid] = ENDED;
        end_held = false;
    }
    *status = h.status;
    return h.tid;
}

static pid_t choose(int *status) {
    size_t start = 0;
    if (is("RUNTELL_TEST_ORDER", "random") && count) start = (size_t)rand() % count;
    for (size_t k = 0; k < count; k++) {
        size_t i = (start + k) % count;
        if (may_go(i)) return release(i, status);
    }
    return 0;
}

pid_t __wrap_waitpid(pid_t pid, int *status, int options) {
    static bool seeded;
    const struct timespec moment = {0, 200000};
    if (pid != -1) return __real_waitpid(pid, status, options);
    if (!seeded) srand((unsigned)getpid());
    seeded = true;
    for (;;) {
        int next;
        pid_t tid;
        /*
         * The end of a thread sets others free: its parent, or the first thread of its
         * process. What they do then is always heard of later, so it must not be held.
         */
        while (!end_held && (tid = __real_waitpid(-1, &next, options | WNOHANG)) > 0) {
            hold(tid, next);
            /* Let a few come together. */
            if (is("RUNTELL_TEST_ORDER", "random") && rand() % 4 == 0) nanosleep(&moment, NULL);
        }
        if (count == 0) {
            tid = __real_waitpid(-1, &next, options);
            if (tid <= 0) return tid; /* a timer, or nobody is left */
            hold(tid, next);
            continue;
        }
        tid = choose(status);
        if (tid) return tid;
        nanosleep(&moment, NULL);
    }
}
