/*
 * The macOS observer: starts the command with our library loaded into it, waits, and
 * passes on what the library has written.
 */
#include "runtell/observer.h"
#include "channel.h"
#include "plan.h"
#include "segment.h"
#include "timeline.h"
#include "unreported.h"
#include "watch.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <libproc.h>
#include <paths.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define LOST_ALL ((unsigned)(RT_LOST_FILES | RT_LOST_NET | RT_LOST_ENV | RT_LOST_CHILDREN))

/* How long programs may outlive the command and still be recorded to their end. */
#define GRACE_US 200000
#define GRACE_STEP_US 5000
#define MAX_UNREPORTED 32
#define WAIT_STEP_US 100000

extern char **environ;

typedef struct run {
    char library[PATH_MAX];
    char starter[PATH_MAX];
    char directory[PATH_MAX];
    rt_session session;
    rt_scratch memory;
    char program[RT_PATH_SIZE]; /* as found in PATH */
    char **env;
    rt_plan plan;
    pid_t child;
    uint64_t start_us;
    struct timeval started; /* the same moment on the clock of the system */
    rt_watch watch;
    bool watching;
} run;

/* ---- Finding ---- */

/* Programs run in other directories, so the paths they get must be absolute. */
static rt_status find_libraries(run *r, const rt_run_options *options, rt_error *err) {
    char directory[PATH_MAX];
    if (!realpath(options->session_dir, r->directory)) {
        return rt_fail(err, RT_ERR_IO, 0, "cannot use %s: %s", options->session_dir,
                       strerror(errno));
    }
    if (!realpath(options->library_dir, directory)) {
        return rt_fail(err, RT_ERR_IO, 0, "cannot use %s: %s", options->library_dir,
                       strerror(errno));
    }
    int n = snprintf(r->library, sizeof r->library, "%s/" RT_LIBRARY_NAME, directory);
    int m = snprintf(r->starter, sizeof r->starter, "%s/" RT_STARTER_NAME, directory);
    if (n >= PATH_MAX || m >= PATH_MAX || strchr(r->library, ':')) {
        return rt_fail(err, RT_ERR_IO, 0, "%s: this path cannot be passed to dyld", directory);
    }
    if (access(r->library, R_OK) != 0 || access(r->starter, X_OK) != 0) {
        return rt_fail(err, RT_ERR_IO, 0, "%s is not complete: %s", directory, strerror(errno));
    }
    r->session.library = r->library;
    r->session.starter = r->starter;
    r->session.directory = r->directory;
    r->session.self = (uint64_t)getpid();
    r->session.reachable = true;
    return RT_OK;
}

/* Is there a file of that name at all, if not one that can be started? */
static bool exists_somewhere(const char *name) {
    const char *path = getenv("PATH");
    struct stat st;
    if (strchr(name, '/')) return stat(name, &st) == 0;
    if (!path) path = _PATH_DEFPATH;
    for (;; path++) {
        char file[RT_PATH_SIZE];
        int n = (int)strcspn(path, ":");
        snprintf(file, sizeof file, "%.*s/%s", n ? n : 1, n ? path : ".", name);
        if (stat(file, &st) == 0 && S_ISREG(st.st_mode)) return true;
        path += n;
        if (!*path) return false;
    }
}

static rt_status find_command(run *r, const char *name, rt_error *err) {
    if (rt_find_program(NULL, getenv("PATH"), name, r->program)) return RT_OK;
    if (*name && exists_somewhere(name)) {
        return rt_fail(err, RT_ERR_NOT_RUNNABLE, 0, "%s: cannot be started", name);
    }
    return rt_fail(err, RT_ERR_NOT_FOUND, 0, "%s: command not found", name);
}

/* Left over if a program that cannot be observed has started us inside another run. */
static rt_status copy_environment(run *r, rt_error *err) {
    size_t count = 0, used = 0;
    while (environ[count]) count++;
    r->env = rt_scratch_alloc(&r->memory, (count + 1) * sizeof *r->env);
    if (!r->env) return rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
    for (size_t i = 0; i < count; i++) {
        if (strncmp(environ[i], RT_ENV_SESSION "=", sizeof RT_ENV_SESSION) != 0) {
            r->env[used++] = environ[i];
        }
    }
    r->env[used] = NULL;
    return RT_OK;
}

/* ---- Signals ---- */

static volatile sig_atomic_t signal_target; /* the command, 0 before it has started */
static volatile sig_atomic_t early_signal;  /* came before that */

/* Whether a key like Ctrl+C would reach us, and with us the whole process group. */
static bool in_foreground(void) {
    int terminal = open(_PATH_TTY, O_RDONLY | O_NOCTTY | O_CLOEXEC);
    if (terminal < 0) return false;
    bool foreground = tcgetpgrp(terminal) == getpgrp();
    close(terminal);
    return foreground;
}

/*
 * A signal sent to us is meant for the command. It already has those that come from the
 * keyboard, and many programs take a second Ctrl+C as an order to stop at once. The
 * sender does not help: macOS names the terminal, as if it had called kill.
 */
static void on_signal(int number) {
    int saved = errno;
    bool from_keyboard = (number == SIGINT || number == SIGQUIT) && in_foreground();
    if (!from_keyboard) {
        if (signal_target > 0) kill(signal_target, number);
        else early_signal = number;
    }
    errno = saved;
}

static void pass_signals_to(pid_t child) {
    signal_target = child;
    int early = early_signal;
    if (early) kill(child, early);
}

static const int handled[] = {SIGINT, SIGQUIT, SIGTERM, SIGHUP};
#define HANDLED (sizeof handled / sizeof *handled)

/* Handlers, unlike SIG_IGN, are not inherited by the command. */
static void take_signals(struct sigaction before[HANDLED]) {
    struct sigaction action;
    memset(&action, 0, sizeof action);
    action.sa_handler = on_signal;
    action.sa_flags = SA_RESTART;
    sigemptyset(&action.sa_mask);
    for (size_t i = 0; i < HANDLED; i++) {
        sigaction(handled[i], NULL, &before[i]);
        if (before[i].sa_handler != SIG_IGN) sigaction(handled[i], &action, NULL);
    }
}

static void give_back_signals(const struct sigaction before[HANDLED]) {
    for (size_t i = 0; i < HANDLED; i++) sigaction(handled[i], &before[i], NULL);
}

/* ---- Running ---- */

static int start_as_planned(run *r) {
    return posix_spawn(&r->child, r->plan.path, NULL, NULL, r->plan.argv, r->plan.envp);
}

/* A file without #! is a script for sh; the kernel leaves that to its callers. */
static int start_with_shell(run *r, const char *const *argv) {
    size_t count = 0;
    while (argv[count]) count++;
    char **list = rt_scratch_alloc(&r->memory, (count + 2) * sizeof *list);
    if (!list) return ENOMEM;
    list[0] = (char *)(uintptr_t) "sh";
    list[1] = r->program;
    for (size_t i = 1; i <= count; i++) list[i + 1] = (char *)(uintptr_t)argv[i];
    const char *program = r->plan.program;
    rt_plan_start(&r->session, &r->memory, NULL, _PATH_BSHELL, list, r->env, &r->plan);
    r->plan.program = program;
    return start_as_planned(r);
}

static rt_status start_command(run *r, const rt_run_options *options, rt_error *err) {
    char *const *argv = (char *const *)(uintptr_t)options->argv;
    rt_plan_start(&r->session, &r->memory, NULL, r->program, argv, r->env, &r->plan);
    r->start_us = rt_clock_us();
    gettimeofday(&r->started, NULL);
    int error = start_as_planned(r);
    if (error == ENOEXEC) error = start_with_shell(r, options->argv);
    if (error == 0) return RT_OK;
    return rt_fail(err, RT_ERR_NOT_RUNNABLE, 0, "%s: %s", options->argv[0], strerror(error));
}

static rt_status wait_for_command(run *r, rt_run_result *result, rt_error *err) {
    int status;
    pid_t ended = 0;
    bool watched = r->watching && rt_watch_process(&r->watch, r->child);
    while (ended != r->child) {
        /* Besides waiting for the notice, look now and then: never hang if it is lost. */
        if (watched && rt_watch_step(&r->watch, r->child, WAIT_STEP_US)) watched = false;
        ended = waitpid(r->child, &status, watched ? WNOHANG : 0);
        if (ended < 0 && errno != EINTR) {
            return rt_fail(err, RT_ERR_IO, 0, "cannot wait for the command: %s", strerror(errno));
        }
    }
    result->signal = WIFSIGNALED(status) ? WTERMSIG(status) : 0;
    result->code = WIFEXITED(status) ? WEXITSTATUS(status) : 0;
    return RT_OK;
}

/* ---- Reporting ---- */

static void add_command_start(const run *r, const rt_run_options *options, rt_timeline *t) {
    rt_start start = {RT_START_SPAWN, r->plan.loads, 0, 0};
    rt_event e;
    memset(&e, 0, sizeof e);
    e.type = RT_EVENT_PROCESS;
    e.proc = (uint64_t)r->child;
    e.u.process.parent = rt_start_encode(start);
    e.u.process.path = r->plan.program;
    e.u.process.argv = options->argv;
    rt_timeline_add(t, &e);
    if (r->plan.blind) {
        memset(&e, 0, sizeof e);
        e.type = RT_EVENT_GAP;
        e.proc = (uint64_t)r->child;
        e.u.gap.reason = r->plan.reason;
        e.u.gap.lost = r->plan.lost;
        e.u.gap.what = r->plan.blind;
        rt_timeline_add(t, &e);
    }
}

/* Processes that could not write leave a directory named after them. */
static void add_lost(const run *r, rt_timeline *t, uint64_t now_us) {
    DIR *d = opendir(r->directory);
    struct dirent *entry;
    while (d && (entry = readdir(d))) {
        char *end;
        uint64_t pid = strtoull(entry->d_name, &end, 10);
        if (pid == 0 || strcmp(end, RT_LOST_SUFFIX) != 0) continue;
        unlinkat(dirfd(d), entry->d_name, AT_REMOVEDIR);
        rt_event e;
        memset(&e, 0, sizeof e);
        e.type = RT_EVENT_GAP;
        e.proc = pid;
        e.time_us = now_us;
        e.u.gap.reason = RT_GAP_DROPPED;
        e.u.gap.lost = LOST_ALL;
        rt_timeline_add(t, &e);
    }
    if (d) closedir(d);
}

static void add_exit(rt_timeline *t, pid_t pid, uint64_t time_us, int64_t code, int signal) {
    rt_event e;
    memset(&e, 0, sizeof e);
    e.type = RT_EVENT_EXIT;
    e.proc = (uint64_t)pid;
    e.time_us = time_us;
    e.u.exit.code = code | RT_EXIT_WAITED;
    e.u.exit.signal = signal;
    rt_timeline_add(t, &e);
}

/* Puts the exits that we have seen ourselves between the events of the library. */
typedef struct merge {
    const run *r;
    rt_timeline *t;
    size_t next;
} merge;

static void add_exits_until(merge *m, uint64_t time_us) {
    for (; m->next < m->r->watch.count; m->next++) {
        const rt_exit *x = &m->r->watch.exits[m->next];
        uint64_t at = x->time_us - m->r->start_us;
        if (at > time_us) return;
        add_exit(m->t, x->pid, at, WIFEXITED(x->status) ? WEXITSTATUS(x->status) : 0,
                 WIFSIGNALED(x->status) ? WTERMSIG(x->status) : 0);
    }
}

static void add_merged(void *context, const rt_event *event) {
    merge *m = context;
    add_exits_until(m, event->time_us);
    rt_timeline_add(m->t, event);
}

/* Processes in the background, as seen just before the events were read. */
typedef struct background {
    pid_t pids[MAX_UNREPORTED];
    size_t count;
} background;

static void look_around(const run *r, background *b) {
    b->count = rt_find_processes(r->directory, r->started, b->pids, MAX_UNREPORTED);
}

static bool is_unreported(const rt_timeline *t, pid_t pid) {
    return !rt_timeline_knows(t, (uint64_t)pid) && rt_is_running(pid);
}

static bool still_busy(const rt_timeline *t, const background *b) {
    if (rt_timeline_running(t)) return true;
    for (size_t i = 0; i < b->count; i++) {
        if (is_unreported(t, b->pids[i])) return true;
    }
    return false;
}

/* All that is known about them is that the command has started them. */
static void add_unreported(const run *r, rt_timeline *t, const background *b, uint64_t now_us) {
    for (size_t i = 0; i < b->count; i++) {
        char path[PROC_PIDPATHINFO_MAXSIZE];
        rt_event e;
        if (!is_unreported(t, b->pids[i])) continue;
        memset(&e, 0, sizeof e);
        e.type = RT_EVENT_GAP;
        e.proc = (uint64_t)r->child;
        e.time_us = now_us;
        e.u.gap.reason = RT_GAP_RUNNING;
        e.u.gap.lost = LOST_ALL;
        e.u.gap.what = proc_pidpath(b->pids[i], path, sizeof path) > 0 ? path : NULL;
        rt_timeline_add(t, &e);
    }
}

/* Reads everything written so far. The caller frees *out, also after a failure. */
static rt_status read_timeline(const run *r, const rt_run_options *options,
                               const rt_run_result *result, uint64_t end_us, rt_timeline **out,
                               rt_error *err) {
    rt_timeline *t = *out = rt_timeline_new((uint64_t)r->child);
    if (!t) return rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
    merge m = {r, t, 0};
    rt_sink into = {add_merged, &m};
    add_command_start(r, options, t);
    rt_status status =
        rt_segments_replay(r->directory, r->start_us, (uint64_t)r->child, into, err);
    add_exits_until(&m, UINT64_MAX);
    add_exit(t, r->child, end_us, result->code, result->signal);
    return status;
}

static rt_status report(run *r, const rt_run_options *options, const rt_run_result *result,
                        rt_sink sink, rt_error *err) {
    uint64_t end_us = rt_clock_us() - r->start_us;
    rt_timeline *t;
    background b;
    look_around(r, &b);
    if (r->watching) rt_watch_step(&r->watch, 0, 0);
    rt_status status = read_timeline(r, options, result, end_us, &t, err);
    if (status == RT_OK && still_busy(t, &b)) {
        for (int waited = 0; waited < GRACE_US && still_busy(t, &b); waited += GRACE_STEP_US) {
            usleep(GRACE_STEP_US);
        }
        look_around(r, &b);
        if (r->watching) rt_watch_step(&r->watch, 0, 0);
        rt_timeline_free(t);
        status = read_timeline(r, options, result, end_us, &t, err);
    }
    uint64_t now_us = rt_clock_us() - r->start_us;
    if (status == RT_OK) add_lost(r, t, now_us);
    if (status == RT_OK) add_unreported(r, t, &b, now_us);
    if (status == RT_OK) status = rt_timeline_finish(t, now_us, err);
    if (status == RT_OK) status = rt_timeline_replay(t, r->directory, r->start_us, sink, err);
    rt_timeline_free(t);
    return status;
}

static rt_status run_command(const rt_run_options *options, rt_sink sink, rt_run_result *result,
                             rt_error *err) {
    struct sigaction before[HANDLED];
    run *r = calloc(1, sizeof *r);
    if (!r || !rt_scratch_open(&r->memory)) {
        free(r);
        return rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
    }
    signal_target = early_signal = 0;
    take_signals(before);
    rt_status status = find_libraries(r, options, err);
    if (status == RT_OK) status = find_command(r, options->argv[0], err);
    if (status == RT_OK) status = copy_environment(r, err);
    bool opened = status == RT_OK;
    if (opened) r->watching = rt_watch_open(&r->watch, r->directory);
    if (status == RT_OK) status = start_command(r, options, err);
    if (status == RT_OK) {
        pass_signals_to(r->child);
        status = wait_for_command(r, result, err);
    }
    give_back_signals(before);
    if (status == RT_OK) status = report(r, options, result, sink, err);
    if (opened) rt_watch_close(&r->watch);
    rt_scratch_close(&r->memory);
    free(r);
    return status;
}

const rt_observer *rt_observer_native(void) {
    static const rt_observer observer = {"dyld", run_command};
    return &observer;
}
