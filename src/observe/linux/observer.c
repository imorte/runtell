/*
 * Runtell's side of a run: starts the tracer and the command, passes events on and
 * waits for the end.
 */
#include "command.h"
#include "tracer.h"

#include "runtell/observer.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* How far apart the two may get a signal that was sent to both of them. */
#define SAME_SIGNAL_US 20000

/* Signals that are meant for the command. */
static const int forwarded[] = {SIGINT,  SIGQUIT, SIGTERM, SIGHUP, SIGUSR1,
                                SIGUSR2, SIGTSTP, SIGTTIN, SIGTTOU};

typedef struct run {
    rt_shared *shared;
    rt_sink sink;
    pid_t tracer;  /* 0: none */
    pid_t command; /* 0: it has ended */
    int events;    /* from the tracer, -1: closed */
    int signals;
    sigset_t blocked;
    rt_start start;
    int status; /* of the command */
} run;

static void close_fd(int *fd) {
    if (*fd >= 0) close(*fd);
    *fd = -1;
}

static int wait_for(pid_t pid, int *status) {
    pid_t result;
    do {
        result = waitpid(pid, status, 0);
    } while (result < 0 && errno == EINTR);
    return result == pid;
}

static uint64_t monotonic_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000 + (uint64_t)ts.tv_nsec / 1000;
}

/* ---- Signals ---- */

/*
 * The command shares our terminal and our process group. Ctrl+C reaches both of us:
 * it is only kept from ending Runtell. A signal sent to Runtell alone is passed on.
 */
static bool block_signals(run *r) {
    struct sigaction action = {.sa_handler = SIG_DFL};
    sigemptyset(&r->blocked);
    for (size_t i = 0; i < sizeof forwarded / sizeof *forwarded; i++) {
        sigaddset(&r->blocked, forwarded[i]);
    }
    sigaddset(&r->blocked, SIGCHLD);
    sigprocmask(SIG_BLOCK, &r->blocked, &r->start.signals);
    sigaction(SIGCHLD, &action, &r->start.child_action); /* if ignored, waitpid fails */
    r->signals = signalfd(-1, &r->blocked, SFD_CLOEXEC | SFD_NONBLOCK);
    return r->signals >= 0;
}

static void restore_signals(run *r) {
    const struct timespec now = {0, 0};
    while (sigtimedwait(&r->blocked, NULL, &now) > 0) {
    }
    sigaction(SIGCHLD, &r->start.child_action, NULL);
    sigprocmask(SIG_SETMASK, &r->start.signals, NULL);
    close_fd(&r->signals);
}

static void forward(run *r, int signal) {
    const struct timespec moment = {0, SAME_SIGNAL_US * 1000};
    uint64_t now = rt_shared_now(r->shared);
    if (r->tracer) {
        /* Whoever sent it may have sent it to the whole group. */
        nanosleep(&moment, NULL);
        uint64_t seen = atomic_load(&r->shared->signal_us[signal]);
        if (seen && seen + SAME_SIGNAL_US >= now) return;
    }
    kill(r->command, signal);
}

static void take_signals(run *r) {
    struct signalfd_siginfo info;
    while (read(r->signals, &info, sizeof info) == (ssize_t)sizeof info) {
        if (info.ssi_signo == SIGCHLD) {
            if (r->command && waitpid(r->command, &r->status, WNOHANG) == r->command) {
                r->command = 0;
            }
        } else if (r->command && info.ssi_code <= 0) { /* not from the terminal */
            forward(r, (int)info.ssi_signo);
        }
    }
}

/* ---- Events ---- */

static void report_dropped(run *r, pid_t command) {
    rt_event e = {.type = RT_EVENT_GAP, .proc = (uint64_t)command};
    e.time_us = rt_shared_now(r->shared);
    e.u.gap.reason = RT_GAP_DROPPED;
    e.u.gap.lost = RT_LOST_ALL;
    r->sink.event(r->sink.context, &e);
}

/* Without a tracer only the command itself is known. */
static void report_untraced(run *r, rt_gap_reason reason) {
    const rt_command *c = r->start.command;
    char real[PATH_MAX];
    const char *path = c->path && realpath(c->path, real) ? real : c->argv[0];
    rt_event e = {.type = RT_EVENT_PROCESS, .proc = (uint64_t)r->command};
    e.time_us = rt_shared_now(r->shared);
    e.u.process.parent = 0;
    e.u.process.path = path;
    e.u.process.argv = c->argv;
    r->sink.event(r->sink.context, &e);
    e.type = RT_EVENT_GAP;
    e.u.gap.reason = reason;
    e.u.gap.lost = RT_LOST_ALL;
    e.u.gap.what = path;
    r->sink.event(r->sink.context, &e);
}

static void report_untraced_exit(run *r, pid_t command) {
    rt_event e = {.type = RT_EVENT_EXIT, .proc = (uint64_t)command};
    e.time_us = rt_shared_now(r->shared);
    e.u.exit.code = WIFSIGNALED(r->status) ? 0 : WEXITSTATUS(r->status);
    e.u.exit.signal = WIFSIGNALED(r->status) ? WTERMSIG(r->status) : 0;
    r->sink.event(r->sink.context, &e);
}

/* ---- The run ---- */

static bool start_tracer(run *r) {
    int events[2] = {-1, -1}, link[2] = {-1, -1};
    if (pipe2(events, O_CLOEXEC) == 0 &&
        socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, link) == 0) {
        r->tracer = fork();
        if (r->tracer == 0) rt_tracer_run(r->shared, events[1], link[1]);
    }
    if (r->tracer <= 0) {
        r->tracer = 0;
        close_fd(&events[0]);
        close_fd(&link[0]);
    }
    close_fd(&events[1]);
    close_fd(&link[1]);
    r->events = events[0];
    r->start.link = link[0];
    r->start.tracer = r->tracer;
    return r->tracer != 0;
}

/* Returns when the command runs. If it cannot be started, `*error` is errno. */
static bool start_command(run *r, int *error) {
    int failure[2];
    if (pipe2(failure, O_CLOEXEC) != 0) {
        *error = errno;
        return false;
    }
    r->start.failure = failure[1];
    r->command = fork();
    if (r->command == 0) rt_command_run(&r->start);
    *error = r->command < 0 ? errno : 0;
    close_fd(&failure[1]);
    close_fd(&r->start.link);
    if (r->command < 0) {
        r->command = 0;
        close_fd(&failure[0]);
        return false;
    }
    ssize_t n;
    do {
        n = read(failure[0], error, sizeof *error);
    } while (n < 0 && errno == EINTR);
    close_fd(&failure[0]);
    if (n <= 0) return true;
    wait_for(r->command, &r->status);
    r->command = 0;
    return false;
}

static void stop_listening(run *r, rt_stream *stream) {
    /* If programs are left running, the tracer stays with them. */
    close_fd(&r->events);
    free(stream->data);
    stream->data = NULL;
}

static void observe(run *r) {
    pid_t command = r->command;
    rt_stream stream = {NULL, 0, 0, false};
    while (r->command || r->events >= 0) {
        struct pollfd fds[2] = {{r->signals, POLLIN, 0}, {r->events, POLLIN, 0}};
        if (poll(fds, 2, -1) < 0) continue;
        if (fds[0].revents) take_signals(r);
        if (r->events < 0 || !fds[1].revents) continue;
        rt_stream_state state = rt_stream_read(&stream, r->events, r->sink);
        if (state != RT_STREAM_OPEN && !stream.finished) report_dropped(r, command);
        if (state != RT_STREAM_OPEN || stream.finished) stop_listening(r, &stream);
    }
}

static rt_status run_command(const rt_run_options *options, rt_sink sink, rt_run_result *result,
                             rt_error *err) {
    run r = {.sink = sink, .events = -1, .signals = -1};
    rt_command command;
    int error = 0;
    r.start.link = -1;
    rt_status status = rt_command_find(&command, options->argv, err);
    if (status != RT_OK) return status;
    r.start.command = &command;
    r.shared = mmap(NULL, sizeof *r.shared, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1,
                    0);
    if (r.shared == MAP_FAILED) {
        rt_command_free(&command);
        return rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
    }
    r.shared->start_us = monotonic_us();
    r.shared->runtell = getpid();
    r.start.shared = r.shared;
    r.start.filter = rt_call_filter();

    bool privileged = rt_command_needs_privileges(&command);
    if (!block_signals(&r)) {
        status = rt_fail(err, RT_ERR_IO, 0, "cannot wait for signals: %s", strerror(errno));
    } else {
        if (!privileged) start_tracer(&r);
        if (!start_command(&r, &error)) status = rt_command_failed(&command, error, err);
    }

    if (status == RT_OK && atomic_load(&r.shared->traced)) {
        observe(&r);
    } else {
        close_fd(&r.events);
        if (r.tracer) wait_for(r.tracer, NULL);
        r.tracer = 0;
        if (status == RT_OK) {
            pid_t pid = r.command;
            report_untraced(&r, privileged ? RT_GAP_PROTECTED : RT_GAP_TRACE);
            observe(&r);
            report_untraced_exit(&r, pid);
        }
    }
    if (status == RT_OK) {
        result->code = WIFSIGNALED(r.status) ? 0 : WEXITSTATUS(r.status);
        result->signal = WIFSIGNALED(r.status) ? WTERMSIG(r.status) : 0;
    }
    if (r.signals >= 0) restore_signals(&r);
    munmap(r.shared, sizeof *r.shared);
    rt_command_free(&command);
    return status;
}

const rt_observer *rt_observer_native(void) {
    static const rt_observer observer = {"linux", run_command};
    return &observer;
}
