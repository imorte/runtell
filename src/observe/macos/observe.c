/*
 * The macOS observer: starts the command with our library loaded into it, waits, and
 * passes on what the library has written.
 */
#include "runtell/observer.h"
#include "channel.h"
#include "copy.h"
#include "plan.h"
#include "requests.h"
#include "segment.h"
#include "timeline.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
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
#define WAIT_STEP_US 100000

extern char **environ;

typedef struct run {
    char library[PATH_MAX];
    char directory[PATH_MAX];
    rt_session session;
    rt_scratch memory;
    char program[RT_PATH_SIZE]; /* as found in PATH */
    char **env;
    rt_plan plan;
    pid_t child;
    uint64_t start_us;
    rt_signals signals;
    rt_requests requests;
} run;

/* ---- Finding ---- */

/* Programs under observation have to ask for this, see requests.h. */
static bool make_copy(const rt_session *session, const char *source, char out[RT_PATH_SIZE]) {
    return rt_copy_make(session->directory, session->library, source) &&
           rt_copy_request(session->directory, session->runtell, source, out);
}

/* Programs run in other directories, so the paths they get must be absolute. */
static rt_status find_library(run *r, const rt_run_options *options, rt_error *err) {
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
    if (n >= PATH_MAX || strchr(r->library, ':')) {
        return rt_fail(err, RT_ERR_IO, 0, "%s: this path cannot be passed to dyld", directory);
    }
    if (access(r->library, R_OK) != 0) {
        return rt_fail(err, RT_ERR_IO, 0, "cannot use %s: %s", r->library, strerror(errno));
    }
    r->session.library = r->library;
    r->session.directory = r->directory;
    r->session.self = r->session.runtell = (uint64_t)getpid();
    r->session.reachable = true;
    r->session.copy = make_copy;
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

/* ---- Running ---- */

/*
 * If SIGCHLD is ignored, which programs inherit, the system throws away how our children
 * end. So the command starts with it, but does not run before we have changed it for us.
 */
static int start_as_planned(run *r) {
    struct sigaction action, before;
    posix_spawnattr_t attributes;
    sigaction(SIGCHLD, NULL, &before);
    rt_requests_step(&r->requests, 0, 0, NULL); /* signals so far have not reached it */
    r->start_us = rt_clock_us();
    if (before.sa_handler != SIG_IGN) {
        return posix_spawn(&r->child, r->plan.path, NULL, NULL, r->plan.argv, r->plan.envp);
    }
    int error = posix_spawnattr_init(&attributes);
    if (error != 0) return error;
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_START_SUSPENDED);
    error = posix_spawn(&r->child, r->plan.path, NULL, &attributes, r->plan.argv, r->plan.envp);
    posix_spawnattr_destroy(&attributes);
    if (error != 0) return error;
    memset(&action, 0, sizeof action);
    action.sa_handler = SIG_DFL;
    sigaction(SIGCHLD, &action, NULL);
    kill(r->child, SIGCONT);
    return 0;
}

/* Plans and starts one program. The original call is made if the changed one fails. */
static int start_program(run *r, const char *path, char *const *argv) {
    rt_plan_start(&r->session, &r->memory, NULL, path, argv, r->env, &r->plan);
    int error = start_as_planned(r);
    if (error == 0 || error == ENOEXEC || !r->plan.changed) return error;
    rt_plan_fall_back(&r->plan, path, argv, r->env);
    return start_as_planned(r);
}

/* A file without #! is a script for sh; the kernel leaves that to its callers. */
static int start_with_shell(run *r, char *const *argv) {
    size_t count = 0;
    while (argv[count]) count++;
    char **list = rt_scratch_alloc(&r->memory, (count + 2) * sizeof *list);
    if (!list) return ENOMEM;
    list[0] = (char *)(uintptr_t) "sh";
    list[1] = r->program;
    for (size_t i = 1; i <= count; i++) list[i + 1] = argv[i];
    const char *program = r->plan.program;
    int error = start_program(r, _PATH_BSHELL, list);
    r->plan.program = program;
    return error;
}

static rt_status start_command(run *r, const rt_run_options *options, rt_error *err) {
    char *const *argv = (char *const *)(uintptr_t)options->argv;
    int error = start_program(r, r->program, argv);
    if (error == ENOEXEC) error = start_with_shell(r, argv);
    if (error == 0) return RT_OK;
    return rt_fail(err, RT_ERR_NOT_RUNNABLE, 0, "%s: %s", options->argv[0], strerror(error));
}

static void wait_for_command(run *r, rt_run_result *result) {
    int status = 0, seen = 0;
    rt_requests_watch(&r->requests, r->child);
    rt_signals_pass_on_kept(&r->signals, r->child);
    for (;;) {
        /* Besides waiting for news, look now and then: never hang if they are lost. */
        rt_requests_step(&r->requests, r->child, WAIT_STEP_US, &seen);
        pid_t ended = waitpid(r->child, &status, WNOHANG | WUNTRACED);
        if (ended == r->child && WIFSTOPPED(status)) {
            raise(SIGSTOP); /* the shell that has started us must notice */
        } else if (ended == r->child) {
            break;
        } else if (ended < 0 && errno != EINTR) {
            status = seen; /* nobody else can wait for it, but do not hang */
            break;
        }
    }
    result->signal = WIFSIGNALED(status) ? WTERMSIG(status) : 0;
    result->code = WIFEXITED(status) ? WEXITSTATUS(status) : 0;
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
    for (; m->next < m->r->requests.count; m->next++) {
        const rt_exit *x = &m->r->requests.exits[m->next];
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

/* Reads everything written so far. */
static void read_timeline(const run *r, const rt_run_options *options, const rt_run_result *result,
                          uint64_t end_us, rt_timeline *t) {
    merge m = {r, t, 0};
    rt_sink into = {add_merged, &m};
    rt_timeline_clear(t, (uint64_t)r->child);
    add_command_start(r, options, t);
    /* If it fails it has passed on a gap. */
    rt_segments_replay(r->directory, r->start_us, (uint64_t)r->child, into, NULL);
    add_exits_until(&m, UINT64_MAX);
    add_exit(t, r->child, end_us, result->code, result->signal);
}

/* The command has run: from here on every problem is a gap, not an error. */
static void report(run *r, const rt_run_options *options, const rt_run_result *result,
                   rt_timeline *t, rt_sink sink) {
    uint64_t end_us = rt_clock_us() - r->start_us;
    rt_requests_step(&r->requests, 0, 0, NULL);
    read_timeline(r, options, result, end_us, t);
    if (rt_timeline_running(t)) {
        for (int waited = 0; waited < GRACE_US && rt_timeline_running(t);
             waited += GRACE_STEP_US) {
            rt_requests_step(&r->requests, 0, GRACE_STEP_US, NULL);
        }
        read_timeline(r, options, result, end_us, t);
    }
    uint64_t now_us = rt_clock_us() - r->start_us;
    add_lost(r, t, now_us);
    rt_timeline_finish(t, now_us);
    rt_timeline_replay(t, r->directory, r->start_us, sink);
}

static rt_status run_command(const rt_run_options *options, rt_sink sink, rt_run_result *result,
                             rt_error *err) {
    /* Everything that can fail for lack of memory comes before the start. */
    run *r = calloc(1, sizeof *r);
    rt_timeline *t = rt_timeline_new();
    if (!r || !t || !rt_scratch_open(&r->memory)) {
        rt_timeline_free(t);
        free(r);
        return rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
    }
    rt_status status = find_library(r, options, err);
    if (status == RT_OK) status = find_command(r, options->argv[0], err);
    if (status == RT_OK) status = copy_environment(r, err);
    if (status == RT_OK) {
        struct sigaction child_action;
        sigaction(SIGCHLD, NULL, &child_action);
        status = rt_requests_open(&r->requests, r->directory, r->library, &r->signals, err);
        if (status == RT_OK) status = start_command(r, options, err);
        if (status == RT_OK) {
            wait_for_command(r, result);
            report(r, options, result, t, sink);
        }
        rt_requests_close(&r->requests);
        sigaction(SIGCHLD, &child_action, NULL);
    }
    rt_scratch_close(&r->memory);
    rt_timeline_free(t);
    free(r);
    return status;
}

const rt_observer *rt_observer_native(void) {
    static const rt_observer observer = {"dyld", run_command};
    return &observer;
}
