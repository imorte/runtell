/* Hooks for everything that takes a path. */
#include "library.h"

#include <Availability.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <ptrauth.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/acl.h>
#include <sys/attr.h>
#include <sys/clonefile.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/xattr.h>
#include <unistd.h>
#include <utime.h>

/* Interposing a function that this macOS does not have yet is ignored by dyld. */
#pragma clang diagnostic ignored "-Wunguarded-availability-new"
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

/*
 * Not in public headers, but used by libc and system libraries, SQLite for one. Weak,
 * because dyld ends the program if our library needs a function that does not exist.
 */
#define PRIVATE __attribute__((weak_import))
int open_nocancel(const char *path, int flags, ...) __asm("_open$NOCANCEL");
int openat_nocancel(int dir, const char *path, int flags, ...) __asm("_openat$NOCANCEL");
PRIVATE int creat_nocancel(const char *path, mode_t mode) __asm("_creat$NOCANCEL");
PRIVATE int openat_dprotected_np(int dir, const char *path, int flags, int protection,
                                 int dp_flags, ...);
PRIVATE int guarded_open_np(const char *path, const uint64_t *guard, unsigned guard_flags,
                            int flags, ...);
PRIVATE int guarded_open_dprotected_np(const char *path, const uint64_t *guard,
                                       unsigned guard_flags, int flags, int protection,
                                       int dp_flags, ...);
PRIVATE int openat_authenticated_np(int dir, const char *path, int flags, int like);
PRIVATE int openbyid_np(fsid_t *volume, fsobj_id_t *file, int flags);
PRIVATE int rename_ext(const char *from, const char *to, unsigned int flags);
PRIVATE int fchmod_extended(int fd, uid_t uid, gid_t gid, int mode, void *security)
    __asm("___fchmod_extended");
PRIVATE void *dlopen_from(const char *path, int mode, void *caller);
/* The two versions of realpath differ in what they accept. */
char *realpath_old(const char *path, char *out) __asm("_realpath");
char *realpath_new(const char *path, char *out) __asm("_realpath$DARWIN_EXTSN");

/* ---- Reporting ---- */

static rt_result result_of(int error) {
    switch (error) {
    case 0: return RT_RESULT_OK;
    case ENOENT:
    case ENOTDIR: return RT_RESULT_MISSING;
    case EACCES:
    case EPERM: return RT_RESULT_DENIED;
    default: return RT_RESULT_ERROR;
    }
}

/* `error` is 0 or errno. With EFAULT the path cannot be read. */
static bool worth_reporting(const char *path, int error) {
    return rt_observing() && error != EFAULT && path && *path;
}

/* `proc` is 0 for this process. The path is absolute. */
static void emit_file(uint64_t proc, rt_file_op op, const char *path, int error,
                      rt_existed existed, uint64_t time_us) {
    rt_event e;
    memset(&e, 0, sizeof e);
    e.type = RT_EVENT_FILE;
    e.proc = proc;
    e.time_us = time_us;
    e.u.file.op = op;
    e.u.file.result = result_of(error);
    e.u.file.path = path;
    if (error == 0) e.u.file.existed = existed;
    rt_emit(&e);
}

static void report_at(rt_file_op op, int fd, const char *path, int error, rt_existed existed,
                      uint64_t time_us) {
    if (!worth_reporting(path, error)) return;
    int saved = errno;
    char *buffer;
    const char *full = rt_locate(fd, path, &buffer);
    if (full && !rt_is_own_path(full)) emit_file(0, op, full, error, existed, time_us);
    rt_buffer_give(buffer);
    errno = saved;
}

/* For calls that change nothing. */
static void report(rt_file_op op, int fd, const char *path, int error) {
    report_at(op, fd, path, error, RT_EXISTED_UNKNOWN, rt_clock_us());
}

/* For functions that return -1 and set errno. */
static int reported(rt_file_op op, int fd, const char *path, int rc) {
    report(op, fd, path, rc == -1 ? errno : 0);
    return rc;
}

static int changed(rt_change change, rt_file_op op, int fd, const char *path, int rc) {
    report_at(op, fd, path, rc == -1 ? errno : 0, change.existed, rt_clock_us());
    rt_change_end(change.mark);
    return rc;
}

static void report_rename(int from_fd, const char *from, int to_fd, const char *to,
                          rt_existed existed, int rc) {
    int saved = errno, error = rc == -1 ? errno : 0;
    if (worth_reporting(from, error) && to && *to) {
        char *a, *b;
        rt_event e;
        memset(&e, 0, sizeof e);
        e.type = RT_EVENT_FILE;
        e.u.file.op = RT_FILE_RENAME;
        e.u.file.result = result_of(error);
        if (error == 0) e.u.file.existed = existed;
        e.u.file.path = rt_locate(from_fd, from, &a);
        e.u.file.to = rt_locate(to_fd, to, &b);
        if (e.u.file.path && e.u.file.to) rt_emit(&e);
        rt_buffer_give(a);
        rt_buffer_give(b);
    }
    errno = saved;
}

static int renamed(rt_change change, int from_fd, const char *from, int to_fd, const char *to,
                   int rc) {
    report_rename(from_fd, from, to_fd, to, change.existed, rc);
    rt_change_end(change.mark);
    return rc;
}

/* ---- Before a call ---- */

/* Is there something at a path? Only finds out if the answer will be reported. */
static rt_existed look(int dir, const char *path, bool follow) {
    struct stat st;
    int saved = errno;
    rt_existed existed = RT_EXISTED_UNKNOWN;
    if (!rt_observing()) return existed;
    if (fstatat(dir, path, &st, follow ? 0 : AT_SYMLINK_NOFOLLOW) == 0) existed = RT_EXISTED_YES;
    else if (errno == ENOENT) existed = RT_EXISTED_NO;
    errno = saved;
    return existed;
}

/* `existed` is what will have been true if the call succeeds. */
rt_change rt_before_change(rt_existed existed) {
    rt_change change = {existed, rt_change_begin()};
    return change;
}

rt_existed rt_look_before_open(int dir, const char *path, int flags) {
    if (!(flags & O_CREAT)) return RT_EXISTED_YES;
    if (flags & O_EXCL) return RT_EXISTED_NO;
    return look(dir, path, !(flags & (O_NOFOLLOW | O_SYMLINK)));
}

rt_change rt_before_open(int dir, const char *path, int flags) {
    rt_change nothing = {RT_EXISTED_YES, NULL};
    if (!(flags & (O_CREAT | O_TRUNC))) return nothing;
    return rt_before_change(rt_look_before_open(dir, path, flags));
}

rt_change rt_before_rename(int to_dir, const char *to, unsigned flags) {
    if (flags & RENAME_SWAP) return rt_before_change(RT_EXISTED_YES);
    if (flags & RENAME_EXCL) return rt_before_change(RT_EXISTED_NO);
    return rt_before_change(look(to_dir, to, false));
}

/* ---- Directories ---- */

/*
 * Descriptors of directories whose listing has been reported. Set anew whenever a
 * directory is opened, so closing needs no hook.
 */
#define TRACKED_DESCRIPTORS 65536
static _Atomic(uint8_t) listed[TRACKED_DESCRIPTORS / 8];

/* Returns the state before. */
static bool set_listed(int fd, bool on) {
    if (fd < 0 || fd >= TRACKED_DESCRIPTORS) return false;
    uint8_t bit = (uint8_t)(1u << fd % 8);
    uint8_t before = on ? atomic_fetch_or(&listed[fd / 8], bit)
                        : atomic_fetch_and(&listed[fd / 8], (uint8_t)~bit);
    return before & bit;
}

void rt_report_listing(int fd) {
    int saved = errno;
    if (rt_observing() && !set_listed(fd, true)) {
        char *path = rt_buffer_take();
        if (path && rt_fcntl(fd, F_GETPATH, path) == 0) report(RT_FILE_LIST, AT_FDCWD, path, 0);
        else rt_report_lost(RT_LOST_FILES);
        rt_buffer_give(path);
    }
    errno = saved;
}

static DIR *hook_fdopendir(int fd) {
    DIR *d = fdopendir(fd);
    if (d) rt_report_listing(fd);
    return d;
}
RT_INTERPOSE(hook_fdopendir, fdopendir);

static int hook_getattrlistbulk(int fd, void *list, void *out, size_t size, uint64_t options) {
    int rc = getattrlistbulk(fd, list, out, size, options);
    if (rc >= 0) rt_report_listing(fd);
    return rc;
}
RT_INTERPOSE(hook_getattrlistbulk, getattrlistbulk);

/* ---- Opening ---- */

/* The third argument only exists with O_CREAT. */
#define READ_MODE(flags)                     \
    mode_t mode = 0;                         \
    if ((flags) & O_CREAT) {                 \
        va_list args;                        \
        va_start(args, flags);               \
        mode = (mode_t)va_arg(args, int);    \
        va_end(args);                        \
    }

static bool is_write(int flags) {
    return (flags & O_ACCMODE) != O_RDONLY || flags & (O_CREAT | O_TRUNC);
}

/* `by_libc`: libc opens directories only to list them, programs also for other things. */
static void report_open(rt_existed existed, int fd, int dir, const char *path, int flags,
                        bool by_libc) {
    int error = fd == -1 ? errno : 0;
    if (!worth_reporting(path, error)) return;
    if (flags & (O_EVTONLY | O_EXEC)) { /* includes O_SEARCH */
        report(RT_FILE_PROBE, dir, path, error);
        return;
    }
    if (!is_write(flags)) {
        struct stat st;
        int saved = errno;
        bool directory = flags & O_DIRECTORY;
        if (fd != -1) directory = fstat(fd, &st) == 0 && S_ISDIR(st.st_mode);
        errno = saved;
        if (directory) {
            if (fd != -1) set_listed(fd, by_libc);
            report(by_libc ? RT_FILE_LIST : RT_FILE_PROBE, dir, path, error);
            return;
        }
    }
    uint64_t now = rt_clock_us(); /* one call: both events have the same time */
    if (is_write(flags)) report_at(RT_FILE_WRITE, dir, path, error, existed, now);
    if ((flags & O_ACCMODE) != O_WRONLY) {
        report_at(RT_FILE_READ, dir, path, error, RT_EXISTED_UNKNOWN, now);
    }
}

static int opened(rt_change change, int fd, int dir, const char *path, int flags, bool by_libc) {
    report_open(change.existed, fd, dir, path, flags, by_libc);
    rt_change_end(change.mark);
    return fd;
}

static int hook_open(const char *path, int flags, ...) {
    READ_MODE(flags)
    rt_change change = rt_before_open(AT_FDCWD, path, flags);
    return opened(change, open(path, flags, mode), AT_FDCWD, path, flags, false);
}
RT_INTERPOSE(hook_open, open);

static int hook_open_nocancel(const char *path, int flags, ...) {
    READ_MODE(flags)
    rt_change change = rt_before_open(AT_FDCWD, path, flags);
    return opened(change, open_nocancel(path, flags, mode), AT_FDCWD, path, flags, true);
}
RT_INTERPOSE(hook_open_nocancel, open_nocancel);

static int hook_openat(int dir, const char *path, int flags, ...) {
    READ_MODE(flags)
    rt_change change = rt_before_open(dir, path, flags);
    return opened(change, openat(dir, path, flags, mode), dir, path, flags, false);
}
RT_INTERPOSE(hook_openat, openat);

static int hook_openat_nocancel(int dir, const char *path, int flags, ...) {
    READ_MODE(flags)
    rt_change change = rt_before_open(dir, path, flags);
    return opened(change, openat_nocancel(dir, path, flags, mode), dir, path, flags, true);
}
RT_INTERPOSE(hook_openat_nocancel, openat_nocancel);

static int hook_open_dprotected(const char *path, int flags, int protection, int dp_flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list args;
        va_start(args, dp_flags);
        mode = (mode_t)va_arg(args, int);
        va_end(args);
    }
    rt_change change = rt_before_open(AT_FDCWD, path, flags);
    int fd = open_dprotected_np(path, flags, protection, dp_flags, mode);
    return opened(change, fd, AT_FDCWD, path, flags, false);
}
RT_INTERPOSE(hook_open_dprotected, open_dprotected_np);

static int hook_openat_dprotected(int dir, const char *path, int flags, int protection,
                                  int dp_flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list args;
        va_start(args, dp_flags);
        mode = (mode_t)va_arg(args, int);
        va_end(args);
    }
    rt_change change = rt_before_open(dir, path, flags);
    int fd = openat_dprotected_np(dir, path, flags, protection, dp_flags, mode);
    return opened(change, fd, dir, path, flags, false);
}
RT_INTERPOSE(hook_openat_dprotected, openat_dprotected_np);

/* These two jump into the kernel's part of open, past the hook. */
#define CREAT_FLAGS (O_WRONLY | O_CREAT | O_TRUNC)
static int hook_creat(const char *path, mode_t mode) {
    rt_change change = rt_before_open(AT_FDCWD, path, CREAT_FLAGS);
    rt_quiet_begin();
    int fd = creat(path, mode);
    rt_quiet_end();
    return opened(change, fd, AT_FDCWD, path, CREAT_FLAGS, false);
}
RT_INTERPOSE(hook_creat, creat);

static int hook_creat_nocancel(const char *path, mode_t mode) {
    rt_change change = rt_before_open(AT_FDCWD, path, CREAT_FLAGS);
    rt_quiet_begin();
    int fd = creat_nocancel(path, mode);
    rt_quiet_end();
    return opened(change, fd, AT_FDCWD, path, CREAT_FLAGS, false);
}
RT_INTERPOSE(hook_creat_nocancel, creat_nocancel);

static int hook_openx(const char *path, int flags, filesec_t security) {
    rt_change change = rt_before_open(AT_FDCWD, path, flags);
    rt_quiet_begin();
    int fd = openx_np(path, flags, security);
    rt_quiet_end();
    return opened(change, fd, AT_FDCWD, path, flags, false);
}
RT_INTERPOSE(hook_openx, openx_np);

static int hook_openat_authenticated(int dir, const char *path, int flags, int like) {
    rt_change change = rt_before_open(dir, path, flags);
    int fd = openat_authenticated_np(dir, path, flags, like);
    return opened(change, fd, dir, path, flags, false);
}
RT_INTERPOSE(hook_openat_authenticated, openat_authenticated_np);

/* The program only knows a number; the path is known once the file is open. */
static int hook_openbyid(fsid_t *volume, fsobj_id_t *file, int flags) {
    int fd = openbyid_np(volume, file, flags), saved = errno;
    if (!rt_observing()) return fd;
    char *path = rt_buffer_take();
    if (fd >= 0 && path && rt_fcntl(fd, F_GETPATH, path) == 0) {
        report_open(RT_EXISTED_YES, fd, AT_FDCWD, path, flags, false);
    } else {
        rt_report_lost(RT_LOST_FILES); /* it does not say which file is missing */
    }
    rt_buffer_give(path);
    errno = saved;
    return fd;
}
RT_INTERPOSE(hook_openbyid, openbyid_np);

static int hook_guarded_open_dprotected(const char *path, const uint64_t *guard,
                                        unsigned guard_flags, int flags, int protection,
                                        int dp_flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list args;
        va_start(args, dp_flags);
        mode = (mode_t)va_arg(args, int);
        va_end(args);
    }
    rt_change change = rt_before_open(AT_FDCWD, path, flags);
    int fd = guarded_open_dprotected_np(path, guard, guard_flags, flags, protection, dp_flags,
                                        mode);
    return opened(change, fd, AT_FDCWD, path, flags, false);
}
RT_INTERPOSE(hook_guarded_open_dprotected, guarded_open_dprotected_np);

static int hook_guarded_open(const char *path, const uint64_t *guard, unsigned guard_flags,
                             int flags, ...) {
    READ_MODE(flags)
    rt_change change = rt_before_open(AT_FDCWD, path, flags);
    int fd = guarded_open_np(path, guard, guard_flags, flags, mode);
    return opened(change, fd, AT_FDCWD, path, flags, false);
}
RT_INTERPOSE(hook_guarded_open, guarded_open_np);

/* ---- Functions that take one path ---- */

/*
 * `op` for a path that counts from the working directory. The parameters have to call
 * it `path`, and a descriptor of a directory it counts from `dir`.
 */
#define PATH_HOOK(op, name, parameters, arguments)                  \
    static int hook_##name parameters {                             \
        return reported(op, AT_FDCWD, path, name arguments);        \
    }                                                               \
    RT_INTERPOSE(hook_##name, name)

#define AT_HOOK(op, name, parameters, arguments)                    \
    static int hook_##name parameters {                             \
        return reported(op, dir, path, name arguments);             \
    }                                                               \
    RT_INTERPOSE(hook_##name, name)

/* For functions that make other calls on the way, which would be reported as well. */
#define QUIET_HOOK(op, name, parameters, arguments)                 \
    static int hook_##name parameters {                             \
        rt_quiet_begin();                                           \
        int rc = name arguments;                                    \
        rt_quiet_end();                                             \
        return reported(op, AT_FDCWD, path, rc);                    \
    }                                                               \
    RT_INTERPOSE(hook_##name, name)

/* For functions that change something. `directory` is AT_FDCWD or `dir`. */
#define CHANGE_HOOK(op, existed, name, directory, parameters, arguments) \
    static int hook_##name parameters {                             \
        rt_change change = rt_before_change(existed);               \
        rt_quiet_begin();                                           \
        int rc = name arguments;                                    \
        rt_quiet_end();                                             \
        return changed(change, op, directory, path, rc);            \
    }                                                               \
    RT_INTERPOSE(hook_##name, name)

/* Changing what is known about a file, not what is in it: a write as well. */
#define WRITE_HOOK(name, directory, parameters, arguments) \
    CHANGE_HOOK(RT_FILE_WRITE, RT_EXISTED_YES, name, directory, parameters, arguments)

/* Making something. These fail if there is anything at the path. */
#define NEW_HOOK(name, directory, parameters, arguments) \
    CHANGE_HOOK(RT_FILE_WRITE, RT_EXISTED_NO, name, directory, parameters, arguments)

#define MKDIR_HOOK(name, directory, parameters, arguments) \
    CHANGE_HOOK(RT_FILE_MKDIR, RT_EXISTED_UNKNOWN, name, directory, parameters, arguments)

#define DELETE_HOOK(name, directory, parameters, arguments) \
    CHANGE_HOOK(RT_FILE_DELETE, RT_EXISTED_UNKNOWN, name, directory, parameters, arguments)

/* Looking */
PATH_HOOK(RT_FILE_PROBE, stat, (const char *path, struct stat *st), (path, st));
PATH_HOOK(RT_FILE_PROBE, lstat, (const char *path, struct stat *st), (path, st));
AT_HOOK(RT_FILE_PROBE, fstatat, (int dir, const char *path, struct stat *st, int flag),
        (dir, path, st, flag));
QUIET_HOOK(RT_FILE_PROBE, statx_np, (const char *path, struct stat *st, filesec_t security),
           (path, st, security));
QUIET_HOOK(RT_FILE_PROBE, lstatx_np, (const char *path, struct stat *st, filesec_t security),
           (path, st, security));
PATH_HOOK(RT_FILE_PROBE, access, (const char *path, int mode), (path, mode));
AT_HOOK(RT_FILE_PROBE, faccessat, (int dir, const char *path, int mode, int flag),
        (dir, path, mode, flag));
PATH_HOOK(RT_FILE_PROBE, getattrlist,
          (const char *path, void *list, void *out, size_t size, unsigned int options),
          (path, list, out, size, options));
AT_HOOK(RT_FILE_PROBE, getattrlistat,
        (int dir, const char *path, void *list, void *out, size_t size, unsigned long options),
        (dir, path, list, out, size, options));
PATH_HOOK(RT_FILE_PROBE, statfs, (const char *path, struct statfs *out), (path, out));
QUIET_HOOK(RT_FILE_PROBE, statvfs, (const char *path, struct statvfs *out), (path, out));

/* Many files at once. The names follow the descriptors, the first one tells where. */
static int hook_accessx_np(const struct accessx_descriptor *list, size_t size, int *errors,
                           uid_t reserved) {
    int rc = accessx_np(list, size, errors, reserved);
    if (rc != 0 || !rt_observing()) return rc;
    unsigned name = 0;
    for (size_t i = 0; i < list[0].ad_name_offset / sizeof *list; i++) {
        if (list[i].ad_name_offset) name = list[i].ad_name_offset; /* 0: the one before */
        if (name < size) report(RT_FILE_PROBE, AT_FDCWD, (const char *)list + name, errors[i]);
    }
    return rc;
}
RT_INTERPOSE(hook_accessx_np, accessx_np);

/* Changing */
WRITE_HOOK(chmod, AT_FDCWD, (const char *path, mode_t mode), (path, mode));
WRITE_HOOK(fchmodat, dir, (int dir, const char *path, mode_t mode, int flag),
           (dir, path, mode, flag));
WRITE_HOOK(lchmod, AT_FDCWD, (const char *path, mode_t mode), (path, mode));
WRITE_HOOK(chmodx_np, AT_FDCWD, (const char *path, filesec_t security), (path, security));
WRITE_HOOK(chown, AT_FDCWD, (const char *path, uid_t uid, gid_t gid), (path, uid, gid));
WRITE_HOOK(lchown, AT_FDCWD, (const char *path, uid_t uid, gid_t gid), (path, uid, gid));
WRITE_HOOK(fchownat, dir, (int dir, const char *path, uid_t uid, gid_t gid, int flag),
           (dir, path, uid, gid, flag));
WRITE_HOOK(chflags, AT_FDCWD, (const char *path, __uint32_t flags), (path, flags));
WRITE_HOOK(lchflags, AT_FDCWD, (const char *path, __uint32_t flags), (path, flags));
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 270000
WRITE_HOOK(fchflagsat, dir, (int dir, const char *path, __uint32_t flags, int flag),
           (dir, path, flags, flag));
#endif
WRITE_HOOK(utimes, AT_FDCWD, (const char *path, const struct timeval *times), (path, times));
WRITE_HOOK(lutimes, AT_FDCWD, (const char *path, const struct timeval *times), (path, times));
WRITE_HOOK(utime, AT_FDCWD, (const char *path, const struct utimbuf *times), (path, times));
WRITE_HOOK(utimensat, dir,
           (int dir, const char *path, const struct timespec times[2], int flag),
           (dir, path, times, flag));
WRITE_HOOK(setattrlist, AT_FDCWD,
           (const char *path, void *list, void *in, size_t size, unsigned int options),
           (path, list, in, size, options));
WRITE_HOOK(setattrlistat, dir,
           (int dir, const char *path, void *list, void *in, size_t size, uint32_t options),
           (dir, path, list, in, size, options));
WRITE_HOOK(setxattr, AT_FDCWD,
           (const char *path, const char *name, const void *value, size_t size, u_int32_t position,
            int options),
           (path, name, value, size, position, options));
WRITE_HOOK(removexattr, AT_FDCWD, (const char *path, const char *name, int options),
           (path, name, options));
WRITE_HOOK(acl_set_file, AT_FDCWD, (const char *path, acl_type_t type, acl_t acl),
           (path, type, acl));
WRITE_HOOK(acl_set_link_np, AT_FDCWD, (const char *path, acl_type_t type, acl_t acl),
           (path, type, acl));

/* Creating */
MKDIR_HOOK(mkdir, AT_FDCWD, (const char *path, mode_t mode), (path, mode));
MKDIR_HOOK(mkdirat, dir, (int dir, const char *path, mode_t mode), (dir, path, mode));
MKDIR_HOOK(mkdirx_np, AT_FDCWD, (const char *path, filesec_t security), (path, security));
WRITE_HOOK(truncate, AT_FDCWD, (const char *path, off_t length), (path, length));
NEW_HOOK(symlink, AT_FDCWD, (const char *target, const char *path), (target, path));
NEW_HOOK(symlinkat, dir, (const char *target, int dir, const char *path), (target, dir, path));
NEW_HOOK(link, AT_FDCWD, (const char *from, const char *path), (from, path));
NEW_HOOK(linkat, dir, (int from_dir, const char *from, int dir, const char *path, int flag),
         (from_dir, from, dir, path, flag));
NEW_HOOK(mkfifo, AT_FDCWD, (const char *path, mode_t mode), (path, mode));
NEW_HOOK(mkfifox_np, AT_FDCWD, (const char *path, filesec_t security), (path, security));
NEW_HOOK(mknod, AT_FDCWD, (const char *path, mode_t mode, dev_t device), (path, mode, device));
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 130000
NEW_HOOK(mkfifoat, dir, (int dir, const char *path, mode_t mode), (dir, path, mode));
NEW_HOOK(mknodat, dir, (int dir, const char *path, mode_t mode, dev_t device),
         (dir, path, mode, device));
#endif

/* Deleting. remove looks first whether it is a directory. */
DELETE_HOOK(unlink, AT_FDCWD, (const char *path), (path));
DELETE_HOOK(unlinkat, dir, (int dir, const char *path, int flag), (dir, path, flag));
DELETE_HOOK(rmdir, AT_FDCWD, (const char *path), (path));
DELETE_HOOK(remove, AT_FDCWD, (const char *path), (path));

/* ---- Changing what is open ---- */

/*
 * Opening a file for writing has been reported as a write, so changing it that way is not
 * reported again. But a descriptor for reading is enough to change what is known about it.
 */
static int changed_open(rt_change change, int fd, int rc) {
    int saved = errno, error = rc == -1 ? errno : 0;
    int flags = rt_observing() ? rt_fcntl(fd, F_GETFL) : -1;
    if (flags != -1 && (flags & O_ACCMODE) == O_RDONLY) {
        char *path = rt_buffer_take();
        /* Fails for pipes, sockets and deleted files, which have no path. */
        if (path && rt_fcntl(fd, F_GETPATH, path) == 0) {
            report_at(RT_FILE_WRITE, AT_FDCWD, path, error, change.existed, rt_clock_us());
        }
        rt_buffer_give(path);
    }
    rt_change_end(change.mark);
    errno = saved;
    return rc;
}

/* The descriptor has to be called `fd`. */
#define OPEN_HOOK(name, parameters, arguments)                           \
    static int hook_##name parameters {                                  \
        rt_change change = rt_before_change(RT_EXISTED_YES);             \
        rt_quiet_begin();                                                \
        int rc = name arguments;                                         \
        rt_quiet_end();                                                  \
        return changed_open(change, fd, rc);                             \
    }                                                                    \
    RT_INTERPOSE(hook_##name, name)

OPEN_HOOK(fchmod, (int fd, mode_t mode), (fd, mode));
OPEN_HOOK(fchown, (int fd, uid_t uid, gid_t gid), (fd, uid, gid));
OPEN_HOOK(fchflags, (int fd, __uint32_t flags), (fd, flags));
OPEN_HOOK(futimes, (int fd, const struct timeval *times), (fd, times));
OPEN_HOOK(futimens, (int fd, const struct timespec times[2]), (fd, times));
OPEN_HOOK(fsetattrlist, (int fd, void *list, void *in, size_t size, unsigned int options),
          (fd, list, in, size, options));
OPEN_HOOK(fsetxattr,
          (int fd, const char *name, const void *value, size_t size, u_int32_t position,
           int options),
          (fd, name, value, size, position, options));
OPEN_HOOK(fremovexattr, (int fd, const char *name, int options), (fd, name, options));
/* fchmodx_np, acl_set_fd and acl_set_fd_np: every hook makes all programs start later. */
OPEN_HOOK(fchmod_extended, (int fd, uid_t uid, gid_t gid, int mode, void *security),
          (fd, uid, gid, mode, security));

/* A socket with a name is a file. */
int rt_hook_bind(int fd, const struct sockaddr *address, socklen_t length) {
    const size_t at = offsetof(struct sockaddr_un, sun_path);
    rt_change change = rt_before_change(RT_EXISTED_NO);
    int rc = bind(fd, address, length), saved = errno, error = rc == -1 ? errno : 0;
    /* Other errors can come before the kernel has looked at the address. */
    bool looked = error == 0 || error == EADDRINUSE || error == EACCES || error == ENOENT ||
                  error == ENOTDIR;
    char *path = NULL;
    if (rt_observing() && looked && length > at && address->sa_family == AF_UNIX) {
        path = rt_buffer_take();
    }
    if (path) { /* does not have to end with a zero; the kernel accepts up to 255 bytes */
        memcpy(path, (const char *)address + at, length - at);
        path[length - at] = '\0';
    }
    errno = saved;
    changed(change, RT_FILE_WRITE, AT_FDCWD, path, rc);
    rt_buffer_give(path);
    return rc;
}
RT_INTERPOSE(rt_hook_bind, bind);

/* ---- The same, returning something else ---- */

/* `n` is what the function returned, negative if it failed. */
static ssize_t reported_size(int dir, const char *path, ssize_t n) {
    reported(RT_FILE_PROBE, dir, path, n < 0 ? -1 : 0);
    return n;
}

static ssize_t hook_readlink(const char *path, char *out, size_t size) {
    return reported_size(AT_FDCWD, path, readlink(path, out, size));
}
RT_INTERPOSE(hook_readlink, readlink);

static ssize_t hook_readlinkat(int dir, const char *path, char *out, size_t size) {
    return reported_size(dir, path, readlinkat(dir, path, out, size));
}
RT_INTERPOSE(hook_readlinkat, readlinkat);

static ssize_t hook_getxattr(const char *path, const char *name, void *out, size_t size,
                             u_int32_t position, int options) {
    return reported_size(AT_FDCWD, path, getxattr(path, name, out, size, position, options));
}
RT_INTERPOSE(hook_getxattr, getxattr);

static ssize_t hook_listxattr(const char *path, char *out, size_t size, int options) {
    return reported_size(AT_FDCWD, path, listxattr(path, out, size, options));
}
RT_INTERPOSE(hook_listxattr, listxattr);

/* -1 without an error means that there is no limit. */
static long hook_pathconf(const char *path, int name) {
    int saved = errno;
    errno = 0;
    long value = pathconf(path, name);
    report(RT_FILE_PROBE, AT_FDCWD, path, value == -1 ? errno : 0);
    if (errno == 0) errno = saved;
    return value;
}
RT_INTERPOSE(hook_pathconf, pathconf);

static acl_t reported_acl(const char *path, acl_t acl) {
    reported(RT_FILE_PROBE, AT_FDCWD, path, acl || errno == ENOENT ? 0 : -1);
    return acl;
}

static acl_t hook_acl_get_file(const char *path, acl_type_t type) {
    rt_quiet_begin();
    acl_t acl = acl_get_file(path, type);
    rt_quiet_end();
    return reported_acl(path, acl);
}
RT_INTERPOSE(hook_acl_get_file, acl_get_file);

/* Looks at every directory on the way; the program asked about one path. */
static char *hook_realpath_old(const char *path, char *out) {
    rt_quiet_begin();
    char *found = realpath_old(path, out);
    rt_quiet_end();
    reported(RT_FILE_PROBE, AT_FDCWD, path, found ? 0 : -1);
    return found;
}
RT_INTERPOSE(hook_realpath_old, realpath_old);

static char *hook_realpath_new(const char *path, char *out) {
    rt_quiet_begin();
    char *found = realpath_new(path, out);
    rt_quiet_end();
    reported(RT_FILE_PROBE, AT_FDCWD, path, found ? 0 : -1);
    return found;
}
RT_INTERPOSE(hook_realpath_new, realpath_new);

/* Opens "." to ask for its path, which says nothing about the program. */
static char *hook_getcwd(char *out, size_t size) {
    rt_quiet_begin();
    char *found = getcwd(out, size);
    rt_quiet_end();
    return found;
}
RT_INTERPOSE(hook_getcwd, getcwd);

/* Going to a directory does not use it, but learning that it is missing does. */
static int hook_chdir(const char *path) {
    int rc = chdir(path);
    if (rc != 0) reported(RT_FILE_PROBE, AT_FDCWD, path, rc);
    return rc;
}
RT_INTERPOSE(hook_chdir, chdir);

/* ---- Loading ---- */

/* What was loaded is reported by library.c, for all ways to load something. */
static void report_not_loaded(const char *path, int mode) {
    int saved = errno;
    if (!rt_observing() || !path || mode & RTLD_NOLOAD) return;
    if (path[0] == '@') {
        rt_report_lost(RT_LOST_FILES); /* we do not know what that would have been */
    } else {
        report(RT_FILE_LOAD, AT_FDCWD, path, access(path, F_OK) == 0 ? ENOEXEC : errno);
    }
    errno = saved;
}

/*
 * dlopen looks at who is calling, for @loader_path and @rpath. So it must not see us: we
 * either pass on the caller, or leave before the call.
 */
static void *hook_dlopen(const char *path, int mode) {
    if (!dlopen_from) __attribute__((musttail)) return dlopen(path, mode);
    void *caller = ptrauth_strip(__builtin_return_address(0), ptrauth_key_return_address);
    void *library = dlopen_from(path, mode, caller);
    if (!library) report_not_loaded(path, mode);
    return library;
}
RT_INTERPOSE(hook_dlopen, dlopen);

/* ---- For the other files of the library ---- */

void rt_report_open_for(uint64_t proc, uint64_t time_us, const char *path, int flags, int error,
                        rt_existed existed) {
    if (!rt_observing()) return;
    if (is_write(flags)) emit_file(proc, RT_FILE_WRITE, path, error, existed, time_us);
    if ((flags & O_ACCMODE) != O_WRONLY) {
        emit_file(proc, RT_FILE_READ, path, error, RT_EXISTED_UNKNOWN, time_us);
    }
}

void rt_report_probe(const char *path, int error) {
    report(RT_FILE_PROBE, AT_FDCWD, path, error);
}

void rt_report_file(rt_change change, rt_file_op op, int fd, const char *path, int error) {
    report_at(op, fd, path, error, change.existed, rt_clock_us());
    rt_change_end(change.mark);
}

void rt_report_open(rt_change change, int fd, int dir, const char *path, int flags) {
    opened(change, fd, dir, path, flags, false);
}

void rt_report_rename(rt_change change, int from_dir, const char *from, int to_dir,
                      const char *to, int error) {
    errno = error;
    renamed(change, from_dir, from, to_dir, to, error ? -1 : 0);
}

#ifdef __x86_64__
/* Programs built for macOS 10.5 and older use another struct stat. */
int stat_old(const char *path, void *st) __asm("_stat");
int lstat_old(const char *path, void *st) __asm("_lstat");
PATH_HOOK(RT_FILE_PROBE, stat_old, (const char *path, void *st), (path, st));
PATH_HOOK(RT_FILE_PROBE, lstat_old, (const char *path, void *st), (path, st));
#endif

/* ---- Renaming ---- */

static int hook_rename(const char *from, const char *to) {
    rt_change change = rt_before_rename(AT_FDCWD, to, 0);
    return renamed(change, AT_FDCWD, from, AT_FDCWD, to, rename(from, to));
}
RT_INTERPOSE(hook_rename, rename);

static int hook_renameat(int from_dir, const char *from, int to_dir, const char *to) {
    rt_change change = rt_before_rename(to_dir, to, 0);
    int rc = renameat(from_dir, from, to_dir, to);
    return renamed(change, from_dir, from, to_dir, to, rc);
}
RT_INTERPOSE(hook_renameat, renameat);

static int hook_renameatx(int from_dir, const char *from, int to_dir, const char *to,
                          unsigned int flags) {
    rt_change change = rt_before_rename(to_dir, to, flags);
    int rc = renameatx_np(from_dir, from, to_dir, to, flags);
    report_rename(from_dir, from, to_dir, to, change.existed, rc);
    if (rc == 0 && flags & RENAME_SWAP) {
        report_rename(to_dir, to, from_dir, from, change.existed, rc);
    }
    rt_change_end(change.mark);
    return rc;
}
RT_INTERPOSE(hook_renameatx, renameatx_np);

static int hook_renamex(const char *from, const char *to, unsigned int flags) {
    rt_change change = rt_before_rename(AT_FDCWD, to, flags);
    int rc = renamex_np(from, to, flags);
    report_rename(AT_FDCWD, from, AT_FDCWD, to, change.existed, rc);
    if (rc == 0 && flags & RENAME_SWAP) {
        report_rename(AT_FDCWD, to, AT_FDCWD, from, change.existed, rc);
    }
    rt_change_end(change.mark);
    return rc;
}
RT_INTERPOSE(hook_renamex, renamex_np);

static int hook_rename_ext(const char *from, const char *to, unsigned int flags) {
    rt_change change = rt_before_rename(AT_FDCWD, to, flags);
    return renamed(change, AT_FDCWD, from, AT_FDCWD, to, rename_ext(from, to, flags));
}
RT_INTERPOSE(hook_rename_ext, rename_ext);

/* Swaps the contents of two files. */
static int hook_exchangedata(const char *a, const char *b, unsigned int options) {
    rt_change change = rt_before_change(RT_EXISTED_YES);
    int rc = exchangedata(a, b, options), error = rc == -1 ? errno : 0;
    report_at(RT_FILE_WRITE, AT_FDCWD, a, error, RT_EXISTED_YES, rt_clock_us());
    return changed(change, RT_FILE_WRITE, AT_FDCWD, b, rc);
}
RT_INTERPOSE(hook_exchangedata, exchangedata);

/* ---- Cloning ---- */

/* Like a hard link, a clone is a write on the new path. */
static int cloned(rt_change change, int to_dir, const char *to, int rc) {
    /* copyfile tries to clone first and copies if that is not possible. */
    if (rc == -1 && (errno == ENOTSUP || errno == EXDEV || errno == EEXIST)) {
        rt_change_end(change.mark);
        return rc;
    }
    return changed(change, RT_FILE_WRITE, to_dir, to, rc);
}

static int hook_clonefile(const char *from, const char *to, uint32_t flags) {
    rt_change change = rt_before_change(RT_EXISTED_NO);
    return cloned(change, AT_FDCWD, to, clonefile(from, to, flags));
}
RT_INTERPOSE(hook_clonefile, clonefile);

static int hook_clonefileat(int from_dir, const char *from, int to_dir, const char *to,
                            uint32_t flags) {
    rt_change change = rt_before_change(RT_EXISTED_NO);
    return cloned(change, to_dir, to, clonefileat(from_dir, from, to_dir, to, flags));
}
RT_INTERPOSE(hook_clonefileat, clonefileat);

static int hook_fclonefileat(int from, int to_dir, const char *to, uint32_t flags) {
    rt_change change = rt_before_change(RT_EXISTED_NO);
    return cloned(change, to_dir, to, fclonefileat(from, to_dir, to, flags));
}
RT_INTERPOSE(hook_fclonefileat, fclonefileat);
