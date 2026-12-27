#include "tracer.h"
#include "remote.h"

#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/ptrace.h>
#include <linux/sched.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <sys/user.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* Long enough between opening and mapping a library, even on a busy system. */
#define HOLD_US 500000

/* How long processes that the command left behind have to finish. */
#define GRACE_US 200000

#define TICK_US 100000

/* Programs that are about to load a copy of our library get that much longer, see tick. */
#define LOADING_US 1000000

#define OPTIONS                                                                                 \
    (PTRACE_O_TRACESYSGOOD | PTRACE_O_TRACEFORK | PTRACE_O_TRACEVFORK | PTRACE_O_TRACECLONE |  \
     PTRACE_O_TRACEEXEC | PTRACE_O_TRACESECCOMP | PTRACE_O_TRACEEXIT)

/* A thread that ended before its parent has told us about it. */
typedef struct gone {
    pid_t tid;
    int status;
    bool reported; /* there is nothing left to say about it */
    struct gone *next;
} gone;

/* Everything about one run of this process. */
typedef struct session {
    rt_tracer t;
    int link;         /* to the command, -1 once it has its answer */
    bool ticking;     /* the timer runs */
    bool quiet;       /* nobody listens any more, only keep the programs running */
    uint64_t end_us;  /* when to stop listening, 0 while the command runs */
    bool interrupted; /* Runtell was stopped together with the command */
    gone *gone;
} session;

uint64_t rt_shared_now(const rt_shared *shared) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t now = (uint64_t)ts.tv_sec * 1000000 + (uint64_t)ts.tv_nsec / 1000;
    return now > shared->start_us ? now - shared->start_us : 1;
}

/* The C library has its own, incompatible idea of some requests and structures. */
static long trace(long request, pid_t tid, unsigned long address, void *data) {
    return syscall(SYS_ptrace, request, (long)tid, address, data);
}

/* If the thread has been killed in the meantime this fails, and its end is next. */
static void resume(pid_t tid, long request, int signal) {
    trace(request, tid, 0, (void *)(long)signal);
}

/*
 * A stopped thread can still be killed. Then it goes on by itself and stops once more, at
 * its end. We hear of that separately, so until then it must be left alone: what we would
 * learn is about the wrong stop, and resuming it would skip the right one.
 */
static bool is_still_at(pid_t tid, int status) {
    siginfo_t info;
    return trace(PTRACE_GETSIGINFO, tid, 0, &info) == 0 && info.si_code == status >> 8;
}

/* What the stop is about: a new thread, or a former number. False if it was killed. */
static bool get_message(pid_t tid, int status, pid_t *message) {
    unsigned long value;
    if (trace(PTRACE_GETEVENTMSG, tid, 0, &value) != 0) return false;
    *message = (pid_t)value;
    return is_still_at(tid, status); /* asked last, or it could have been killed in between */
}

/* ---- Timer ---- */

static volatile sig_atomic_t rang;

static void ring(int signal) {
    (void)signal;
    rang = 1;
}

/* Repeats, because one that comes right before waitpid does not interrupt it. */
static void set_timer(session *s, bool on) {
    if (s->ticking == on) return;
    s->ticking = on;
    struct itimerval timer = {{0, on ? TICK_US : 0}, {0, on ? TICK_US : 0}};
    setitimer(ITIMER_REAL, &timer, NULL);
}

/* ---- Threads that ended early ---- */

/*
 * Nobody will tell us any more what this was. A thread that ends together with its process
 * leaves nothing to report. But it can also have been a process that was killed.
 */
static void give_up(session *s, const gone *g) {
    if (!g->reported && WIFSIGNALED(g->status)) s->t.queue.dropped = true;
}

static bool take_gone(session *s, pid_t tid, gone *out) {
    gone **p = &s->gone;
    while (*p && (*p)->tid != tid) p = &(*p)->next;
    gone *g = *p;
    if (!g) return false;
    *p = g->next;
    *out = *g;
    free(g);
    return true;
}

static void add_gone(session *s, pid_t tid, int status, bool reported) {
    gone *g = malloc(sizeof *g);
    if (!g) {
        s->t.queue.dropped = true;
        return;
    }
    *g = (gone){tid, status, reported, s->gone};
    s->gone = g;
}

/* ---- The end ---- */

static void finish(session *s) {
    rt_tracer *t = &s->t;
    if (s->quiet) return;
    s->quiet = true;
    bool stays = false;
    for (size_t i = 0; i < RT_BUCKETS; i++) {
        for (rt_process *p = t->tasks.processes[i]; p; p = p->next) {
            rt_follow_abandon(t, p);
            stays = true;
        }
    }
    for (const gone *g = s->gone; g; g = g->next) give_up(s, g);
    rt_queue_finish(&t->queue, stays);
    close(t->queue.fd);
    set_timer(s, false);
}

/* A copy of our library is deleted after the run. The loader would complain about that. */
static bool is_copy_awaited(const rt_tracer *t) {
    for (size_t i = 0; t->library.copied && i < RT_BUCKETS; i++) {
        for (const rt_process *p = t->tasks.processes[i]; p; p = p->next) {
            if (p->loading == RT_ADDED) return true;
        }
    }
    return false;
}

static void tick(session *s) {
    rt_queue *q = &s->t.queue;
    uint64_t now = rt_shared_now(s->t.shared);
    if (s->quiet) return;
    if (s->end_us && now >= s->end_us &&
        (now >= s->end_us + LOADING_US || !is_copy_awaited(&s->t))) {
        finish(s);
        return;
    }
    rt_queue_flush(q, now > HOLD_US ? now - HOLD_US : 0, false);
    if (q->broken) { /* Runtell was killed */
        s->quiet = true;
        close(q->fd);
        set_timer(s, false);
    } else if (q->start == q->end && !s->end_us) {
        set_timer(s, false);
    }
}

/* ---- Processes and threads ---- */

/* Sends a signal of its own only to Runtell itself, not to whoever got its number. */
static void signal_runtell(const session *s, int signal) {
    pid_t runtell = s->t.shared->runtell;
    if (!s->quiet && getppid() == runtell) kill(runtell, signal);
}

static rt_task *add_task(session *s, pid_t tid, rt_process *process) {
    rt_task *task = process ? rt_tasks_add(&s->t.tasks, tid, process) : NULL;
    if (!task) s->t.queue.dropped = true;
    return task;
}

/* Signal 0 only checks that the thread belongs to the process. */
static bool is_thread_of(pid_t tid, pid_t process) {
    return syscall(SYS_tgkill, (long)process, (long)tid, 0L) == 0 || errno == EPERM;
}

/*
 * A new thread and its parent stop independently, and we can hear about them in any order.
 * The new one may already have been here and even have ended when its parent tells us about
 * it. If the parent is killed at that moment, it never does.
 */

static void report_end(session *s, rt_process *process, int status) {
    if (WIFSIGNALED(status)) {
        rt_follow_exit(&s->t, process, 0, WTERMSIG(status));
    } else {
        rt_follow_exit(&s->t, process, WEXITSTATUS(status), 0);
    }
}

static rt_task *find_task(session *s, pid_t tid) {
    rt_tasks *tasks = &s->t.tasks;
    rt_task *task = rt_tasks_find(tasks, tid);
    rt_family family;
    unsigned long message;
    gone old;
    if (task) return task;
    if (!rt_remote_family(tid, &family)) {
        /* Normal for a thread that has ended, but not for one that waits for us. */
        if (trace(PTRACE_GETEVENTMSG, tid, 0, &message) == 0) s->t.queue.dropped = true;
        return NULL;
    }
    if (take_gone(s, tid, &old)) give_up(s, &old); /* the number is used again */
    rt_process *process = rt_tasks_process(tasks, family.process);
    if (!process) {
        const rt_process *parent = rt_tasks_process(tasks, family.parent);
        process = rt_tasks_add_process(tasks, family.process, parent);
        if (process && !parent) rt_follow_orphan(&s->t, process);
    }
    task = add_task(s, tid, process);
    if (task) task->early = true;
    return task;
}

/* `parent` has told us about its child in this event. */
static void born(session *s, const rt_task *parent, pid_t tid) {
    rt_tasks *tasks = &s->t.tasks;
    rt_task *task = rt_tasks_find(tasks, tid);
    rt_family family;
    gone old;
    if (!parent) return;
    if (task) {
        /* The system calls another one the parent if the first has ended or wants it so. */
        rt_process *child = task->process;
        if (task->early && child->pid == tid && !child->announced) {
            rt_process_copy(child, parent->process);
        }
        task->early = false;
        return;
    }
    bool ended_before = take_gone(s, tid, &old);
    if (ended_before && rt_remote_family(tid, &family) && family.tracer == getpid()) {
        give_up(s, &old); /* that was another one with the same number */
        ended_before = false;
    }
    rt_process *process = parent->process;
    if (ended_before) {
        /*
         * It was killed before it could do anything. It was not a thread of the parent: they
         * die together, and then the parent could not have told us.
         */
        if (old.reported) return;
        process = rt_tasks_add_process(tasks, tid, process);
        if (process) report_end(s, process, old.status);
        else s->t.queue.dropped = true;
        rt_tasks_remove_process(tasks, tid);
        return;
    }
    if (!is_thread_of(tid, process->pid)) {
        /* One of its own threads may have been quicker. */
        rt_process *known = rt_tasks_process(tasks, tid);
        process = known ? known : rt_tasks_add_process(tasks, tid, process);
    }
    add_task(s, tid, process);
}

static void ended(session *s, pid_t tid, int status) {
    rt_tracer *t = &s->t;
    /* If this is all we ever hear of it, its parent may still keep it as a zombie. */
    rt_task *task = find_task(s, tid);
    rt_process *process = rt_tasks_process(&t->tasks, tid);
    if (task) rt_follow_lost(t, task);
    if (!task || task->early) add_gone(s, tid, status, task != NULL);
    rt_tasks_remove(&t->tasks, tid);
    if (!process) return;
    /* The first thread is reported last, with the result of the whole process. */
    report_end(s, process, status);
    rt_tasks_remove_process(&t->tasks, tid);
    if (tid == t->command) {
        if (s->interrupted) signal_runtell(s, SIGCONT);
        s->end_us = rt_shared_now(t->shared) + GRACE_US;
    }
}

/* ---- Stops ---- */

/*
 * Without this the child would escape us but keep the filter, and the calls we
 * follow would fail. The flag only asks not to be traced; nothing else changes.
 */
static void clear_untraced(pid_t tid) {
    struct user_regs_struct regs;
    struct iovec area = {&regs, sizeof regs};
    if (trace(PTRACE_GETREGSET, tid, NT_PRSTATUS, &area) != 0) return;
#if defined(__x86_64__)
    regs.rdi &= ~(unsigned long long)CLONE_UNTRACED;
#else
    regs.regs[0] &= ~(unsigned long long)CLONE_UNTRACED;
#endif
    trace(PTRACE_SETREGSET, tid, NT_PRSTATUS, &area);
}

static bool get_call(pid_t tid, struct ptrace_syscall_info *info) {
    memset(info, 0, sizeof *info);
    return trace(PTRACE_GET_SYSCALL_INFO, tid, sizeof *info, info) > 0;
}

/*
 * A thread that is killed inside a call, or because another one ends the process, does not
 * stop when the call is done. But it stops at its own end, and what the call returned is
 * still there. False if we cannot know.
 */
static bool get_last_result(pid_t tid, const rt_task *task, int64_t *result) {
    struct user_regs_struct regs;
    struct iovec area = {&regs, sizeof regs};
    if (trace(PTRACE_GETREGSET, tid, NT_PRSTATUS, &area) != 0) return false;
#if defined(__x86_64__)
    (void)task;
    *result = (int64_t)regs.rax; /* -ENOSYS until the call has been made */
#else
    /* Until the call has been made this is the first argument. */
    *result = regs.regs[0] == task->args[0] ? -ENOSYS : (int64_t)regs.regs[0];
    if (regs.regs[0] == 0 && task->args[0] == 0) return false;
#endif
    return true;
}

static void dying(session *s, pid_t tid) {
    /* One that was killed right at its start is heard of for the first and last time. */
    rt_task *task = s->quiet ? NULL : find_task(s, tid);
    int64_t result;
    if (!task) return;
    if (task->call) {
        bool known = get_last_result(tid, task, &result);
        if (task->call->kind == RT_CALL_CONNECT && (!known || result == -ENOSYS)) {
            result = -EINTR; /* it was waiting for the answer */
            known = true;
        }
        if (known) rt_follow_leave(&s->t, task, result);
    }
    rt_follow_ending(&s->t, task);
}

/* The program is about to make one of our calls. */
static void enter(session *s, pid_t tid, int status) {
    struct ptrace_syscall_info info;
    long how = PTRACE_CONT;
    if (!get_call(tid, &info) || info.op != PTRACE_SYSCALL_INFO_SECCOMP) return; /* killed */
    const rt_call *call = rt_call_by_id(info.seccomp.ret_data);
    rt_task *task = s->quiet ? NULL : find_task(s, tid);
    if (call && call->kind == RT_CALL_CLONE) {
        if (info.seccomp.args[0] & CLONE_UNTRACED) clear_untraced(tid);
        if (task && info.seccomp.args[0] & CLONE_NEWNS) task->process->own_view = true;
    } else if (call && task) {
        for (size_t i = 0; i < 6; i++) task->args[i] = info.seccomp.args[i];
        task->stack = info.stack_pointer;
        if (rt_follow_enter(&s->t, task, call)) how = PTRACE_SYSCALL;
        /* If it has been killed by now, the call will not be made. */
        if (how == PTRACE_CONT || !is_still_at(tid, status)) rt_task_forget_call(task);
    }
    resume(tid, how, 0);
}

static void leave(session *s, pid_t tid) {
    struct ptrace_syscall_info info;
    rt_task *task = s->quiet ? NULL : rt_tasks_find(&s->t.tasks, tid);
    if (task) {
        if (!get_call(tid, &info) || info.op != PTRACE_SYSCALL_INFO_EXIT) return; /* killed */
        rt_follow_leave(&s->t, task, info.exit.rval);
    }
    resume(tid, PTRACE_CONT, 0);
}

static void executed(session *s, pid_t tid, int status) {
    rt_tasks *tasks = &s->t.tasks;
    struct ptrace_syscall_info info;
    pid_t former;
    rt_task *task = find_task(s, tid);
    if (!task) return;
    /* Another thread than the first one did it and has taken over its number. */
    if (get_message(tid, status, &former) && former != tid) {
        rt_task *caller = rt_tasks_find(tasks, former);
        if (caller && caller->process == task->process) {
            rt_task_forget_call(task);
            task->path = caller->path;
            caller->path = NULL;
            rt_tasks_remove(tasks, former);
        }
    }
    bool foreign = get_call(tid, &info) && info.arch != RT_NATIVE_ARCH;
    rt_follow_exec(&s->t, task, foreign);
}

/* Tells the command whether it is traced. It waits for that before it starts. */
static void answer(session *s, bool traced) {
    char yes = traced;
    if (s->link < 0) return;
    atomic_store(&s->t.shared->traced, traced);
    ssize_t n = write(s->link, &yes, 1);
    (void)n; /* it was killed */
    close(s->link);
    s->link = -1;
}

/*
 * The whole process was stopped by a signal such as SIGTSTP, or runs again. The shell
 * only watches Runtell, so Runtell stops and continues together with the command.
 */
static void mirror(session *s, pid_t tid, bool stopped) {
    if (s->quiet) return;
    rt_task *task = rt_tasks_find(&s->t.tasks, tid);
    if (!task || task->process->pid != s->t.command) return;
    if (stopped == s->interrupted) return;
    s->interrupted = stopped;
    signal_runtell(s, stopped ? SIGSTOP : SIGCONT);
}

static bool is_stop_signal(int signal) {
    return signal == SIGSTOP || signal == SIGTSTP || signal == SIGTTIN || signal == SIGTTOU;
}

static void stopped(session *s, pid_t tid, int status) {
    int signal = WSTOPSIG(status);
    pid_t child;
    switch (status >> 16) {
    case 0:
        if (signal == (SIGTRAP | 0x80)) {
            leave(s, tid);
            return;
        }
        resume(tid, PTRACE_CONT, signal);
        return;
    case PTRACE_EVENT_SECCOMP:
        enter(s, tid, status);
        return;
    case PTRACE_EVENT_FORK:
    case PTRACE_EVENT_VFORK:
    case PTRACE_EVENT_CLONE:
        if (!s->quiet && get_message(tid, status, &child)) born(s, find_task(s, tid), child);
        break;
    case PTRACE_EVENT_EXEC:
        if (!s->quiet) executed(s, tid, status);
        break;
    case PTRACE_EVENT_EXIT:
        dying(s, tid);
        break;
    case PTRACE_EVENT_STOP:
        if (s->link >= 0) { /* the first stop of the command, see attach */
            struct ptrace_syscall_info info;
            bool works = get_call(tid, &info);
            answer(s, works);
            if (!works) {
                trace(PTRACE_DETACH, tid, 0, NULL);
                return;
            }
        }
        /* The first stop of a new thread. It waits for us, so now we can look at it. */
        if (!s->quiet) find_task(s, tid);
        mirror(s, tid, is_stop_signal(signal));
        if (is_stop_signal(signal)) {
            trace(PTRACE_LISTEN, tid, 0, NULL); /* stays stopped until SIGCONT */
            return;
        }
        break;
    default:
        break;
    }
    /* Else its number can already belong to a thread that has just started a program. */
    if (is_still_at(tid, status)) resume(tid, PTRACE_CONT, 0);
}

/* ---- Start ---- */

/*
 * The command is waiting for our answer. It is stopped once to find out whether this
 * system can tell us about calls (Linux 5.3).
 */
static bool attach(session *s) {
    rt_tracer *t = &s->t;
    ssize_t n;
    do {
        n = read(s->link, &t->command, sizeof t->command);
    } while (n < 0 && errno == EINTR);
    if (n != (ssize_t)sizeof t->command) return false;
    if (access("/proc/self/fd", F_OK) != 0) return false; /* too much would be missing */
    rt_process *process = rt_tasks_add_process(&t->tasks, t->command, NULL);
    if (!process || !rt_tasks_add(&t->tasks, t->command, process) ||
        trace(PTRACE_SEIZE, t->command, 0, (void *)(long)OPTIONS) != 0) {
        return false;
    }
    process->starting = true;
    trace(PTRACE_INTERRUPT, t->command, 0, NULL);
    return true;
}

/* Keeps nothing open that somebody may be waiting for, like the end of a pipe. */
static bool close_all_except(int *a, int *b) {
    int high_a = fcntl(*a, F_DUPFD_CLOEXEC, 10), high_b = fcntl(*b, F_DUPFD_CLOEXEC, 10);
    if (high_a < 0 || high_b < 0) return false;
    long limit = sysconf(_SC_OPEN_MAX);
    int low = high_a < high_b ? high_a : high_b, high = high_a < high_b ? high_b : high_a;
    unsigned ranges[3][2] = {
        {0, (unsigned)low - 1}, {(unsigned)low + 1, (unsigned)high - 1}, {(unsigned)high + 1, ~0u}};
    for (size_t i = 0; i < 3; i++) {
        unsigned first = ranges[i][0], last = ranges[i][1];
#ifdef SYS_close_range
        if (first > last || syscall(SYS_close_range, first, last, 0) == 0) continue;
#endif
        for (unsigned fd = first; fd <= last && (long)fd < limit; fd++) close((int)fd);
    }
    int null = open("/dev/null", O_RDWR);
    if (null == 0) {
        dup2(null, 1);
        dup2(null, 2);
    }
    *a = high_a;
    *b = high_b;
    return true;
}

noreturn void rt_tracer_run(rt_shared *shared, int events, int command,
                            const rt_run_options *options) {
    session *s = calloc(1, sizeof *s);
    struct sigaction action = {.sa_handler = ring};
    sigset_t all;

    /* Ctrl+C is not for us, and nothing else is either. */
    setsid();
    sigfillset(&all);
    sigdelset(&all, SIGALRM);
    sigprocmask(SIG_SETMASK, &all, NULL);
    sigaction(SIGALRM, &action, NULL); /* without SA_RESTART: it interrupts waitpid */
    prctl(PR_SET_NAME, "runtell-tracer");
    if (!s || !close_all_except(&events, &command)) _exit(1);
    /* Both can be relative. */
    rt_library_find(&s->t.library, options->library_dir, options->session_dir);
    if (chdir("/") != 0) _exit(1);
    fcntl(events, F_SETFL, O_NONBLOCK);
    s->t.shared = shared;
    s->t.queue.fd = events;
    s->link = command;
    if (!attach(s)) answer(s, false);

    for (;;) {
        int status;
        pid_t tid = waitpid(-1, &status, __WALL);
        if (tid > 0) {
            if (WIFSTOPPED(status)) {
                stopped(s, tid, status);
            } else if (!s->quiet) {
                ended(s, tid, status);
            }
        } else if (errno != EINTR) {
            break; /* nobody is left */
        }
        if (rang) {
            rang = 0;
            tick(s);
        }
        if (!s->quiet && (s->end_us || s->t.queue.start != s->t.queue.end)) set_timer(s, true);
    }
    finish(s);
    _exit(0);
}
