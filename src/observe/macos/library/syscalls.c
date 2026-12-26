/*
 * syscall(): programs that go around the functions in files.c and processes.c, but
 * still ask libc to do it. What has a path is reported or, if rare, admitted as lost.
 */
#include "library.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#define ARGUMENTS 8 /* the kernel takes no more */
#define LOST_ALL ((unsigned)(RT_LOST_FILES | RT_LOST_NET | RT_LOST_ENV | RT_LOST_CHILDREN))

/* The header says int, but some calls return more. */
long real_syscall(int number, ...) __asm("_syscall");

typedef enum call_kind {
    CALL_PATH = 1, /* `op` on the path */
    CALL_OPEN,     /* the flags follow the path */
    CALL_RENAME,   /* `at`: directory, path, directory, path */
    CALL_LIST,     /* of an open directory */
    CALL_WAIT,
    CALL_LOST
} call_kind;

typedef struct call {
    unsigned char kind;
    unsigned char op;
    unsigned char at;   /* the first argument is a directory */
    unsigned char path; /* index of the path */
    unsigned char new;  /* fails if there is anything at the path */
    unsigned char lost;
} call;

#define PATH(o) {.kind = CALL_PATH, .op = (o)}
#define PATH_AT(o) {.kind = CALL_PATH, .op = (o), .at = 1, .path = 1}
#define LOST(l) {.kind = CALL_LOST, .lost = (unsigned char)(l)}

static const call calls[] = {
    [SYS_open] = {.kind = CALL_OPEN},
    [SYS_open_nocancel] = {.kind = CALL_OPEN},
    [SYS_openat] = {.kind = CALL_OPEN, .at = 1, .path = 1},
    [SYS_openat_nocancel] = {.kind = CALL_OPEN, .at = 1, .path = 1},
    [SYS_rename] = {.kind = CALL_RENAME},
    [SYS_renameat] = {.kind = CALL_RENAME, .at = 1, .path = 1},
    [SYS_renameatx_np] = {.kind = CALL_RENAME, .at = 1, .path = 1},
    [SYS_getdirentries] = {.kind = CALL_LIST},
    [SYS_getdirentries64] = {.kind = CALL_LIST},
    [SYS_getattrlistbulk] = {.kind = CALL_LIST},
    [SYS_wait4] = {.kind = CALL_WAIT},
    [SYS_wait4_nocancel] = {.kind = CALL_WAIT},

    [SYS_stat] = PATH(RT_FILE_PROBE),
    [SYS_lstat] = PATH(RT_FILE_PROBE),
    [SYS_stat64] = PATH(RT_FILE_PROBE),
    [SYS_lstat64] = PATH(RT_FILE_PROBE),
    [SYS_fstatat] = PATH_AT(RT_FILE_PROBE),
    [SYS_fstatat64] = PATH_AT(RT_FILE_PROBE),
    [SYS_access] = PATH(RT_FILE_PROBE),
    [SYS_faccessat] = PATH_AT(RT_FILE_PROBE),
    [SYS_readlink] = PATH(RT_FILE_PROBE),
    [SYS_readlinkat] = PATH_AT(RT_FILE_PROBE),
    [SYS_getattrlist] = PATH(RT_FILE_PROBE),
    [SYS_getattrlistat] = PATH_AT(RT_FILE_PROBE),
    [SYS_getxattr] = PATH(RT_FILE_PROBE),
    [SYS_listxattr] = PATH(RT_FILE_PROBE),
    [SYS_statfs] = PATH(RT_FILE_PROBE),
    [SYS_statfs64] = PATH(RT_FILE_PROBE),
    [SYS_pathconf] = PATH(RT_FILE_PROBE),

    [SYS_mkdir] = PATH(RT_FILE_MKDIR),
    [SYS_mkdirat] = PATH_AT(RT_FILE_MKDIR),
    [SYS_unlink] = PATH(RT_FILE_DELETE),
    [SYS_unlinkat] = PATH_AT(RT_FILE_DELETE),
    [SYS_rmdir] = PATH(RT_FILE_DELETE),

    [SYS_truncate] = PATH(RT_FILE_WRITE),
    [SYS_chmod] = PATH(RT_FILE_WRITE),
    [SYS_fchmodat] = PATH_AT(RT_FILE_WRITE),
    [SYS_chown] = PATH(RT_FILE_WRITE),
    [SYS_lchown] = PATH(RT_FILE_WRITE),
    [SYS_fchownat] = PATH_AT(RT_FILE_WRITE),
    [SYS_chflags] = PATH(RT_FILE_WRITE),
    [SYS_utimes] = PATH(RT_FILE_WRITE),
    [SYS_setattrlist] = PATH(RT_FILE_WRITE),
    [SYS_setattrlistat] = PATH_AT(RT_FILE_WRITE),
    [SYS_setxattr] = PATH(RT_FILE_WRITE),
    [SYS_removexattr] = PATH(RT_FILE_WRITE),
    [SYS_mkfifo] = {.kind = CALL_PATH, .op = RT_FILE_WRITE, .new = 1},
    [SYS_mknod] = {.kind = CALL_PATH, .op = RT_FILE_WRITE, .new = 1},
    [SYS_link] = {.kind = CALL_PATH, .op = RT_FILE_WRITE, .path = 1, .new = 1},
    [SYS_symlink] = {.kind = CALL_PATH, .op = RT_FILE_WRITE, .path = 1, .new = 1},

    [SYS_syscall] = LOST(LOST_ALL),
    [SYS_fork] = LOST(LOST_ALL),
    [SYS_vfork] = LOST(LOST_ALL),
    [SYS_posix_spawn] = LOST(LOST_ALL),
    [SYS___mac_execve] = LOST(LOST_ALL),
    [SYS_linkat] = LOST(RT_LOST_FILES),
    [SYS_symlinkat] = LOST(RT_LOST_FILES),
    [SYS_clonefileat] = LOST(RT_LOST_FILES),
    [SYS_fclonefileat] = LOST(RT_LOST_FILES),
    [SYS_exchangedata] = LOST(RT_LOST_FILES),
    [SYS_copyfile] = LOST(RT_LOST_FILES),
    [SYS_delete] = LOST(RT_LOST_FILES),
    [SYS_undelete] = LOST(RT_LOST_FILES),
    [SYS_searchfs] = LOST(RT_LOST_FILES),
    [SYS_getdirentriesattr] = LOST(RT_LOST_FILES),
    [SYS_fsctl] = LOST(RT_LOST_FILES),
    [SYS_fhopen] = LOST(RT_LOST_FILES),
    [SYS_openbyid_np] = LOST(RT_LOST_FILES),
    [SYS_open_dprotected_np] = LOST(RT_LOST_FILES),
    [SYS_guarded_open_np] = LOST(RT_LOST_FILES),
    [SYS_guarded_open_dprotected_np] = LOST(RT_LOST_FILES),
    [SYS_open_extended] = LOST(RT_LOST_FILES),
    [SYS_stat_extended] = LOST(RT_LOST_FILES),
    [SYS_lstat_extended] = LOST(RT_LOST_FILES),
    [SYS_stat64_extended] = LOST(RT_LOST_FILES),
    [SYS_lstat64_extended] = LOST(RT_LOST_FILES),
    [SYS_access_extended] = LOST(RT_LOST_FILES),
    [SYS_chmod_extended] = LOST(RT_LOST_FILES),
    [SYS_mkfifo_extended] = LOST(RT_LOST_FILES),
    [SYS_mkdir_extended] = LOST(RT_LOST_FILES),
    [SYS_sendmsg_x] = LOST(RT_LOST_NET),
#ifdef SYS_openat_dprotected_np /* newer than the others */
    [SYS_openat_dprotected_np] = LOST(RT_LOST_FILES),
#endif
#ifdef SYS_fsctlat
    [SYS_fsctlat] = LOST(RT_LOST_FILES),
#endif
};

/* Every argument is taken as a whole register; the kernel only looks at its part. */
static const char *text(long argument) {
    return (const char *)(uintptr_t)argument;
}

static int directory_of(const call *c, const long *a) {
    return c->at ? (int)a[0] : AT_FDCWD;
}

/* The second directory and path of CALL_RENAME. */
static int second_directory(const call *c, const long *a) {
    return c->at ? (int)a[2] : AT_FDCWD;
}

static const char *second_path(const call *c, const long *a) {
    return text(a[c->at ? 3 : 1]);
}

static rt_change before_call(int number, const long *a) {
    const call *c = &calls[number];
    const rt_change nothing = {RT_EXISTED_UNKNOWN, NULL, false};
    if (c->kind == CALL_OPEN) {
        return rt_before_open(directory_of(c, a), text(a[c->path]), (int)a[c->path + 1]);
    }
    if (c->kind == CALL_RENAME) {
        unsigned flags = number == SYS_renameatx_np ? (unsigned)a[4] : 0;
        return rt_before_rename(second_directory(c, a), second_path(c, a), flags);
    }
    if (c->kind != CALL_PATH || c->op == RT_FILE_PROBE) return nothing;
    if (c->op != RT_FILE_WRITE) return rt_before_change(RT_EXISTED_UNKNOWN);
    return rt_before_change(c->new ? RT_EXISTED_NO : RT_EXISTED_YES);
}

static void report_call(int number, const long *a, long rc, rt_change change) {
    const call *c = &calls[number];
    const char *path = text(a[c->path]);
    int error = rc == -1 ? errno : 0, dir = directory_of(c, a);
    switch ((call_kind)c->kind) {
    case CALL_PATH: rt_report_file(change, (rt_file_op)c->op, dir, path, error); break;
    case CALL_OPEN: rt_report_open(change, (int)rc, dir, path, (int)a[c->path + 1]); break;
    case CALL_RENAME:
        rt_report_rename(change, dir, path, second_directory(c, a), second_path(c, a), error);
        break;
    case CALL_LIST:
        if (!error) rt_report_listing((int)a[0]);
        break;
    case CALL_WAIT:
        if (rc > 0 && a[1]) rt_report_waited((pid_t)rc, *(const int *)(uintptr_t)a[1]);
        break;
    case CALL_LOST: break; /* before the call */
    }
}

static void *pointer(long argument) {
    return (void *)(uintptr_t)argument;
}

/* These go through the hooks. If it is one, it is made here. */
static bool is_network_call(int number, const long *a, long *result) {
    int fd = (int)a[0];
    switch (number) {
    case SYS_bind: *result = rt_hook_bind(fd, pointer(a[1]), (socklen_t)a[2]); break;
    case SYS_listen: *result = rt_hook_listen(fd, (int)a[1]); break;
    case SYS_connect:
    case SYS_connect_nocancel:
        *result = rt_hook_connect(fd, pointer(a[1]), (socklen_t)a[2]);
        break;
    case SYS_connectx:
        *result = rt_hook_connectx(fd, pointer(a[1]), (sae_associd_t)a[2], (unsigned)a[3],
                                   pointer(a[4]), (unsigned)a[5], pointer(a[6]), pointer(a[7]));
        break;
    case SYS_sendto:
    case SYS_sendto_nocancel:
        *result = rt_hook_sendto(fd, pointer(a[1]), (size_t)a[2], (int)a[3], pointer(a[4]),
                                 (socklen_t)a[5]);
        break;
    case SYS_sendmsg:
    case SYS_sendmsg_nocancel: *result = rt_hook_sendmsg(fd, pointer(a[1]), (int)a[2]); break;
    case SYS_getsockopt:
        *result = rt_hook_getsockopt(fd, (int)a[1], (int)a[2], pointer(a[3]), pointer(a[4]));
        break;
    case SYS_shutdown: *result = rt_hook_shutdown(fd, (int)a[1]); break;
    case SYS_close:
    case SYS_close_nocancel: *result = rt_hook_close(fd); break;
    default: return false;
    }
    return true;
}

static long hook_syscall(int number, ...) {
    long a[ARGUMENTS];
    va_list args;
    /* Nobody knows how many there are; the original reads as much as well. */
    va_start(args, number);
    for (int i = 0; i < ARGUMENTS; i++) a[i] = va_arg(args, long);
    va_end(args);

    if (number == SYS_exit) rt_hook_exit((int)a[0]);
    if (number == SYS_execve) {
        return rt_hook_execve(text(a[0]), (char *const *)(uintptr_t)a[1],
                              (char *const *)(uintptr_t)a[2]);
    }
    long result;
    if (is_network_call(number, a, &result)) return result;
    bool interesting =
        number >= 0 && (size_t)number < sizeof calls / sizeof *calls && calls[number].kind;
    if (interesting && calls[number].lost) {
        int saved = errno;
        rt_report_lost(calls[number].lost);
        errno = saved;
    }
    rt_change change = {RT_EXISTED_UNKNOWN, NULL, false};
    if (interesting) change = before_call(number, a);
    long rc = real_syscall(number, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
    if (interesting) {
        int saved = errno;
        report_call(number, a, rc, change);
        errno = saved;
    }
    return rc;
}
RT_INTERPOSE(hook_syscall, real_syscall);
