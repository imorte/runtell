/* Turns system calls into events. */
#include "follow.h"
#include "library.h"
#include "library/report.h"
#include "remote.h"

#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <linux/io_uring.h>
#include <linux/ptrace.h>
#include <linux/sched.h>
#include <linux/seccomp.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/xattr.h>
#include <unistd.h>

#ifndef SECCOMP_FILTER_FLAG_NEW_LISTENER
#define SECCOMP_FILTER_FLAG_NEW_LISTENER (1ul << 3)
#endif

/* ---- Events ---- */

static const char *program_path(const rt_process *process) {
    return process->program ? process->program->path : "/unknown";
}

static void send_event(rt_tracer *t, const rt_process *process, rt_event *e) {
    e->proc = (uint64_t)process->pid;
    e->time_us = rt_shared_now(t->shared);
    rt_queue_event(&t->queue, e);
}

static void send_gap(rt_tracer *t, rt_process *process, rt_gap_reason reason, unsigned lost) {
    rt_event e = {.type = RT_EVENT_GAP};
    process->gaps[reason] |= (unsigned char)lost;
    e.u.gap.reason = reason;
    e.u.gap.lost = lost;
    /* The start of the program was seen, and that is all there is to see. */
    if (process->program && process->program->env) e.u.gap.lost &= ~(unsigned)RT_LOST_ENV;
    e.u.gap.what = program_path(process);
    if (e.u.gap.lost) send_event(t, process, &e);
}

/*
 * After fork a process runs the same program as its parent, usually only to start
 * another one right away. It is reported when it does something else first.
 */
static void announce(rt_tracer *t, rt_process *process) {
    if (process->announced) return;
    process->announced = true;
    const rt_program *program = process->program;
    rt_process *parent = rt_tasks_process(&t->tasks, process->parent);
    if (parent) announce(t, parent);
    rt_event e = {.type = RT_EVENT_PROCESS};
    e.u.process.parent = (uint64_t)process->parent;
    e.u.process.path = program_path(process);
    if (program) {
        e.u.process.argv = program->argv;
        e.u.process.script = program->script;
        /* The parent can be another program by now. */
        e.u.process.same_env = process->forked && parent && parent->program == program;
        if (!program->env) e.u.process.same_env = false;
        if (!e.u.process.same_env) e.u.process.env = program->env;
    }
    send_event(t, process, &e);
    /* Keep a lost argument list with the program it belongs to, even after exec. */
    if (program && !program->argv) send_gap(t, process, RT_GAP_DROPPED, RT_LOST_ARGUMENTS);
    if (!program || !program->env) {
        send_gap(t, process, program ? program->hidden : RT_GAP_DROPPED, RT_LOST_ENV);
    }
    if (program && program->foreign) {
        send_gap(t, process, RT_GAP_ARCH, RT_LOST_FILES | RT_LOST_NET);
    }
    if (process->supervised) send_gap(t, process, RT_GAP_TRACE, RT_LOST_FILES | RT_LOST_NET);
}

void rt_follow_event(rt_tracer *t, rt_process *process, rt_event *event) {
    announce(t, process);
    send_event(t, process, event);
}

void rt_follow_gap(rt_tracer *t, rt_process *process, rt_gap_reason reason, unsigned lost) {
    if (process->starting) return;
    announce(t, process);
    if ((process->gaps[reason] & lost) == lost) return;
    send_gap(t, process, reason, lost);
}

static uint64_t file_at(rt_tracer *t, rt_process *process, uint64_t time_us, rt_file_op op,
                        rt_result result, const char *path, const char *to, rt_existed existed) {
    if (!path || (op == RT_FILE_RENAME && !to)) return 0;
    rt_event e = {.type = RT_EVENT_FILE, .proc = (uint64_t)process->pid, .time_us = time_us};
    e.u.file.op = op;
    e.u.file.result = result;
    e.u.file.path = path;
    e.u.file.to = to;
    if (result == RT_RESULT_OK) e.u.file.existed = existed;
    return rt_queue_event(&t->queue, &e);
}

/* `existed` is about `path`, or about `to` for a rename. */
static void change(rt_tracer *t, rt_process *process, rt_file_op op, rt_result result,
                   const char *path, const char *to, rt_existed existed) {
    if (path) announce(t, process);
    file_at(t, process, rt_shared_now(t->shared), op, result, path, to, existed);
}

static void file(rt_tracer *t, rt_process *process, rt_file_op op, rt_result result,
                 const char *path) {
    change(t, process, op, result, path, NULL, RT_EXISTED_UNKNOWN);
}

/* ---- Paths ---- */

static char *join(const char *base, const char *path) {
    while (path[0] == '.' && path[1] == '/') {
        path++;
        while (path[0] == '/') path++;
    }
    if (strcmp(path, ".") == 0 || path[0] == '\0') return strdup(base);
    size_t length = strlen(base);
    while (length > 0 && base[length - 1] == '/') length--;
    while (path[0] == '/') path++;
    size_t size = length + strlen(path) + 2;
    char *joined = malloc(size);
    if (!joined) return NULL;
    memcpy(joined, base, length);
    joined[length] = '/';
    memcpy(joined + length + 1, path, size - length - 1);
    return joined;
}

void rt_follow_hidden(rt_tracer *t, rt_process *process, int error, unsigned lost) {
    switch (error) {
    case 0:
    case ENOENT: /* no such descriptor */
    case ESRCH:  /* the process was killed */
    case EFAULT: /* no such address */
    case EINVAL: /* the descriptor is not a file */
        break;
    case EPERM:
    case EACCES:
    case ENOSYS:
        rt_follow_gap(t, process, RT_GAP_PROTECTED, lost);
        break;
    default: /* such as a path that is too long for the system to tell */
        rt_follow_gap(t, process, RT_GAP_DROPPED, lost);
        break;
    }
}

static void report_hidden(rt_tracer *t, rt_process *process, int error) {
    rt_follow_hidden(t, process, error, RT_LOST_FILES);
}

/*
 * Returns the absolute path, or NULL if there is none to report. An empty path means the
 * descriptor itself. If `look` is set, `task->existed` tells whether something is there.
 */
static char *absolute_path(rt_task *task, const char *path, int dir, bool below_dir, bool look) {
    char base[RT_LINK_SIZE] = "", descriptor[24];
    const char *start = "cwd"; /* where the path starts, in /proc */
    bool own_view = task->process->own_view;
    if (path[0] == '\0') return NULL;
    bool absolute = path[0] == '/' && !below_dir;
    if (absolute) {
        start = "root";
    } else if (dir != AT_FDCWD) {
        snprintf(descriptor, sizeof descriptor, "fd/%d", dir);
        start = descriptor;
    }
    if ((!absolute || own_view) && !rt_remote_link(task->tid, start, base)) {
        task->hidden = errno;
        return NULL;
    }
    if (own_view && !rt_remote_same_file(task->tid, start, base, path)) {
        task->hidden = EXDEV;
        return NULL;
    }
    if (look) task->existed = rt_remote_existed(task->tid, start, path, own_view, below_dir);
    char *joined = join(base, path);
    if (!joined) task->hidden = ENOMEM;
    return joined;
}

static char *argument(rt_task *task, uint64_t address, int dir, bool below_dir, bool look) {
    char path[PATH_MAX];
    if (address == 0) return NULL;
    if (!rt_remote_path(task->tid, address, path)) {
        task->hidden = errno;
        return NULL;
    }
    return absolute_path(task, path, dir, below_dir, look);
}

char *rt_follow_path(rt_task *task, const char *path) {
    return absolute_path(task, path, AT_FDCWD, false, false);
}

/* The file behind a descriptor, `name` in /proc. False if there is none to report. */
static bool descriptor_path(rt_tracer *t, rt_task *task, const char *name, char *path) {
    if (!rt_remote_link(task->tid, name, path)) {
        report_hidden(t, task->process, errno);
        return false;
    }
    if (strncmp(path, "/memfd:", 7) == 0) return false; /* generated code, not a file */
    if (task->process->own_view && !rt_remote_same_file(task->tid, name, path, "")) {
        report_hidden(t, task->process, EXDEV);
        return false;
    }
    return true;
}

/*
 * Something was changed through a descriptor: rights, owner, times or attributes. The path
 * that the system tells may be of the past.
 */
static void change_descriptor(rt_tracer *t, rt_task *task, rt_result result) {
    char path[RT_LINK_SIZE], name[24] = "cwd";
    struct stat named, st;
    if (task->fd != AT_FDCWD) snprintf(name, sizeof name, "fd/%d", task->fd);
    if (!descriptor_path(t, task, name, path)) return;
    int error = lstat(path, &named) == 0 ? 0 : errno;
    bool known = rt_remote_stat(task->tid, name, &st);
    if (known && (error == ENOENT ||
                  (!error && (named.st_dev != st.st_dev || named.st_ino != st.st_ino)))) {
        /* Without any name nobody will see the change. */
        if (st.st_nlink > 0) report_hidden(t, task->process, EXDEV);
        return;
    }
    change(t, task->process, RT_FILE_WRITE, result, path, NULL, RT_EXISTED_YES);
}

/* ---- Files opened for reading ---- */

static rt_opened *find_opened(rt_process *process, int fd) {
    for (size_t i = 0; i < RT_OPENED; i++) {
        if (process->opened[i].fd == fd) return &process->opened[i];
    }
    return NULL;
}

static void remember(rt_process *process, int fd, uint64_t position, bool loaded) {
    rt_opened *o = find_opened(process, fd);
    if (!o) o = &process->opened[process->next_opened++ % RT_OPENED];
    o->fd = fd;
    o->loaded = loaded;
    o->position = position;
}

static void forget(rt_process *process, int fd) {
    rt_opened *o = find_opened(process, fd);
    if (o) o->fd = -1;
}

/* A library can be mapped in several pieces. */
static void mapped(rt_tracer *t, rt_task *task, rt_result result) {
    rt_process *process = task->process;
    rt_opened *o = find_opened(process, task->fd);
    if (o && o->loaded) return;
    if (o && result == RT_RESULT_OK && rt_queue_make_load(&t->queue, o->position)) {
        o->loaded = true;
        return;
    }
    char path[RT_LINK_SIZE], name[24];
    snprintf(name, sizeof name, "fd/%d", task->fd);
    if (!descriptor_path(t, task, name, path)) return;
    file(t, process, RT_FILE_LOAD, result, path);
    remember(process, task->fd, 0, true);
}

/*
 * Our own library is not reported. The loader opens it and maps it right after that, and there
 * is no need to wait for the end of either call.
 */
static bool is_our_library(const rt_tracer *t, rt_task *task) {
    char path[RT_LINK_SIZE], name[24];
    rt_process *process = task->process;
    if (process->loading == RT_LOADED) return false;
    if (task->call->kind == RT_CALL_OPEN && task->path &&
        strcmp(task->path, t->library.path) == 0) {
        process->loading = RT_OPENED_LIBRARY;
        return true;
    }
    if (task->call->kind != RT_CALL_MAP || process->loading != RT_OPENED_LIBRARY) return false;
    snprintf(name, sizeof name, "fd/%d", task->fd);
    if (!rt_remote_link(task->tid, name, path) || strcmp(path, t->library.path) != 0) return false;
    process->loading = RT_LOADED;
    return true;
}

/* ---- Calls ---- */

/*
 * The other calls tell it by their result: they work only with something new, or only with
 * something that is there.
 */
static bool must_look(const rt_call *call, uint64_t flags) {
    switch (call->kind) {
    case RT_CALL_OPEN:
    case RT_CALL_OPENAT2:
    case RT_CALL_CREAT:
        return (flags & (O_CREAT | O_EXCL | O_PATH)) == O_CREAT;
    case RT_CALL_RENAME:
        return !(flags & (RENAME_NOREPLACE | RENAME_EXCHANGE));
    default:
        return false;
    }
}

/* The filter may forbid what our library does, and even end the program for it. */
static void filters_itself(rt_tracer *t, rt_task *task, bool on) {
    if (task->process->filtered == on) return;
    task->process->filtered = task->silenced = on;
    rt_report_silence(t, task->process, on);
}

bool rt_follow_enter(rt_tracer *t, rt_task *task, const rt_call *call) {
    rt_process *process = task->process;
    const uint64_t *args = task->args;
    rt_task_forget_call(task);
    if (process->gaps[RT_GAP_ARCH]) return false;
    if (process->starting && call->kind != RT_CALL_EXEC) return false;

    task->flags = call->flags < 0 ? 0 : args[call->flags];
    bool below_dir = false;
    switch (call->kind) {
    case RT_CALL_OPENAT2: {
        struct {
            uint64_t flags, mode, resolve;
        } how;
        if (!rt_remote_read(task->tid, args[call->flags], &how, sizeof how)) {
            report_hidden(t, process, errno);
            return false;
        }
        task->flags = how.flags;
        below_dir = how.resolve & 0x10; /* RESOLVE_IN_ROOT */
        break;
    }
    case RT_CALL_CREAT:
        task->flags = O_CREAT | O_WRONLY | O_TRUNC;
        break;
    case RT_CALL_MAP:
        task->fd = (int)args[4];
        break;
    case RT_CALL_RING:
        task->flags = args[1];
        break;
    case RT_CALL_SUBMIT:
        if (process->gaps[RT_GAP_TRACE] & RT_LOST_NET) return false;
        if (args[3] & IORING_ENTER_REGISTERED_RING ||
            !rt_remote_ring_is_harmless(task->tid, (int)args[0])) {
            rt_follow_gap(t, process, RT_GAP_TRACE, RT_LOST_FILES | RT_LOST_NET);
        }
        return false;
    case RT_CALL_VIEW:
        if (call->number == SYS_unshare && !(args[0] & CLONE_NEWNS)) return false;
        break;
    case RT_CALL_PTRACE:
        if (args[0] != PTRACE_TRACEME && args[0] != PTRACE_ATTACH && args[0] != PTRACE_SEIZE) {
            return false;
        }
        break;
    case RT_CALL_SECCOMP:
        if ((unsigned)args[0] > SECCOMP_SET_MODE_FILTER) return false; /* only asks */
        task->flags = args[1];
        task->call = call;
        filters_itself(t, task, true);
        return true;
    case RT_CALL_PRCTL:
        if ((unsigned)args[0] != PR_SET_SECCOMP) {
            rt_report_read(t, task);
            return false;
        }
        task->call = call;
        filters_itself(t, task, true);
        return true;
    case RT_CALL_CONNECT:
    case RT_CALL_BIND:
    case RT_CALL_LISTEN:
    case RT_CALL_SEND:
    case RT_CALL_SEND_MESSAGE:
    case RT_CALL_SEND_MANY:
    case RT_CALL_ASK_ERROR:
        return rt_net_enter(t, task, call);
    default:
        break;
    }
    bool look = must_look(call, task->flags);
    int dir = call->dir < 0 ? AT_FDCWD : (int)args[call->dir];
    int to_dir = call->to_dir < 0 ? AT_FDCWD : (int)args[call->to_dir];
    if (call->path >= 0) {
        task->path = argument(task, args[call->path], dir, below_dir, look && call->to < 0);
    }
    if (call->to >= 0) task->to = argument(task, args[call->to], to_dir, false, look);
    task->call = call;
    if (call->number == SYS_execveat && !task->path && args[4] & AT_EMPTY_PATH) {
        char name[24], path[RT_LINK_SIZE];
        snprintf(name, sizeof name, "fd/%d", dir);
        if (descriptor_path(t, task, name, path)) task->path = strdup(path);
    }
    if (is_our_library(t, task)) return false;
    if (call->kind == RT_CALL_EXEC) {
        rt_report_give_back(t, process); /* afterwards the parent would already be running */
        return true; /* if it works, the program will be known */
    }
    report_hidden(t, process, task->hidden);
    if (call->kind == RT_CALL_CHANGE && call->dir >= 0 && !task->path && !task->hidden) {
        task->fd = dir;
        return true;
    }
    return call->path < 0 || task->path || task->to;
}

rt_result rt_follow_result(int64_t value) {
    if (value >= 0) return RT_RESULT_OK;
    switch (-value) {
    case ENOENT:
    case ENOTDIR:
        return RT_RESULT_MISSING;
    case EACCES:
    case EPERM:
        return RT_RESULT_DENIED;
    default:
        return RT_RESULT_ERROR;
    }
}

/* "Not a link" and "no such attribute" are answers, not failures. */
static rt_result to_probe_result(int64_t value) {
    switch (-value) {
    case EINVAL:
    case ENODATA:
    case ERANGE:
    case EOPNOTSUPP:
        return RT_RESULT_OK;
    default:
        return rt_follow_result(value);
    }
}

static void opened(rt_tracer *t, rt_task *task, int64_t value) {
    rt_process *process = task->process;
    rt_result result = rt_follow_result(value);
    int fd = value >= 0 ? (int)value : -1;
    int flags = (int)task->flags;
    char found[RT_LINK_SIZE], name[24];
    const char *path = task->path;
    rt_existed existed = task->existed;
    if (!(flags & O_CREAT)) existed = RT_EXISTED_YES;
    else if (flags & O_EXCL) existed = RT_EXISTED_NO;
    if (fd >= 0) forget(process, fd);
    if (task->call->kind == RT_CALL_OPEN_HANDLE && fd >= 0) {
        snprintf(name, sizeof name, "fd/%d", fd);
        if (descriptor_path(t, task, name, found)) path = found;
    }
    /*
     * O_TMPFILE makes a file without a name in this directory. Nobody else can see it,
     * and it is gone at the end unless linkat gives it a name.
     */
    if (flags & O_PATH || (flags & O_TMPFILE) == O_TMPFILE) {
        file(t, process, RT_FILE_PROBE, result, path);
        return;
    }
    bool reads = (flags & O_ACCMODE) != O_WRONLY;
    bool writes = (flags & O_ACCMODE) != O_RDONLY || flags & (O_CREAT | O_TRUNC);
    if (!writes &&
        (flags & O_DIRECTORY || (fd >= 0 && rt_remote_is_directory(task->tid, fd)))) {
        /* Here "not a directory" does not mean that there is nothing. */
        if (value == -ENOTDIR) result = RT_RESULT_ERROR;
        file(t, process, RT_FILE_LIST, result, path);
        return;
    }
    if (path) announce(t, process);
    uint64_t now = rt_shared_now(t->shared);
    if (writes) file_at(t, process, now, RT_FILE_WRITE, result, path, NULL, existed);
    if (reads) {
        uint64_t position =
            file_at(t, process, now, RT_FILE_READ, result, path, NULL, RT_EXISTED_UNKNOWN);
        if (fd >= 0 && !writes) remember(process, fd, position, false);
    }
}

void rt_follow_leave(rt_tracer *t, rt_task *task, int64_t value) {
    rt_process *process = task->process;
    const rt_call *call = task->call;
    if (call && process->starting && value == -ENOEXEC) {
        /* No "#!", so now we ask /bin/sh to run it. */
        free(process->script);
        process->script = task->path;
        task->path = NULL;
    }
    /*
     * A call that this system does not have did nothing. From 512 on it was
     * interrupted by a signal and will be made again.
     */
    bool again = value <= -512 && value >= -516;
    if (again && call && call->kind == RT_CALL_CONNECT) {
        value = -EINTR; /* here the attempt goes on even without the call */
        again = false;
    }
    if (!call || process->starting || value == -ENOSYS || again) {
        rt_task_forget_call(task);
        return;
    }
    rt_result result = rt_follow_result(value);
    switch (call->kind) {
    case RT_CALL_OPEN:
    case RT_CALL_OPENAT2:
    case RT_CALL_CREAT:
    case RT_CALL_OPEN_HANDLE:
        opened(t, task, value);
        break;
    case RT_CALL_PROBE:
        file(t, process, RT_FILE_PROBE, to_probe_result(value), task->path);
        break;
    case RT_CALL_CHDIR: /* otherwise it shows in the paths that follow */
        if (value == -ENOTDIR) result = RT_RESULT_ERROR; /* it may be a file */
        if (result != RT_RESULT_OK) file(t, process, RT_FILE_PROBE, result, task->path);
        break;
    case RT_CALL_CREATE:
        change(t, process, RT_FILE_WRITE, result, task->path, NULL, RT_EXISTED_NO);
        break;
    case RT_CALL_CHANGE:
        if (task->path) {
            change(t, process, RT_FILE_WRITE, result, task->path, NULL, RT_EXISTED_YES);
        } else if (value != -ENOENT && value != -EFAULT && value != -EBADF) {
            /* Those three mean that there was neither a path nor a usable descriptor. */
            change_descriptor(t, task, result);
        }
        break;
    case RT_CALL_MKDIR:
        file(t, process, RT_FILE_MKDIR, result, task->path);
        break;
    case RT_CALL_DELETE:
        file(t, process, RT_FILE_DELETE, result, task->path);
        break;
    case RT_CALL_RENAME:
        if (task->flags & RENAME_EXCHANGE && result == RT_RESULT_OK) {
            /* Both are still there, each with what was in the other one. */
            change(t, process, RT_FILE_WRITE, result, task->path, NULL, RT_EXISTED_YES);
            change(t, process, RT_FILE_WRITE, result, task->to, NULL, RT_EXISTED_YES);
            break;
        }
        change(t, process, RT_FILE_RENAME, result, task->path, task->to,
               task->flags & RENAME_NOREPLACE ? RT_EXISTED_NO : task->existed);
        break;
    case RT_CALL_CHROOT:
        file(t, process, RT_FILE_PROBE, result, task->path);
        if (result == RT_RESULT_OK) process->own_view = true;
        break;
    case RT_CALL_VIEW:
        if (result == RT_RESULT_OK) process->own_view = true;
        break;
    case RT_CALL_EXEC: /* it failed, or the thread would not have come back */
        if (process->filtered) rt_report_silence(t, process, true);
        report_hidden(t, process, task->hidden);
        file(t, process, RT_FILE_PROBE, result, task->path);
        break;
    case RT_CALL_MAP:
        mapped(t, task, result);
        break;
    case RT_CALL_RING: {
        /* The system can also fetch the requests by itself, without any call. */
        struct io_uring_params params;
        size_t size = offsetof(struct io_uring_params, flags) + sizeof params.flags;
        if (result != RT_RESULT_OK) break;
        if (!rt_remote_read(task->tid, task->flags, &params, size) ||
            params.flags & IORING_SETUP_SQPOLL) {
            rt_follow_gap(t, process, RT_GAP_TRACE, RT_LOST_FILES | RT_LOST_NET);
        }
        break;
    }
    case RT_CALL_PTRACE: /* a process can have only one tracer, and that is us */
        if (value == -EPERM) rt_follow_gap(t, process, RT_GAP_TRACE, RT_LOST_CHILDREN);
        break;
    case RT_CALL_BIND:
        if (task->path && task->path[0] == '/') {
            change(t, process, RT_FILE_WRITE, result, task->path, NULL, RT_EXISTED_NO);
        }
        rt_net_leave(t, task, value);
        break;
    case RT_CALL_CONNECT:
    case RT_CALL_LISTEN:
    case RT_CALL_SEND:
    case RT_CALL_SEND_MESSAGE:
    case RT_CALL_SEND_MANY:
    case RT_CALL_ASK_ERROR:
        rt_net_leave(t, task, value);
        break;
    case RT_CALL_PRCTL:
    case RT_CALL_SECCOMP: /* stays with everything that it starts */
        if (value < 0 && task->silenced) filters_itself(t, task, false);
        if (value < 0 || !(task->flags & SECCOMP_FILTER_FLAG_NEW_LISTENER)) break;
        process->supervised = true;
        rt_follow_gap(t, process, RT_GAP_TRACE, RT_LOST_FILES | RT_LOST_NET);
        break;
    case RT_CALL_RESTRICT: /* the next program may not be able to read our library */
        if (value == 0) process->restricted = true;
        break;
    case RT_CALL_FOREIGN:
        rt_follow_gap(t, process, RT_GAP_ARCH, RT_LOST_FILES | RT_LOST_NET);
        break;
    default:
        break;
    }
    rt_task_forget_call(task);
}

void rt_follow_ending(rt_tracer *t, rt_task *task) {
    rt_task_set_ending(task, true);
    if (task->process->threads == 0) rt_report_give_back(t, task->process);
    rt_report_end(t, task);
    rt_net_settle(t, task);
}

/* True for calls that can leave something different on the disk. */
static bool may_write(const rt_call *call, uint64_t flags) {
    switch (call->kind) {
    case RT_CALL_OPEN:
    case RT_CALL_OPENAT2:
    case RT_CALL_CREAT:
    case RT_CALL_OPEN_HANDLE:
        return !(flags & O_PATH) && (flags & (O_ACCMODE | O_CREAT | O_TRUNC)) != O_RDONLY;
    case RT_CALL_CREATE:
    case RT_CALL_BIND:
    case RT_CALL_CHANGE:
    case RT_CALL_MKDIR:
    case RT_CALL_DELETE:
    case RT_CALL_RENAME:
        return true;
    default:
        return false;
    }
}

/* True if the disk shows that a call was not made: what it does has not happened. */
static bool was_not_made(const rt_task *task) {
    struct stat st;
    if (!task->path) return false;
    switch (task->call->kind) {
    case RT_CALL_OPEN:
    case RT_CALL_OPENAT2:
    case RT_CALL_CREAT:
    case RT_CALL_CREATE:
    case RT_CALL_BIND:
    case RT_CALL_MKDIR:
        return lstat(task->path, &st) != 0 && errno == ENOENT;
    case RT_CALL_RENAME:
        if (task->flags & RENAME_EXCHANGE) return false;
        return lstat(task->path, &st) == 0;
    case RT_CALL_DELETE:
        return lstat(task->path, &st) == 0;
    default:
        return false;
    }
}

void rt_follow_lost(rt_tracer *t, rt_task *task) {
    if (task->call && task->call->kind == RT_CALL_BIND && (!task->path || task->path[0] != '/')) {
        return;
    }
    if (!task->call || !may_write(task->call, task->flags) || was_not_made(task)) return;
    rt_follow_gap(t, task->process, RT_GAP_DROPPED, RT_LOST_FILES);
}

/* ---- Processes ---- */

/*
 * A traced program does not get the privileges its file would give it, sudo for
 * instance. It runs, but not the way it would have.
 */
static bool lost_privileges(const rt_tracer *t, pid_t pid) {
    char name[32];
    struct stat program, process;
    if (!atomic_load(&t->shared->no_privileges)) return false;
    if (!rt_remote_stat(pid, "exe", &program)) return false;
    snprintf(name, sizeof name, "/proc/%d/exe", (int)pid);
    bool capable = getxattr(name, "security.capability", NULL, 0) > 0;
    if (!capable && !(program.st_mode & (S_ISUID | S_ISGID))) return false;
    if (!rt_remote_stat(pid, "", &process)) return false; /* belongs to its user */
    return (program.st_mode & S_ISUID && program.st_uid != process.st_uid) ||
           ((program.st_mode & (S_ISGID | S_IXGRP)) == (S_ISGID | S_IXGRP) &&
            program.st_gid != process.st_gid) ||
           (capable && process.st_uid != 0);
}

/*
 * Finds out what the process runs. `asked` is what was asked for, or NULL. Returns why the
 * path is not certain, as an errno, or 0.
 */
static int read_program(rt_tracer *t, rt_process *process, const char *asked) {
    char found[RT_LINK_SIZE];
    const char *path = asked ? asked : "/unknown";
    int hidden = 0;
    if (!rt_remote_link(process->pid, "exe", found)) {
        if (!asked) hidden = errno == ENOENT ? EXDEV : errno;
    } else {
        path = found;
        if (process->own_view && !rt_remote_same_file(process->pid, "exe", found, "")) {
            hidden = EXDEV;
        }
    }
    size_t size = 0;
    /* The arguments as the program sees them, after #! has been resolved. */
    char *text = rt_remote_text(process->pid, "cmdline", &size);
    rt_program_release(process->program);
    process->program = rt_program_new(path, text, size);
    if (!process->program) t->queue.dropped = true;
    free(text);
    return hidden;
}

/* Takes over `names`, which hold no values but the harmless ones. */
static void set_environment(rt_process *process, char *names, size_t size) {
    int error = errno;
    if (!process->program) return;
    process->program->hidden =
        !names && (error == EPERM || error == EACCES) ? RT_GAP_PROTECTED : RT_GAP_DROPPED;
    if (names) rt_program_set_env(process->program, names, size);
    free(names);
}

/*
 * True if the program is an interpreter and `asked` is the script that the system was asked to
 * run. The system passes on the name that it was given, somewhere at the start.
 */
static bool is_script(const rt_process *process, const rt_stack *stack, const char *asked) {
    char name[PATH_MAX];
    struct stat file, program;
    const char *const *argv = process->program->argv;
    uint64_t address = rt_stack_number(stack, AT_EXECFN);
    if (!asked || !argv || !address || !rt_remote_path(process->pid, address, name)) return false;
    size_t i = 0;
    while (i < 8 && argv[i] && (i == 0 || strcmp(argv[i], name) != 0)) i++;
    if (i == 8 || !argv[i]) return false;
    return stat(asked, &file) == 0 && rt_remote_stat(process->pid, "exe", &program) &&
           (file.st_dev != program.st_dev || file.st_ino != program.st_ino);
}

/* What the system has prepared for the new program, and what we add to it. */
static void look_at_start(rt_tracer *t, rt_task *task) {
    rt_process *process = task->process;
    rt_stack stack;
    char *names = NULL;
    size_t size = 0;
    if (!process->program) return;
    if (rt_stack_read(task->tid, &stack)) {
        names = rt_stack_variables(task->tid, &stack, t->library.path, &size);
    }
    set_environment(process, names, size);
    if (process->script && task->path && strcmp(task->path, "/bin/sh") == 0) {
        process->program->script = process->script;
        process->script = NULL;
    } else if (is_script(process, &stack, task->path)) {
        process->program->script = task->path;
        task->path = NULL;
    }
    bool fits = process->program->env && !process->filtered && !process->restricted &&
                rt_library_fits(&t->library, process->pid, &stack, process->own_view);
    if (fits || stack.changed) {
        process->library = rt_stack_write(task->tid, &stack, fits ? t->library.path : NULL);
    }
    process->loading = process->library ? RT_ADDED : RT_LOADED;
    rt_stack_free(&stack);
}

/* If no program at all can load our library, that is said once, for the command. */
static void report_library(rt_tracer *t, const rt_process *process) {
    rt_event e = {.type = RT_EVENT_GAP};
    if (!t->library.unusable) return;
    e.u.gap.reason = RT_GAP_INJECT;
    e.u.gap.lost = RT_LOST_NET;
    e.u.gap.what = t->library.unusable;
    send_event(t, process, &e);
    free(t->library.unusable);
    t->library.unusable = NULL;
}

void rt_follow_exec(rt_tracer *t, rt_task *task, bool foreign) {
    rt_process *process = task->process;
    rt_task_set_ending(task, false); /* it has taken the place of the first thread */
    task->connects = false;
    int hidden = read_program(t, process, task->path);
    if (process->program) process->program->foreign = foreign;
    for (size_t i = 0; i < RT_OPENED; i++) process->opened[i].fd = -1;
    memset(process->gaps, 0, sizeof process->gaps);
    free(process->reported.seen);
    memset(&process->reported, 0, sizeof process->reported);
    process->library = 0;
    process->forked = false;
    process->starting = false;
    process->announced = false;
    look_at_start(t, task);
    announce(t, process);
    if (process->pid == t->command) report_library(t, process);
    report_hidden(t, process, hidden);
    if (atomic_load(&t->shared->unfiltered)) {
        rt_follow_gap(t, process, RT_GAP_TRACE, RT_LOST_FILES | RT_LOST_NET);
    }
    if (lost_privileges(t, process->pid)) {
        rt_follow_gap(t, process, RT_GAP_PROTECTED, RT_LOST_ACTIVITY);
    }
    rt_task_forget_lookup(task);
    rt_task_forget_call(task);
}

void rt_follow_orphan(rt_tracer *t, rt_process *process) {
    size_t size = 0;
    process->parent = t->command;
    if (read_program(t, process, NULL)) t->queue.dropped = true;
    char *names = rt_environment(process->pid, &size);
    set_environment(process, names, size);
}

void rt_follow_exit(rt_tracer *t, rt_process *process, int64_t code, int signal) {
    rt_net_forget(t, process);
    if (process->starting) return;
    announce(t, process);
    rt_event e = {.type = RT_EVENT_EXIT};
    e.u.exit.code = code;
    e.u.exit.signal = rt_signal_name(signal);
    send_event(t, process, &e);
}

void rt_follow_abandon(rt_tracer *t, rt_process *process) {
    announce(t, process);
    send_gap(t, process, RT_GAP_RUNNING, RT_LOST_ACTIVITY);
}
