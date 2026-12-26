/* Hooks for starting programs, waiting for them and exiting. */
#include "channel.h"
#include "library.h"

#include <Availability.h>
#include <errno.h>
#include <fcntl.h>
#include <libproc.h>
#include <spawn.h>
#include <stdatomic.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#pragma clang diagnostic ignored "-Wunguarded-availability-new"
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

pid_t waitpid_nocancel(pid_t pid, int *status, int options) __asm("_waitpid$NOCANCEL");
int waitid_nocancel(idtype_t type, id_t id, siginfo_t *info, int options)
    __asm("_waitid$NOCANCEL");

#define LOST_ALL ((unsigned)(RT_LOST_FILES | RT_LOST_NET | RT_LOST_ENV | RT_LOST_CHILDREN))

/* ---- Reporting ---- */

static void report_plan(const rt_plan *plan, rt_start_kind kind, uint64_t proc, uint64_t parent,
                        uint64_t time_us) {
    rt_start start = {kind, plan->loads, parent, 0};
    rt_event e;
    memset(&e, 0, sizeof e);
    e.type = RT_EVENT_PROCESS;
    e.proc = proc;
    e.time_us = time_us;
    e.u.process.parent = rt_start_encode(start);
    e.u.process.path = plan->program;
    e.u.process.argv = (const char *const *)plan->args;
    e.u.process.script = plan->script;
    e.u.process.env = plan->names;
    rt_emit(&e);
    if (plan->blind) {
        memset(&e, 0, sizeof e);
        e.type = RT_EVENT_GAP;
        e.proc = proc;
        e.time_us = time_us;
        e.u.gap.reason = plan->reason;
        e.u.gap.lost = plan->lost;
        e.u.gap.what = plan->blind;
        rt_emit(&e);
        rt_ask_for_watch(proc); /* it cannot report its end, and not every parent waits */
    }
}

/* ---- What posix_spawn will do before the program starts ---- */

/*
 * It can change the directory, which relative paths count from, and open files. The system
 * does not let us read that back. Entries are found by the address of the caller's variable.
 */
#define TRACKED_ACTIONS 32
#define TRACKED_OPENS 4 /* usually input, output and errors */

typedef struct tracked_open {
    int flags;
    rt_existed existed;
    char path[RT_PATH_SIZE]; /* absolute */
} tracked_open;

typedef struct tracked_actions {
    _Atomic(const void *) owner;
    char directory[RT_PATH_SIZE]; /* empty if it stays the same */
    tracked_open opens[TRACKED_OPENS];
    size_t open_count;
} tracked_actions;

static tracked_actions tracked[TRACKED_ACTIONS];
static _Atomic(bool) tracking_failed;

static tracked_actions *find_actions(const void *owner) {
    for (size_t i = 0; owner && i < TRACKED_ACTIONS; i++) {
        if (atomic_load(&tracked[i].owner) == owner) return &tracked[i];
    }
    return NULL;
}

/* NULL if there is no room. */
static tracked_actions *track_actions(const void *owner) {
    tracked_actions *known = find_actions(owner);
    for (size_t i = 0; !known && i < TRACKED_ACTIONS; i++) {
        const void *expected = NULL;
        if (atomic_compare_exchange_strong(&tracked[i].owner, &expected, owner)) {
            known = &tracked[i];
            known->directory[0] = '\0';
            known->open_count = 0;
        }
    }
    return known;
}

/* NULL if it stays the same. */
static const char *directory_of(const tracked_actions *actions) {
    return actions && actions->directory[0] ? actions->directory : NULL;
}

static void forget_actions(const void *owner) {
    for (size_t i = 0; i < TRACKED_ACTIONS; i++) {
        const void *expected = owner;
        atomic_compare_exchange_strong(&tracked[i].owner, &expected, NULL);
    }
}

static void remember_directory(const void *owner, const char *path) {
    tracked_actions *actions = track_actions(owner);
    char *full = rt_buffer_take();
    if (actions && full && rt_absolute(directory_of(actions), path, full)) {
        strlcpy(actions->directory, full, RT_PATH_SIZE);
    } else {
        atomic_store(&tracking_failed, true);
    }
    rt_buffer_give(full);
}

static int hook_actions_init(posix_spawn_file_actions_t *actions) {
    forget_actions(actions);
    return posix_spawn_file_actions_init(actions);
}
RT_INTERPOSE(hook_actions_init, posix_spawn_file_actions_init);

static int hook_actions_destroy(posix_spawn_file_actions_t *actions) {
    forget_actions(actions);
    return posix_spawn_file_actions_destroy(actions);
}
RT_INTERPOSE(hook_actions_destroy, posix_spawn_file_actions_destroy);

static int changes_directory(posix_spawn_file_actions_t *actions, const char *path, int rc) {
    int saved = errno;
    if (rc == 0) remember_directory(actions, path);
    errno = saved;
    return rc;
}

static int changes_to_descriptor(posix_spawn_file_actions_t *actions, int fd, int rc) {
    int saved = errno;
    if (rc == 0) {
        char *path = rt_buffer_take();
        if (path && rt_fcntl(fd, F_GETPATH, path) == 0) remember_directory(actions, path);
        else atomic_store(&tracking_failed, true);
        rt_buffer_give(path);
    }
    errno = saved;
    return rc;
}

static int hook_addchdir_np(posix_spawn_file_actions_t *actions, const char *path) {
    return changes_directory(actions, path, posix_spawn_file_actions_addchdir_np(actions, path));
}
RT_INTERPOSE(hook_addchdir_np, posix_spawn_file_actions_addchdir_np);

static int hook_addfchdir_np(posix_spawn_file_actions_t *actions, int fd) {
    return changes_to_descriptor(actions, fd, posix_spawn_file_actions_addfchdir_np(actions, fd));
}
RT_INTERPOSE(hook_addfchdir_np, posix_spawn_file_actions_addfchdir_np);

#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
static int hook_addchdir(posix_spawn_file_actions_t *actions, const char *path) {
    return changes_directory(actions, path, posix_spawn_file_actions_addchdir(actions, path));
}
RT_INTERPOSE(hook_addchdir, posix_spawn_file_actions_addchdir);

static int hook_addfchdir(posix_spawn_file_actions_t *actions, int fd) {
    return changes_to_descriptor(actions, fd, posix_spawn_file_actions_addfchdir(actions, fd));
}
RT_INTERPOSE(hook_addfchdir, posix_spawn_file_actions_addfchdir);
#endif

static int hook_addopen(posix_spawn_file_actions_t *actions, int fd, const char *path,
                        int flags, mode_t mode) {
    int rc = posix_spawn_file_actions_addopen(actions, fd, path, flags, mode), saved = errno;
    if (rc != 0 || !rt_observing()) return rc;
    tracked_actions *known = track_actions(actions);
    tracked_open *next = known && known->open_count < TRACKED_OPENS
                             ? &known->opens[known->open_count] : NULL;
    if (next && rt_absolute(directory_of(known), path, next->path)) {
        next->flags = flags;
        known->open_count++;
    } else {
        rt_report_lost(RT_LOST_FILES);
    }
    errno = saved;
    return rc;
}
RT_INTERPOSE(hook_addopen, posix_spawn_file_actions_addopen);

static void look_before_opens(tracked_actions *actions) {
    for (size_t i = 0; actions && i < actions->open_count; i++) {
        tracked_open *o = &actions->opens[i];
        o->existed = rt_look_before_open(AT_FDCWD, o->path, o->flags);
    }
}

/* Whether this one is the reason that the program could not be started. */
static bool open_has_failed(const tracked_open *o, int error) {
    static const int wanted[] = {R_OK, W_OK, R_OK | W_OK, F_OK};
    if (error == EEXIST) return o->flags & O_CREAT && o->flags & O_EXCL;
    return access(o->path, wanted[o->flags & O_ACCMODE]) != 0;
}

/*
 * `error` is what posix_spawn returned. If it failed, nobody but us can have opened the
 * files. They come before the program, in order, up to the first that fails. Returns true
 * if there is one.
 */
static bool report_opens(const tracked_actions *actions, uint64_t proc, uint64_t time_us,
                         int error) {
    int saved = errno;
    bool failed = false;
    for (size_t i = 0; actions && !failed && i < actions->open_count; i++) {
        const tracked_open *o = &actions->opens[i];
        failed = error && open_has_failed(o, error);
        rt_report_open_for(proc, time_us, o->path, o->flags, failed ? error : 0, o->existed);
    }
    errno = saved;
    return failed;
}

/* ---- Starting ---- */

/* False if the call should go through untouched and unreported. */
static bool make_plan(rt_scratch *memory, const char *directory, const char *path,
                      char *const *argv, char *const *envp, rt_plan *plan) {
    int saved = errno;
    rt_session session;
    bool ok = rt_observing() && path && rt_current_session(&session) && rt_scratch_open(memory);
    if (ok) {
        rt_plan_start(&session, memory, directory, path, argv, envp, plan);
        if (!plan->starts) {
            rt_scratch_close(memory);
            ok = false;
        }
    }
    errno = saved;
    return ok;
}

/* A process that replaces its program reports before, because there is no after. */
static void report_exec(const rt_plan *plan) {
    report_plan(plan, RT_START_EXEC, (uint64_t)getpid(), (uint64_t)getppid(), rt_clock_us());
}

/* Takes back the last report_exec, with its gap. */
static void report_failed_exec(const rt_plan *plan) {
    rt_plan failed = *plan;
    failed.loads = false;
    failed.blind = NULL;
    failed.args = NULL;
    failed.names = NULL;
    report_plan(&failed, RT_START_FAILED, (uint64_t)getpid(), 0, rt_clock_us());
}

/* A program that could not be started. Searching PATH leaves many of these. */
static void report_not_started(const char *directory, const char *path, int error) {
    int saved = errno;
    if (path && error != EFAULT && *path) {
        char *full = rt_buffer_take();
        if (full && rt_absolute(directory, path, full)) rt_report_probe(full, error);
        else rt_report_lost(RT_LOST_FILES);
        rt_buffer_give(full);
    }
    errno = saved;
}

int rt_hook_execve(const char *path, char *const *argv, char *const *envp) {
    rt_scratch memory;
    rt_plan plan;
    if (!make_plan(&memory, NULL, path, argv, envp, &plan)) {
        execve(path, argv, envp);
        report_not_started(NULL, path, errno);
        return -1;
    }
    report_exec(&plan);
    execve(plan.path, plan.argv, plan.envp);
    if (plan.changed) {
        report_failed_exec(&plan);
        rt_plan_fall_back(&plan, path, argv, envp);
        report_exec(&plan);
        execve(path, argv, envp);
    }
    int error = errno;
    report_failed_exec(&plan);
    rt_scratch_close(&memory);
    errno = error;
    report_not_started(NULL, path, error);
    return -1;
}
RT_INTERPOSE(rt_hook_execve, execve);

/* The child reports itself, but perhaps not before we and Runtell are done. */
static pid_t hook_fork(void) {
    uint64_t before = rt_clock_us();
    pid_t child = fork();
    if (child > 0 && rt_observing()) {
        int saved = errno;
        rt_report_fork((uint64_t)child, (uint64_t)getpid(), before);
        errno = saved;
    }
    return child;
}
RT_INTERPOSE(hook_fork, fork);

static bool replaces_itself(const posix_spawnattr_t *attributes) {
    short flags = 0;
    return attributes && posix_spawnattr_getflags(attributes, &flags) == 0 &&
           flags & POSIX_SPAWN_SETEXEC;
}

static int hook_posix_spawn(pid_t *pid, const char *path,
                            const posix_spawn_file_actions_t *actions,
                            const posix_spawnattr_t *attributes, char *const *argv,
                            char *const *envp) {
    rt_scratch memory;
    rt_plan plan;
    tracked_actions *known = find_actions(actions);
    const char *directory = directory_of(known);
    bool blindly = actions && path && path[0] != '/' && atomic_load(&tracking_failed);
    if (blindly) rt_report_lost(LOST_ALL);
    look_before_opens(known);
    if (blindly || !make_plan(&memory, directory, path, argv, envp, &plan)) {
        int error = posix_spawn(pid, path, actions, attributes, argv, envp);
        bool opened = !report_opens(known, 0, 0, error);
        if (error != 0 && opened) report_not_started(directory, path, error);
        return error;
    }
    bool exec = replaces_itself(attributes);
    uint64_t before = rt_clock_us(); /* the child may report before we get to it */
    pid_t child = 0;
    if (exec) report_opens(known, 0, 0, 0);
    if (exec) report_exec(&plan);
    int rc = posix_spawn(&child, plan.path, actions, attributes, plan.argv, plan.envp);
    if (rc != 0 && plan.changed) {
        if (exec) report_failed_exec(&plan);
        rt_plan_fall_back(&plan, path, argv, envp);
        if (exec) report_exec(&plan);
        rc = posix_spawn(&child, path, actions, attributes, argv, envp);
    }
    if (exec) {
        report_failed_exec(&plan); /* or we would not be here */
    } else if (rc == 0) {
        report_plan(&plan, RT_START_SPAWN, (uint64_t)child, (uint64_t)getpid(), before);
        report_opens(known, (uint64_t)child, before, 0);
        if (pid) *pid = child;
    }
    rt_scratch_close(&memory);
    bool opened = rc == 0 || exec || !report_opens(known, 0, 0, rc);
    if (rc != 0 && opened) report_not_started(directory, path, rc);
    return rc;
}
RT_INTERPOSE(hook_posix_spawn, posix_spawn);

/* ---- Ending ---- */

static pid_t waited(pid_t pid, int status) {
    if (pid > 0 && rt_observing() && (WIFEXITED(status) || WIFSIGNALED(status))) {
        rt_event e;
        memset(&e, 0, sizeof e);
        e.type = RT_EVENT_EXIT;
        e.proc = (uint64_t)pid;
        e.u.exit.code = RT_EXIT_WAITED | (WIFEXITED(status) ? WEXITSTATUS(status) : 0);
        e.u.exit.signal = rt_signal_name(WIFSIGNALED(status) ? WTERMSIG(status) : 0);
        rt_emit(&e);
    }
    return pid;
}

static int waited_info(int rc, const siginfo_t *info) {
    if (rc != 0 || !info || info->si_pid <= 0) return rc;
    if (info->si_code == CLD_EXITED) {
        waited(info->si_pid, (info->si_status & 0xff) << 8);
    } else if (info->si_code == CLD_KILLED || info->si_code == CLD_DUMPED) {
        waited(info->si_pid, info->si_status & 0x7f);
    }
    return rc;
}

/*
 * Children that nobody has waited for. A program that was killed cannot report that itself,
 * and once we are gone nobody can ask. They stay as they are: another thread may be about
 * to wait for them.
 */
static void report_children(void) {
    siginfo_t info;
    if (waitid(P_ALL, 0, &info, WEXITED | WNOHANG | WNOWAIT) != 0) return; /* the usual case */
    pid_t *children = (pid_t *)(void *)rt_buffer_take();
    int size = children ? proc_listpids(PROC_PPID_ONLY, (uint32_t)getpid(), children,
                                        RT_PATH_SIZE) : 0;
    for (int i = 0; i < size / (int)sizeof *children; i++) {
        memset(&info, 0, sizeof info);
        int rc = waitid(P_PID, (id_t)children[i], &info, WEXITED | WNOHANG | WNOWAIT);
        if (rc == 0 && info.si_pid == 0) rt_ask_for_watch((uint64_t)children[i]);
        else waited_info(rc, &info);
    }
    rt_buffer_give((char *)children);
}

/* Everything ends up here, also returning from main. */
void rt_hook_exit(int code) {
    if (rt_observing()) {
        rt_event e;
        rt_network_settle();
        report_children();
        memset(&e, 0, sizeof e);
        e.type = RT_EVENT_EXIT;
        e.u.exit.code = code & 0xff;
        rt_emit(&e);
    }
    _exit(code);
}
RT_INTERPOSE(rt_hook_exit, _exit);

void rt_report_waited(pid_t pid, int status) {
    waited(pid, status);
}

static pid_t hook_waitpid(pid_t pid, int *status, int options) {
    int own = 0;
    pid_t child = waitpid(pid, status ? status : &own, options);
    return waited(child, child > 0 && status ? *status : own);
}
RT_INTERPOSE(hook_waitpid, waitpid);

static pid_t hook_waitpid_nocancel(pid_t pid, int *status, int options) {
    int own = 0;
    pid_t child = waitpid_nocancel(pid, status ? status : &own, options);
    return waited(child, child > 0 && status ? *status : own);
}
RT_INTERPOSE(hook_waitpid_nocancel, waitpid_nocancel);

static pid_t hook_wait(int *status) {
    int own = 0;
    pid_t child = wait(status ? status : &own);
    return waited(child, child > 0 && status ? *status : own);
}
RT_INTERPOSE(hook_wait, wait);

static pid_t hook_wait3(int *status, int options, struct rusage *usage) {
    int own = 0;
    pid_t child = wait3(status ? status : &own, options, usage);
    return waited(child, child > 0 && status ? *status : own);
}
RT_INTERPOSE(hook_wait3, wait3);

static pid_t hook_wait4(pid_t pid, int *status, int options, struct rusage *usage) {
    int own = 0;
    pid_t child = wait4(pid, status ? status : &own, options, usage);
    return waited(child, child > 0 && status ? *status : own);
}
RT_INTERPOSE(hook_wait4, wait4);

static int hook_waitid(idtype_t type, id_t id, siginfo_t *info, int options) {
    return waited_info(waitid(type, id, info, options), info);
}
RT_INTERPOSE(hook_waitid, waitid);

static int hook_waitid_nocancel(idtype_t type, id_t id, siginfo_t *info, int options) {
    return waited_info(waitid_nocancel(type, id, info, options), info);
}
RT_INTERPOSE(hook_waitid_nocancel, waitid_nocancel);
