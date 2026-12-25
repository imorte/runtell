/* Hooks for everything that takes a path. */
#include "library.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/attr.h>
#include <sys/clonefile.h>
#include <sys/stat.h>
#include <unistd.h>

/* Interposing a function that this macOS does not have yet is ignored by dyld. */
#pragma clang diagnostic ignored "-Wunguarded-availability-new"
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

/* Not in public headers, but used by libc and system libraries, SQLite for one. */
int open_nocancel(const char *path, int flags, ...) __asm("_open$NOCANCEL");
int openat_nocancel(int fd, const char *path, int flags, ...) __asm("_openat$NOCANCEL");
int guarded_open_np(const char *path, const uint64_t *guard, unsigned guard_flags, int flags, ...);
int openat_dprotected_np(int fd, const char *path, int flags, int protection, int dp_flags, ...);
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
    return rt_observing() && !rt_is_starter() && error != EFAULT && path && *path;
}

static void report(rt_file_op op, int fd, const char *path, int error) {
    if (!worth_reporting(path, error)) return;
    int saved = errno;
    char buffer[RT_PATH_SIZE];
    rt_event e;
    memset(&e, 0, sizeof e);
    e.type = RT_EVENT_FILE;
    e.u.file.op = op;
    e.u.file.result = result_of(error);
    e.u.file.path = rt_locate(fd, path, buffer);
    if (e.u.file.path) rt_emit(&e);
    errno = saved;
}

/* For functions that return -1 and set errno. */
static int reported(rt_file_op op, int fd, const char *path, int rc) {
    report(op, fd, path, rc == -1 ? errno : 0);
    return rc;
}

static int reported_rename(int from_fd, const char *from, int to_fd, const char *to, int rc) {
    int saved = errno, error = rc == -1 ? errno : 0;
    if (worth_reporting(from, error) && to && *to) {
        char a[RT_PATH_SIZE], b[RT_PATH_SIZE];
        rt_event e;
        memset(&e, 0, sizeof e);
        e.type = RT_EVENT_FILE;
        e.u.file.op = RT_FILE_RENAME;
        e.u.file.result = result_of(error);
        e.u.file.path = rt_locate(from_fd, from, a);
        e.u.file.to = rt_locate(to_fd, to, b);
        if (e.u.file.path && e.u.file.to) rt_emit(&e);
    }
    errno = saved;
    return rc;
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

static void report_listing(int fd) {
    char path[PATH_MAX];
    int saved = errno;
    if (rt_observing() && !set_listed(fd, true) && rt_fcntl(fd, F_GETPATH, path) == 0) {
        report(RT_FILE_LIST, AT_FDCWD, path, 0);
    }
    errno = saved;
}

static DIR *hook_fdopendir(int fd) {
    DIR *d = fdopendir(fd);
    if (d) report_listing(fd);
    return d;
}
RT_INTERPOSE(hook_fdopendir, fdopendir);

static int hook_getattrlistbulk(int fd, void *list, void *out, size_t size, uint64_t options) {
    int rc = getattrlistbulk(fd, list, out, size, options);
    if (rc >= 0) report_listing(fd);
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

/* `by_libc`: libc opens directories only to list them, programs also for other things. */
static int opened(int fd, int dir, const char *path, int flags, bool by_libc) {
    int error = fd == -1 ? errno : 0, access_mode = flags & O_ACCMODE;
    if (!worth_reporting(path, error)) return fd;
    if (flags & (O_EVTONLY | O_EXEC)) { /* includes O_SEARCH */
        report(RT_FILE_PROBE, dir, path, error);
        return fd;
    }
    /* Whether O_CREAT created anything is unknown without O_EXCL. */
    bool writes = access_mode != O_RDONLY || flags & (O_CREAT | O_TRUNC);
    if (!writes) {
        struct stat st;
        int saved = errno;
        bool directory = fd == -1 ? flags & O_DIRECTORY : fstat(fd, &st) == 0 && S_ISDIR(st.st_mode);
        errno = saved;
        if (directory) {
            if (fd != -1) set_listed(fd, by_libc);
            report(by_libc ? RT_FILE_LIST : RT_FILE_PROBE, dir, path, error);
            return fd;
        }
    }
    if (access_mode != O_WRONLY) report(RT_FILE_READ, dir, path, error);
    if (writes) report(RT_FILE_WRITE, dir, path, error);
    return fd;
}

static int hook_open(const char *path, int flags, ...) {
    READ_MODE(flags)
    return opened(open(path, flags, mode), AT_FDCWD, path, flags, false);
}
RT_INTERPOSE(hook_open, open);

static int hook_open_nocancel(const char *path, int flags, ...) {
    READ_MODE(flags)
    return opened(open_nocancel(path, flags, mode), AT_FDCWD, path, flags, true);
}
RT_INTERPOSE(hook_open_nocancel, open_nocancel);

static int hook_openat(int dir, const char *path, int flags, ...) {
    READ_MODE(flags)
    return opened(openat(dir, path, flags, mode), dir, path, flags, false);
}
RT_INTERPOSE(hook_openat, openat);

static int hook_openat_nocancel(int dir, const char *path, int flags, ...) {
    READ_MODE(flags)
    return opened(openat_nocancel(dir, path, flags, mode), dir, path, flags, true);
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
    int fd = open_dprotected_np(path, flags, protection, dp_flags, mode);
    return opened(fd, AT_FDCWD, path, flags, false);
}
RT_INTERPOSE(hook_open_dprotected, open_dprotected_np);

static int hook_guarded_open(const char *path, const uint64_t *guard, unsigned guard_flags,
                             int flags, ...) {
    READ_MODE(flags)
    int fd = guarded_open_np(path, guard, guard_flags, flags, mode);
    return opened(fd, AT_FDCWD, path, flags, false);
}
RT_INTERPOSE(hook_guarded_open, guarded_open_np);

/* ---- Checking ---- */

static int hook_stat(const char *path, struct stat *st) {
    return reported(RT_FILE_PROBE, AT_FDCWD, path, stat(path, st));
}
RT_INTERPOSE(hook_stat, stat);

static int hook_lstat(const char *path, struct stat *st) {
    return reported(RT_FILE_PROBE, AT_FDCWD, path, lstat(path, st));
}
RT_INTERPOSE(hook_lstat, lstat);

static int hook_fstatat(int dir, const char *path, struct stat *st, int flag) {
    return reported(RT_FILE_PROBE, dir, path, fstatat(dir, path, st, flag));
}
RT_INTERPOSE(hook_fstatat, fstatat);

#ifdef __x86_64__
/* Programs built for macOS 10.5 and older use another struct stat. */
int stat_old(const char *path, void *st) __asm("_stat");
int lstat_old(const char *path, void *st) __asm("_lstat");

static int hook_stat_old(const char *path, void *st) {
    return reported(RT_FILE_PROBE, AT_FDCWD, path, stat_old(path, st));
}
RT_INTERPOSE(hook_stat_old, stat_old);

static int hook_lstat_old(const char *path, void *st) {
    return reported(RT_FILE_PROBE, AT_FDCWD, path, lstat_old(path, st));
}
RT_INTERPOSE(hook_lstat_old, lstat_old);
#endif

static int hook_statx(const char *path, struct stat *st, filesec_t security) {
    return reported(RT_FILE_PROBE, AT_FDCWD, path, statx_np(path, st, security));
}
RT_INTERPOSE(hook_statx, statx_np);

static int hook_lstatx(const char *path, struct stat *st, filesec_t security) {
    return reported(RT_FILE_PROBE, AT_FDCWD, path, lstatx_np(path, st, security));
}
RT_INTERPOSE(hook_lstatx, lstatx_np);

static int hook_access(const char *path, int mode) {
    return reported(RT_FILE_PROBE, AT_FDCWD, path, access(path, mode));
}
RT_INTERPOSE(hook_access, access);

static int hook_faccessat(int dir, const char *path, int mode, int flag) {
    return reported(RT_FILE_PROBE, dir, path, faccessat(dir, path, mode, flag));
}
RT_INTERPOSE(hook_faccessat, faccessat);

static ssize_t hook_readlink(const char *path, char *out, size_t size) {
    ssize_t n = readlink(path, out, size);
    reported(RT_FILE_PROBE, AT_FDCWD, path, n < 0 ? -1 : 0);
    return n;
}
RT_INTERPOSE(hook_readlink, readlink);

static ssize_t hook_readlinkat(int dir, const char *path, char *out, size_t size) {
    ssize_t n = readlinkat(dir, path, out, size);
    reported(RT_FILE_PROBE, dir, path, n < 0 ? -1 : 0);
    return n;
}
RT_INTERPOSE(hook_readlinkat, readlinkat);

static int hook_getattrlist(const char *path, void *list, void *out, size_t size,
                            unsigned int options) {
    return reported(RT_FILE_PROBE, AT_FDCWD, path, getattrlist(path, list, out, size, options));
}
RT_INTERPOSE(hook_getattrlist, getattrlist);

static int hook_getattrlistat(int dir, const char *path, void *list, void *out, size_t size,
                              unsigned long options) {
    return reported(RT_FILE_PROBE, dir, path, getattrlistat(dir, path, list, out, size, options));
}
RT_INTERPOSE(hook_getattrlistat, getattrlistat);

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

/* ---- Changing ---- */

static int hook_mkdir(const char *path, mode_t mode) {
    return reported(RT_FILE_MKDIR, AT_FDCWD, path, mkdir(path, mode));
}
RT_INTERPOSE(hook_mkdir, mkdir);

static int hook_mkdirat(int dir, const char *path, mode_t mode) {
    return reported(RT_FILE_MKDIR, dir, path, mkdirat(dir, path, mode));
}
RT_INTERPOSE(hook_mkdirat, mkdirat);

static int hook_unlink(const char *path) {
    return reported(RT_FILE_DELETE, AT_FDCWD, path, unlink(path));
}
RT_INTERPOSE(hook_unlink, unlink);

static int hook_unlinkat(int dir, const char *path, int flag) {
    return reported(RT_FILE_DELETE, dir, path, unlinkat(dir, path, flag));
}
RT_INTERPOSE(hook_unlinkat, unlinkat);

static int hook_rmdir(const char *path) {
    return reported(RT_FILE_DELETE, AT_FDCWD, path, rmdir(path));
}
RT_INTERPOSE(hook_rmdir, rmdir);

/* Checks first whether it is a directory. */
static int hook_remove(const char *path) {
    rt_quiet_begin();
    int rc = remove(path);
    rt_quiet_end();
    return reported(RT_FILE_DELETE, AT_FDCWD, path, rc);
}
RT_INTERPOSE(hook_remove, remove);

static int hook_rename(const char *from, const char *to) {
    return reported_rename(AT_FDCWD, from, AT_FDCWD, to, rename(from, to));
}
RT_INTERPOSE(hook_rename, rename);

static int hook_renameat(int from_dir, const char *from, int to_dir, const char *to) {
    return reported_rename(from_dir, from, to_dir, to, renameat(from_dir, from, to_dir, to));
}
RT_INTERPOSE(hook_renameat, renameat);

static int hook_renameatx(int from_dir, const char *from, int to_dir, const char *to,
                          unsigned int flags) {
    int rc = renameatx_np(from_dir, from, to_dir, to, flags);
    reported_rename(from_dir, from, to_dir, to, rc);
    if (rc == 0 && flags & RENAME_SWAP) reported_rename(to_dir, to, from_dir, from, rc);
    return rc;
}
RT_INTERPOSE(hook_renameatx, renameatx_np);

static int hook_renamex(const char *from, const char *to, unsigned int flags) {
    int rc = renamex_np(from, to, flags);
    reported_rename(AT_FDCWD, from, AT_FDCWD, to, rc);
    if (rc == 0 && flags & RENAME_SWAP) reported_rename(AT_FDCWD, to, AT_FDCWD, from, rc);
    return rc;
}
RT_INTERPOSE(hook_renamex, renamex_np);

static int hook_truncate(const char *path, off_t length) {
    return reported(RT_FILE_WRITE, AT_FDCWD, path, truncate(path, length));
}
RT_INTERPOSE(hook_truncate, truncate);

static int hook_symlink(const char *target, const char *path) {
    return reported(RT_FILE_WRITE, AT_FDCWD, path, symlink(target, path));
}
RT_INTERPOSE(hook_symlink, symlink);

static int hook_symlinkat(const char *target, int dir, const char *path) {
    return reported(RT_FILE_WRITE, dir, path, symlinkat(target, dir, path));
}
RT_INTERPOSE(hook_symlinkat, symlinkat);

static int hook_link(const char *from, const char *to) {
    return reported(RT_FILE_WRITE, AT_FDCWD, to, link(from, to));
}
RT_INTERPOSE(hook_link, link);

static int hook_linkat(int from_dir, const char *from, int to_dir, const char *to, int flag) {
    return reported(RT_FILE_WRITE, to_dir, to, linkat(from_dir, from, to_dir, to, flag));
}
RT_INTERPOSE(hook_linkat, linkat);

static int hook_mkfifo(const char *path, mode_t mode) {
    return reported(RT_FILE_WRITE, AT_FDCWD, path, mkfifo(path, mode));
}
RT_INTERPOSE(hook_mkfifo, mkfifo);

/* ---- Cloning ---- */

/* `from` is NULL if the source was given as an open file. */
static int cloned(int from_dir, const char *from, int to_dir, const char *to, int rc) {
    int saved = errno, error = rc == -1 ? errno : 0;
    /* copyfile tries to clone first and copies if that is not possible. */
    if (error == ENOTSUP || error == EXDEV || error == EEXIST) return rc;
    if (error == ENOENT && from && faccessat(from_dir, from, F_OK, 0) != 0) {
        report(RT_FILE_READ, from_dir, from, ENOENT);
    } else {
        if (from) report(RT_FILE_READ, from_dir, from, error == ENOENT ? 0 : error);
        report(RT_FILE_WRITE, to_dir, to, error);
    }
    errno = saved;
    return rc;
}

static int hook_clonefile(const char *from, const char *to, uint32_t flags) {
    return cloned(AT_FDCWD, from, AT_FDCWD, to, clonefile(from, to, flags));
}
RT_INTERPOSE(hook_clonefile, clonefile);

static int hook_clonefileat(int from_dir, const char *from, int to_dir, const char *to,
                            uint32_t flags) {
    return cloned(from_dir, from, to_dir, to, clonefileat(from_dir, from, to_dir, to, flags));
}
RT_INTERPOSE(hook_clonefileat, clonefileat);

static int hook_fclonefileat(int from, int to_dir, const char *to, uint32_t flags) {
    return cloned(AT_FDCWD, NULL, to_dir, to, fclonefileat(from, to_dir, to, flags));
}
RT_INTERPOSE(hook_fclonefileat, fclonefileat);
