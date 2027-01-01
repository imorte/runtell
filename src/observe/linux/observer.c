/*
 * Runtell's side of a run: starts the tracer and the command, passes events on and
 * waits for the end.
 */
#include "command.h"
#include "library.h"
#include "tracer.h"

#include "runtell/observer.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

typedef struct run {
    rt_shared *shared;
    rt_sink sink;
    pid_t tracer;  /* 0: none */
    pid_t command; /* 0: it has ended */
    int events;    /* from the tracer, -1: closed */
    const rt_run_options *options;
    rt_stream stream;
    rt_start start;
    int status; /* of the command */
    bool held;  /* signals are held */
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

/* ---- Events ---- */

static void report_dropped(run *r, pid_t command) {
    rt_event e = {.type = RT_EVENT_GAP, .proc = (uint64_t)command};
    e.time_us = rt_shared_now(r->shared);
    e.u.gap.reason = RT_GAP_DROPPED;
    e.u.gap.lost = RT_LOST_ACTIVITY;
    r->sink.event(r->sink.context, &e);
}

/* Without a tracer only the command itself is known. */
static void report_untraced(run *r, rt_gap_reason reason) {
    const rt_command *c = r->start.command;
    char real[PATH_MAX];
    const char *path = c->path && realpath(c->path, real) ? real : c->argv[0];
    rt_event e = {.type = RT_EVENT_PROCESS, .proc = (uint64_t)r->command};
    size_t size;
    char *names = rt_environment(getpid(), &size); /* it gets the same as we did */
    rt_program *program = names ? rt_program_new(path, NULL, 0) : NULL;
    bool known = program && rt_program_set_env(program, names, size);
    e.time_us = rt_shared_now(r->shared);
    e.u.process.parent = 0;
    e.u.process.path = path;
    e.u.process.argv = c->argv;
    if (known) e.u.process.env = program->env;
    r->sink.event(r->sink.context, &e);
    memset(&e.u, 0, sizeof e.u);
    e.type = RT_EVENT_GAP;
    e.u.gap.reason = reason;
    e.u.gap.lost = known ? RT_LOST_ACTIVITY & ~RT_LOST_ENV : RT_LOST_ACTIVITY;
    e.u.gap.what = path;
    r->sink.event(r->sink.context, &e);
    rt_program_release(program);
    free(names);
}

static void report_untraced_exit(run *r, pid_t command) {
    rt_event e = {.type = RT_EVENT_EXIT, .proc = (uint64_t)command};
    e.time_us = rt_shared_now(r->shared);
    e.u.exit.code = WIFSIGNALED(r->status) ? 0 : WEXITSTATUS(r->status);
    e.u.exit.signal = rt_signal_name(WIFSIGNALED(r->status) ? WTERMSIG(r->status) : 0);
    r->sink.event(r->sink.context, &e);
}

/* ---- The run ---- */

static bool start_tracer(run *r) {
    int events[2] = {-1, -1}, link[2] = {-1, -1};
    if (pipe2(events, O_CLOEXEC) == 0 &&
        socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, link) == 0) {
        r->tracer = fork();
        if (r->tracer == 0) rt_tracer_run(r->shared, events[1], link[1], r->options);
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
    rt_signal_set early = rt_signals_before_command(&r->start.signals);
    r->command = fork();
    if (r->command == 0) rt_command_run(&r->start);
    *error = r->command < 0 ? errno : 0;
    if (r->command > 0) rt_signals_send(early, r->command);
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

static void take_signals(run *r) {
    bool traced = r->events >= 0;
    rt_signal_set set = rt_signals_for_command(&r->start.signals, r->command, r->tracer);
    int status;
    if (!r->command) return;
    /* With a tracer it is the tracer who stops us together with the command. */
    if (waitpid(r->command, &status, WNOHANG | (traced ? 0 : WUNTRACED)) == r->command) {
        if (WIFSTOPPED(status)) {
            rt_signals_stop_with(r->command);
        } else {
            r->status = status;
            r->command = 0;
            return;
        }
    }
    rt_signals_send(set, r->command);
}

/* From here on nothing may fail: the command is running, and its result counts. */
static void observe(run *r) {
    pid_t command = r->command;
    rt_stream *stream = &r->stream;
    while (r->command || r->events >= 0) {
        struct pollfd fds[2] = {{r->start.signals.fd, POLLIN, 0}, {r->events, POLLIN, 0}};
        if (poll(fds, 2, -1) < 0) continue;
        if (fds[0].revents) take_signals(r);
        if (r->events < 0 || !fds[1].revents) continue;
        if (rt_stream_read(stream, r->events, r->sink)) continue;
        close_fd(&r->events);
        if (stream->dropped || !stream->finished) report_dropped(r, command);
        /* If programs are left running, the tracer stays with them. */
        if (!stream->finished || !stream->stays) {
            wait_for(r->tracer, NULL);
            r->tracer = 0;
        }
    }
}

/* Everything that needs memory or can fail, before the command is started. */
static rt_status prepare(run *r, rt_command *command, const char *const *argv, rt_error *err) {
    rt_status status = rt_command_find(command, argv, err);
    if (status != RT_OK) return status;
    r->shared = mmap(NULL, sizeof *r->shared, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS,
                     -1, 0);
    if (r->shared == MAP_FAILED) r->shared = NULL;
    if (!rt_stream_begin(&r->stream) || !r->shared) {
        return rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
    }
    if (!rt_signals_hold(&r->start.signals)) {
        return rt_fail(err, RT_ERR_IO, 0, "cannot wait for signals: %s", strerror(errno));
    }
    r->held = true;
    r->shared->start_us = monotonic_us();
    r->shared->runtell = getpid();
    r->start.command = command;
    r->start.shared = r->shared;
    r->start.filter = rt_call_filter();
    return RT_OK;
}

static void clean_up(run *r, rt_command *command) {
    if (r->held) rt_signals_release(&r->start.signals);
    if (r->shared) munmap(r->shared, sizeof *r->shared);
    rt_stream_end(&r->stream);
    rt_command_free(command);
}

static rt_status run_command(const rt_run_options *options, rt_sink sink, rt_run_result *result,
                             rt_error *err) {
    run r = {.sink = sink, .events = -1, .options = options};
    rt_command command;
    int error = 0;
    r.start.link = -1;
    rt_status status = rt_library_check(options->library_dir, err);
    if (status != RT_OK) return status;
    status = prepare(&r, &command, options->argv, err);
    if (status != RT_OK) {
        clean_up(&r, &command);
        return status;
    }

    bool privileged = rt_command_needs_privileges(&command);
    if (!privileged) start_tracer(&r);
    if (!start_command(&r, &error)) status = rt_command_failed(&command, error, err);
    bool traced = status == RT_OK && atomic_load(&r.shared->traced);
    if (!traced) {
        close_fd(&r.events);
        if (r.tracer) wait_for(r.tracer, NULL);
        r.tracer = 0;
    }
    if (status == RT_OK) {
        pid_t pid = r.command;
        if (!traced) report_untraced(&r, privileged ? RT_GAP_PROTECTED : RT_GAP_TRACE);
        observe(&r);
        if (!traced) report_untraced_exit(&r, pid);
        result->code = WIFSIGNALED(r.status) ? 0 : WEXITSTATUS(r.status);
        result->signal = WIFSIGNALED(r.status) ? WTERMSIG(r.status) : 0;
    }
    clean_up(&r, &command);
    return status;
}

const rt_observer *rt_observer_native(void) {
    static const rt_observer observer = {
        "linux", RT_LOST_ACTIVITY | RT_LOST_ARGUMENTS, run_command};
    return &observer;
}
