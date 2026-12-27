/*
 * Does things that the observer must see. usage: actor <scene> <empty directory>
 * [more]. Every scene starts in that directory. What it does is written down again,
 * as the expected events, in test_observer.c.
 */
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/capability.h>
#include <linux/filter.h>
#include <linux/fs.h>
#include <linux/io_uring.h>
#include <linux/ptrace.h>
#include <linux/sched.h>
#include <linux/seccomp.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <unistd.h>

/* Newer than some system headers. */
#ifndef SYS_open_tree
#define SYS_open_tree 428
#define SYS_move_mount 429
#endif
#ifndef SYS_clone3
#define SYS_clone3 435
#endif
#ifndef STATX_ALL /* musl before 1.2.5 */
#define STATX_ALL 0xfffu
#endif
#ifndef SYS_openat2
#define SYS_openat2 437
#endif
#ifndef SYS_faccessat2
#define SYS_faccessat2 439
#endif
#ifndef SYS_fchmodat2
#define SYS_fchmodat2 452
#endif
#ifndef SYS_setxattrat
#define SYS_setxattrat 463
#define SYS_getxattrat 464
#define SYS_listxattrat 465
#define SYS_removexattrat 466
#endif
#ifndef SYS_file_getattr
#define SYS_file_getattr 468
#define SYS_file_setattr 469
#endif

extern char **environ;
static char **args;
static char self[4096];

/* A scene that cannot do what it is supposed to do ends with this code. */
static void check(int ok, const char *what) {
    if (ok) return;
    fprintf(stderr, "actor: %s: %s\n", what, strerror(errno));
    _exit(99);
}

static int touch(const char *path) {
    int fd = open(path, O_WRONLY | O_CREAT, 0644);
    if (fd >= 0) close(fd);
    return fd >= 0;
}

static void pause_ms(int ms) {
    struct timespec t = {ms / 1000, ms % 1000 * 1000000L};
    while (nanosleep(&t, &t) != 0 && errno == EINTR) {
    }
}

static int ended(pid_t pid) {
    int status;
    check(waitpid(pid, &status, 0) == pid, "waitpid");
    return status;
}

/* ---- Files ---- */

static int files(void) {
    struct stat st;
    char buffer[16];
    check(touch("a"), "touch");
    close(open("a", O_RDWR));
    close(open("./a", O_RDONLY));
    check(open("none", O_RDONLY) < 0, "open none");
    check(open("a/b", O_RDONLY) < 0, "open a/b");
    check(open("a", O_WRONLY | O_CREAT | O_EXCL, 0644) < 0, "open a again");
    close(open("a", O_RDONLY | O_CREAT, 0644));
    close(creat("b", 0644));
    check(truncate("b", 10) == 0, "truncate");
    check(mkdir("d", 0755) == 0, "mkdir");
    check(mkdir("d", 0755) < 0, "mkdir again");
    DIR *d = opendir("d");
    check(d != NULL, "opendir");
    while (readdir(d)) {
    }
    closedir(d);
    close(open("d", O_RDONLY));
    check(!opendir("nodir"), "opendir nodir");
    check(open("a", O_RDONLY | O_DIRECTORY) < 0, "open a as directory");
    check(stat("a", &st) == 0, "stat");
    check(lstat("a", &st) == 0, "lstat");
    check(access("a", R_OK) == 0, "access");
    check(access("none", R_OK) < 0, "access none");
    check(readlink("a", buffer, sizeof buffer) < 0, "readlink a");
    check(symlink("a", "s") == 0, "symlink");
    check(readlink("s", buffer, sizeof buffer) == 1, "readlink s");
    check(link("a", "h") == 0, "link");
    check(link("none", "h2") < 0, "link none");
    check(rename("b", "c") == 0, "rename");
    check(rename("none", "x") < 0, "rename none");
    check(chmod("a", 0600) == 0, "chmod");
    check(utimes("a", NULL) == 0, "utimes");
    check(unlink("c") == 0, "unlink");
    check(unlink("none") < 0, "unlink none");
    check(rmdir("d") == 0, "rmdir");
    check(chdir("nodir") < 0, "chdir");
    check(open("", O_RDONLY) < 0, "open nothing");
    return 0;
}

static int descriptors(void) {
    struct stat st;
    struct {
        unsigned long long flags, mode, resolve;
    } how = {O_RDONLY, 0, 0x10 /* RESOLVE_IN_ROOT */};
    check(mkdir("d", 0755) == 0 && mkdir("d (deleted)", 0755) == 0 && mkdir("gone", 0755) == 0,
          "mkdir");
    int d = open("d", O_RDONLY | O_DIRECTORY), marked = open("d (deleted)", O_PATH);
    int gone = open("gone", O_PATH);
    check(d >= 0 && marked >= 0 && gone >= 0, "open directories");
    check(rmdir("gone") == 0, "rmdir");

    close(openat(d, "f", O_WRONLY | O_CREAT, 0644));
    close(openat(marked, "f", O_WRONLY | O_CREAT, 0644));
    check(openat(gone, "f", O_RDONLY) < 0, "open in a deleted directory");
    check(openat(999, "f", O_RDONLY) < 0, "open in no directory");
    check(fstatat(d, "f", &st, AT_SYMLINK_NOFOLLOW) == 0, "fstatat");
    check(fstatat(d, "", &st, AT_EMPTY_PATH) == 0, "fstatat itself");
    close(openat(d, "../d/f", O_RDONLY));
    /* Old systems do not have this one. */
    check(syscall(SYS_faccessat2, d, "f", R_OK, AT_EACCESS) == 0 || errno == ENOSYS, "faccessat2");
    int fd = (int)syscall(SYS_openat2, d, "/f", &how, sizeof how);
    check(fd >= 0, "openat2");
    close(fd);
    check(renameat(d, "f", AT_FDCWD, "g") == 0, "renameat");
    check(touch("x"), "touch");
    check(syscall(SYS_renameat2, AT_FDCWD, "g", d, "../x", RENAME_EXCHANGE) == 0, "renameat2");
    check(mkdirat(d, "e", 0755) == 0 && unlinkat(d, "e", AT_REMOVEDIR) == 0, "mkdirat");
    fd = open(".", O_TMPFILE | O_RDWR, 0644);
    check(fd >= 0, "open without a name");
    char link[64];
    snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
    check(linkat(AT_FDCWD, link, d, "named", AT_SYMLINK_FOLLOW) == 0, "linkat");
    return 0;
}

/* Whether something was there before, seen from places where that is easily mistaken. */
static int existed(void) {
    struct {
        unsigned long long flags, mode, resolve;
    } how = {O_WRONLY | O_CREAT, 0644, 0x10 /* RESOLVE_IN_ROOT */};
    check(mkdir("d", 0755) == 0 && mkdir("d/sub", 0755) == 0, "mkdir");
    int d = open("d", O_RDONLY | O_DIRECTORY);
    /* The same name here and there. */
    check(touch("here") && touch("d/there"), "touch");
    close(openat(d, "here", O_WRONLY | O_CREAT, 0644));
    close(openat(d, "there", O_WRONLY | O_CREAT, 0644));
    close(openat(d, "../here", O_WRONLY | O_CREAT | O_TRUNC, 0644));
    close(open("excl", O_WRONLY | O_CREAT | O_EXCL, 0644));
    close(open("excl", O_WRONLY));
    /* A link is something, wherever it leads. */
    check(symlink("here", "link") == 0 && symlink("nowhere", "dangling") == 0, "symlink");
    check(touch("link") && touch("dangling"), "touch");
    check(symlink("d", "linked") == 0 && touch("linked/there") && touch("linked/new"), "touch");
    /* Down there this is not the root directory. */
    check(symlink("/sub", "d/up") == 0 && touch("d/sub/deep"), "symlink");
    close((int)syscall(SYS_openat2, d, "/up/deep", &how, sizeof how));
    close((int)syscall(SYS_openat2, d, "/up/deeper", &how, sizeof how));

    check(touch("a") && touch("b"), "touch");
    check(rename("a", "b") == 0 && rename("b", "c") == 0, "rename");
    check(renameat(AT_FDCWD, "c", d, "here") == 0, "renameat");
    check(renameat(d, "here", d, "nowhere") == 0, "renameat");
    check(rename("dangling", "link") == 0, "rename links");
    check(syscall(SYS_renameat2, d, "nowhere", d, "moved", RENAME_NOREPLACE) == 0, "renameat2");

    /* Ours has this number, but whoever looks from outside may not. */
    check(dup2(open("here", O_WRONLY), 77) == 77, "dup2");
    check(touch("/dev/fd/77") && touch("/proc/self/fd/77"), "touch by number");

    /* A directory that is somewhere else by now. */
    check(rename("d", "e") == 0 && chdir("e") == 0 && rename("../e", "../f") == 0, "rename d");
    check(touch("there") && touch("late"), "touch");
    return 0;
}

/* Paths that cannot be read in full, or at all. */
static int addresses(void) {
    long page = sysconf(_SC_PAGESIZE);
    char *area = mmap(NULL, (size_t)page * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS,
                      -1, 0);
    check(area != MAP_FAILED && munmap(area + page, (size_t)page) == 0, "mmap");
    char *end = area + page;
    memcpy(end - 5, "last", 5);
    check(open(end - 5, O_RDONLY) < 0 && errno == ENOENT, "open at the end");
    memcpy(end - 4, "cut!", 4);
    check(syscall(SYS_openat, AT_FDCWD, end - 4, O_RDONLY) < 0 && errno == EFAULT, "open beyond");
    check(syscall(SYS_openat, AT_FDCWD, (void *)8, O_RDONLY) < 0 && errno == EFAULT, "open 8");
    check(syscall(SYS_openat, AT_FDCWD, (void *)-4096L, O_RDONLY) < 0 && errno == EFAULT,
          "open -4096");
    char *longest = malloc(100000);
    check(longest != NULL, "malloc");
    memset(longest, 'x', 99999);
    longest[99999] = '\0';
    check(open(longest, O_RDONLY) < 0 && errno == ENAMETOOLONG, "open a long name");
    longest[250] = '\0';
    check(open(longest, O_RDONLY) < 0 && errno == ENOENT, "open a shorter one");
    return 0;
}

/* So deep that the system cannot tell the path any more. */
static int deep(void) {
    char name[201];
    memset(name, 'd', sizeof name - 1);
    name[sizeof name - 1] = '\0';
    for (int i = 0; i < 31; i++) check(mkdir(name, 0755) == 0 && chdir(name) == 0, "mkdir");
    check(touch("deep"), "touch");
    return 0;
}

static int write_line(const char *path, const char *line) {
    FILE *f = fopen(path, "w");
    int ok = f && fputs(line, f) >= 0;
    if (f && fclose(f) != 0) ok = 0;
    return ok;
}

/* Gets a root directory of its own, in which only the scene is the same as outside. */
static int own_root(void) {
    char inside[4200], part[4200];
    uid_t user = geteuid();
    gid_t group = getegid();
    char line[32];
    if (unshare(CLONE_NEWNS | CLONE_NEWUSER) != 0) return 77;
    snprintf(line, sizeof line, "0 %d 1", (int)user);
    if (!write_line("/proc/self/uid_map", line)) return 77; /* some systems forbid it */
    check(write_line("/proc/self/setgroups", "deny"), "setgroups");
    snprintf(line, sizeof line, "0 %d 1", (int)group);
    check(write_line("/proc/self/gid_map", line), "gid_map");
    if (mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL) != 0) return 77;
    check(mkdir("root", 0755) == 0 && mkdir("same", 0755) == 0, "mkdir");
    if (mount("none", "root", "tmpfs", 0, NULL) != 0) return 77;
    snprintf(inside, sizeof inside, "root%s", args[-1]);
    for (char *p = inside + 5; *p; p++) {
        if (*p != '/') continue;
        snprintf(part, sizeof part, "%.*s", (int)(p - inside), inside);
        mkdir(part, 0755);
    }
    check(mkdir(inside, 0755) == 0 && mkdir("root/old", 0755) == 0, "mkdir inside");
    check(mount(".", inside, NULL, MS_BIND | MS_REC, NULL) == 0, "mount");
    check(syscall(SYS_pivot_root, "root", "root/old") == 0 && chdir("/") == 0, "pivot_root");
    check(umount2("/old", MNT_DETACH) == 0, "umount");
    snprintf(part, sizeof part, "%s/same/file", args[-1]);
    check(touch(part), "touch the same");
    check(touch("/inside"), "touch inside");
    check(touch("relative"), "touch relative");
    check(chdir(args[-1]) == 0 && touch("same/again"), "touch again");
    return 0;
}

/* ---- Every call ---- */

/* Where every call is written down, with what should be seen of it. */
static FILE *list;

static const char *called;
#define CALL(name, ...) (called = #name, syscall(SYS_##name, __VA_ARGS__))

/*
 * `op` is what should be reported, `existed` what about the file before: new, old or "-".
 * A second path follows after "@/". A call that this system does not have is not seen.
 */
static long did(long result, const char *op, const char *existed, const char *name) {
    if (result < 0 && errno == ENOSYS) fprintf(list, "unknown %s\n", called);
    else fprintf(list, "%d %s %s %s\n", result < 0 ? errno : 0, op, existed, name);
    return result;
}

static const char *made(const char *name) {
    did(touch(name) ? 0 : -1, "write", "new", name);
    return name;
}

/* A file of this name, open only for reading. */
static int read_only(const char *name) {
    int fd = open(made(name), O_RDONLY);
    did(fd, "read", "-", name);
    return fd;
}

/*
 * Makes every call we follow at least once and by its number, because the C library
 * often makes another one than the function is called. What is not here has a scene of
 * its own: library, ring, traces, untraced, listener, own-view. remove-calls.sh checks
 * that nothing is forgotten.
 */
static int every_call(void) {
    struct {
        unsigned long long flags, mode, resolve;
    } how = {O_RDONLY, 0, 0};
    struct {
        unsigned long long value;
        unsigned size, flags;
    } attribute = {(unsigned long long)(unsigned long)"v", 1, 0};
    struct {
        struct file_handle head;
        unsigned char rest[128];
    } handle = {.head = {.handle_bytes = sizeof handle.rest}};
    unsigned long long attributes[8] = {0}; /* larger than what the system fills in */
    char buffer[4096];
    char *argv[] = {"none", NULL};
    int id;
    list = fopen(args[0], "w");
    check(list != NULL, args[0]);
    setvbuf(list, NULL, _IONBF, 0);
    int d = open("/proc/self/cwd", O_RDONLY | O_DIRECTORY);

    did(CALL(openat, d, made("openat"), O_RDONLY), "read", "-", "openat");
    did(CALL(openat2, d, made("openat2"), &how, sizeof how), "read", "-", "openat2");
    did(CALL(renameat, d, made("renameat"), d, "renamed"), "rename", "new", "renameat @/renamed");
    did(CALL(renameat2, d, made("renameat2"), d, "renamed", 0), "rename", "old",
        "renameat2 @/renamed");
    did(CALL(linkat, d, made("linkat"), d, "linked", 0), "write", "new", "linked");

    did(CALL(newfstatat, d, made("newfstatat"), buffer, 0), "probe", "-", "newfstatat");
    did(CALL(statx, d, made("statx"), 0, STATX_ALL, buffer), "probe", "-", "statx");
    did(CALL(faccessat, d, made("faccessat"), R_OK), "probe", "-", "faccessat");
    did(CALL(faccessat2, d, made("faccessat2"), R_OK, 0), "probe", "-", "faccessat2");
    did(CALL(readlinkat, d, made("readlinkat"), buffer, 9), "probe", "-", "readlinkat");
    did(CALL(name_to_handle_at, d, made("handle"), &handle, &id, 0), "probe", "-", "handle");
    did(CALL(getxattrat, d, made("getxattrat"), 0, "user.x", &attribute, 16), "probe", "-",
        "getxattrat");
    did(CALL(listxattrat, d, made("listxattrat"), 0, buffer, sizeof buffer), "probe", "-",
        "listxattrat");
    did(CALL(file_getattr, d, made("file_getattr"), attributes, sizeof attributes, 0), "probe", "-",
        "file_getattr");
    did(CALL(statfs, made("statfs"), buffer), "probe", "-", "statfs");
    did(CALL(chdir, "chdir"), "probe", "-", "chdir");
    did(CALL(getxattr, made("getxattr"), "user.x", buffer, 9), "probe", "-", "getxattr");
    did(CALL(lgetxattr, made("lgetxattr"), "user.x", buffer, 9), "probe", "-", "lgetxattr");
    did(CALL(listxattr, made("listxattr"), buffer, sizeof buffer), "probe", "-", "listxattr");
    did(CALL(llistxattr, made("llistxattr"), buffer, sizeof buffer), "probe", "-", "llistxattr");
    did(CALL(inotify_add_watch, inotify_init1(0), made("inotify"), IN_OPEN), "probe", "-",
        "inotify");

    did(CALL(truncate, made("truncate"), 9L), "write", "old", "truncate");
    did(CALL(setxattr, made("xattr"), "user.x", "v", 1, 0), "write", "old", "xattr");
    did(CALL(removexattr, "xattr", "user.x"), "write", "old", "xattr");
    did(CALL(lsetxattr, made("lxattr"), "user.x", "v", 1, 0), "write", "old", "lxattr");
    did(CALL(lremovexattr, "lxattr", "user.x"), "write", "old", "lxattr");
    did(CALL(setxattrat, d, made("xattrat"), 0, "user.x", &attribute, 16), "write", "old",
        "xattrat");
    did(CALL(removexattrat, d, "xattrat", 0, "user.x"), "write", "old", "xattrat");
    did(CALL(fchmodat, d, made("fchmodat"), 0600), "write", "old", "fchmodat");
    did(CALL(fchmodat2, d, made("fchmodat2"), 0600, 0), "write", "old", "fchmodat2");
    did(CALL(fchownat, d, made("fchownat"), -1, -1, 0), "write", "old", "fchownat");
    did(CALL(utimensat, d, made("utimensat"), NULL, 0), "write", "old", "utimensat");
    did(CALL(file_setattr, d, made("file_setattr"), attributes, 24, 0), "write", "old",
        "file_setattr");
    did(CALL(mknodat, d, "mknodat", S_IFIFO | 0600, 0), "write", "new", "mknodat");
    did(CALL(symlinkat, "x", d, "symlinkat"), "write", "new", "symlinkat");
    did(CALL(mkdirat, d, "mkdirat", 0700), "mkdir", "-", "mkdirat");
    did(CALL(unlinkat, d, made("unlinkat"), 0), "delete", "-", "unlinkat");
    did(CALL(chroot, "chroot"), "probe", "-", "chroot");
    did(CALL(execve, "execve", argv, NULL), "probe", "-", "execve");
    did(CALL(execveat, d, "execveat", argv, NULL, 0), "probe", "-", "execveat");

    /* The file behind a descriptor. */
    did(CALL(fchmod, read_only("fchmod"), 0600), "write", "old", "fchmod");
    did(CALL(fchown, read_only("fchown"), -1, -1), "write", "old", "fchown");
    int fd = read_only("fxattr");
    did(CALL(fsetxattr, fd, "user.x", "v", 1, 0), "write", "old", "fxattr");
    did(CALL(fremovexattr, fd, "user.x"), "write", "old", "fxattr");
    did(CALL(utimensat, read_only("futimens"), NULL, NULL, 0), "write", "old", "futimens");
    fd = read_only("empty path");
    did(CALL(utimensat, fd, "", NULL, AT_EMPTY_PATH), "write", "old", "empty path");
    did(CALL(fchownat, fd, "", -1, -1, AT_EMPTY_PATH), "write", "old", "empty path");
    did(CALL(fchmodat2, fd, "", 0600, AT_EMPTY_PATH), "write", "old", "empty path");
    did(CALL(setxattrat, fd, "", AT_EMPTY_PATH, "user.x", &attribute, 16), "write", "old",
        "empty path");
    did(CALL(removexattrat, fd, "", AT_EMPTY_PATH, "user.x"), "write", "old", "empty path");
    did(CALL(file_setattr, fd, "", attributes, 24, AT_EMPTY_PATH), "write", "old", "empty path");

    /* Needs rights that even root in a container does not have, and then tells no path. */
    fd = open("handle", O_RDONLY);
    did(fd, "read", "-", "handle");
    fd = (int)CALL(open_by_handle_at, fd, &handle, O_RDONLY);
    if (fd >= 0) did(fd, "read", "-", "handle");
    else fprintf(list, "unknown %s\n", called);

    struct sockaddr_un address = {.sun_family = AF_UNIX, .sun_path = "bind"};
    /* The upper half of a number that has only 32 bits can be anything. */
    did(CALL(bind, socket(AF_UNIX, SOCK_STREAM, 0), &address, sizeof address | 7ul << 32), "write",
        "new", "bind");

#ifdef __x86_64__
    did(CALL(open, made("open"), O_RDONLY), "read", "-", "open");
    did(CALL(creat, "creat", 0600), "write", "new", "creat");
    did(CALL(creat, "creat", 0600), "write", "old", "creat");
    did(CALL(rename, made("rename"), "renamed"), "rename", "old", "rename @/renamed");
    did(CALL(link, made("link"), "linked too"), "write", "new", "linked too");
    did(CALL(stat, made("stat"), buffer), "probe", "-", "stat");
    did(CALL(lstat, made("lstat"), buffer), "probe", "-", "lstat");
    did(CALL(access, made("access"), R_OK), "probe", "-", "access");
    did(CALL(readlink, made("readlink"), buffer, 9), "probe", "-", "readlink");
    did(CALL(chmod, made("chmod"), 0600), "write", "old", "chmod");
    did(CALL(chown, made("chown"), -1, -1), "write", "old", "chown");
    did(CALL(lchown, made("lchown"), -1, -1), "write", "old", "lchown");
    did(CALL(utime, made("utime"), NULL), "write", "old", "utime");
    did(CALL(utimes, made("utimes"), NULL), "write", "old", "utimes");
    did(CALL(futimesat, d, made("futimesat"), NULL), "write", "old", "futimesat");
    did(CALL(futimesat, read_only("futimes"), NULL, NULL), "write", "old", "futimes");
    did(CALL(mknod, "mknod", S_IFIFO | 0600, 0), "write", "new", "mknod");
    did(CALL(symlink, "x", "symlink"), "write", "new", "symlink");
    did(CALL(mkdir, "mkdir", 0700), "mkdir", "-", "mkdir");
    did(CALL(rmdir, "mkdir"), "delete", "-", "mkdir");
    did(CALL(unlink, made("unlink")), "delete", "-", "unlink");
#endif
    return 0;
}

/* What looks like a change to a file, but is none. */
static int no_files(void) {
    struct sockaddr_un address = {.sun_family = AF_UNIX};
    const socklen_t family_only = sizeof address.sun_family;
    int s[2];
    /* Sockets without a file: the system chooses the name, or it starts with a NUL. */
    check(bind(socket(AF_UNIX, SOCK_DGRAM, 0), (void *)&address, family_only) == 0, "bind");
    snprintf(address.sun_path + 1, sizeof address.sun_path - 1, "runtell-test-%d", (int)getpid());
    check(bind(socket(AF_UNIX, SOCK_DGRAM, 0), (void *)&address, sizeof address) == 0, "bind");
    struct sockaddr_storage other = {.ss_family = AF_INET};
    check(bind(socket(AF_INET, SOCK_STREAM, 0), (void *)&other, sizeof other) == 0, "bind");
    /* Not files, or files without a name. */
    check(socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0 && fchmod(s[0], 0600) == 0, "fchmod");
    check(fchmod(999, 0600) < 0, "fchmod nothing");
    int fd = open(".", O_TMPFILE | O_RDWR, 0644);
    check(fd >= 0 && fchmod(fd, 0600) == 0, "open without a name");
    fd = open("gone", O_RDWR | O_CREAT, 0644);
    check(fd >= 0 && unlink("gone") == 0 && fchmod(fd, 0600) == 0 && futimens(fd, NULL) == 0,
          "change what is gone");
    check(syscall(SYS_fchownat, fd, "", -1, -1, 0) < 0 && errno == ENOENT, "fchownat");
    /* The name of a socket may be cut off without a NUL. */
    memset(address.sun_path, 's', sizeof address.sun_path);
    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    check(bind(fd, (void *)&address, family_only + 6) == 0, "bind");
    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    check(bind(fd, (void *)&address, family_only + 6) < 0 && errno == EADDRINUSE, "bind again");
    /* It still has a name, but not the one it was opened by. */
    fd = open("first", O_RDWR | O_CREAT, 0644);
    check(fd >= 0 && link("first", "second") == 0 && unlink("first") == 0, "link");
    check(fchmod(fd, 0600) == 0, "fchmod");
    /* Its own directory. */
    check(syscall(SYS_fchownat, AT_FDCWD, "", -1, -1, AT_EMPTY_PATH) == 0, "fchownat");
    return 0;
}

/* ---- Files again ---- */

/* A child as from fork. From outside nobody can see what else it was asked for. */
static pid_t fork_with(unsigned long long flags) {
    unsigned long long how[8] = {flags, 0, 0, 0, SIGCHLD};
    return (pid_t)syscall(SYS_clone3, how, sizeof how);
}

/* From now on "out" is the directory "in". */
static int hide(void) {
    return mount("in", "out", NULL, MS_BIND, NULL) == 0;
}

static int hide_in_child(void) {
    pid_t child = fork();
    if (child == 0) _exit(!hide());
    return ended(child) == 0;
}

/*
 * Each time there is one call after which a path leads to another file than for everyone
 * else. Ends with 77 if the system does not allow it.
 */
static int own_view(void) {
    const unsigned long long alone = CLONE_NEWUSER | CLONE_NEWNS;
    const char *way = args[0];
    char path[4200];
    pid_t child;
    if (strcmp(way, "unshare") == 0) {
        if (unshare(CLONE_NEWUSER | CLONE_NEWNS) != 0 || !hide_in_child()) return 77;
        return !touch("out/x");
    }
    if (strcmp(way, "setns") == 0) {
        child = fork();
        if (child == 0) {
            int ok = unshare(CLONE_NEWUSER | CLONE_NEWNS) == 0 && hide();
            check(touch(ok ? "ready" : "failed"), "touch");
            pause_ms(10000);
            _exit(0);
        }
        while (access("ready", F_OK) != 0 && access("failed", F_OK) != 0) pause_ms(1);
        if (access("failed", F_OK) == 0) return 77;
        snprintf(path, sizeof path, "/proc/%d/ns/user", (int)child);
        int user = open(path, O_RDONLY);
        snprintf(path, sizeof path, "/proc/%d/ns/mnt", (int)child);
        int files = open(path, O_RDONLY);
        check(setns(user, CLONE_NEWUSER) == 0 && setns(files, CLONE_NEWNS) == 0, "setns");
        kill(child, SIGKILL);
        snprintf(path, sizeof path, "%s/out/x", args[-1]);
        return !touch(path);
    }
    if (strcmp(way, "clone") == 0) {
        child = (pid_t)syscall(SYS_clone, (unsigned long)alone | SIGCHLD, 0, 0, 0, 0);
        if (child == 0) _exit(hide_in_child() ? !touch("out/x") : 77);
    } else {
        child = fork_with(strcmp(way, "chroot") == 0 ? CLONE_NEWUSER : alone);
    }
    if (child != 0) return child < 0 ? 77 : WEXITSTATUS(ended(child));

    if (strcmp(way, "mount") == 0) {
        if (!hide()) _exit(77);
    } else if (strcmp(way, "move_mount") == 0) {
        int tree = (int)syscall(SYS_open_tree, AT_FDCWD, "in", 1 /* OPEN_TREE_CLONE */);
        if (tree < 0) _exit(77);
        check(syscall(SYS_move_mount, tree, "", AT_FDCWD, "out", 4 /* F_EMPTY_PATH */) == 0,
              "move_mount");
    } else if (strcmp(way, "pivot_root") == 0) {
        if (!hide_in_child()) _exit(77);
        check(syscall(SYS_pivot_root, "out", "out") == 0, "pivot_root");
        _exit(!touch("/x"));
    } else {
        /* A link that leads to different places, depending on where the root is. */
        check(mkdir("out/tmp", 0755) == 0 && touch("out/tmp/there"), "mkdir");
        check(symlink("/tmp", "out/up") == 0, "symlink");
        if (chroot("out") != 0) _exit(77);
        check(touch("/up/there") && chdir("/") == 0 && touch("up/there"), "touch");
        _exit(!touch("/x"));
    }
    _exit(!touch("out/x"));
}

static int denied(void) {
    check(touch("locked") && chmod("locked", 0) == 0, "chmod");
    check(open("locked", O_RDWR) < 0 && errno == EACCES, "open locked");
    return 0;
}

#ifndef STATIC
static int library(void) {
    void *l = dlopen(args[0], RTLD_NOW);
    check(l != NULL, "dlopen");
    close(open(args[0], O_RDONLY)); /* reading it later is not loading */
    return 0;
}
#endif

/* A signal arrives while the call waits. It must work, and count once. */
static void ignore_alarm(int signal) {
    (void)signal;
}

static int interrupted(void) {
    struct sigaction action = {.sa_handler = ignore_alarm, .sa_flags = SA_RESTART};
    sigaction(SIGALRM, &action, NULL);
    check(mkfifo("pipe", 0644) == 0, "mkfifo");
    pid_t writer = fork();
    if (writer == 0) {
        pause_ms(100);
        int fd = open("pipe", O_WRONLY);
        _exit(fd < 0);
    }
    struct itimerval timer = {{0, 10000}, {0, 10000}};
    setitimer(ITIMER_REAL, &timer, NULL);
    int fd = open("pipe", O_RDONLY);
    check(fd >= 0, "open pipe");
    return ended(writer);
}

static int no_descriptors(void) {
    for (int fd = 0; fd < 1024; fd++) close(fd);
    return !touch("still here");
}

/* ---- Processes ---- */

static int forks(void) {
    pid_t child = fork();
    if (child == 0) {
        pid_t silent = fork();
        if (silent == 0) _exit(6);
        ended(silent);
        _exit(touch("child") ? 5 : 1);
    }
    check(WEXITSTATUS(ended(child)) == 5, "child");
    return 0;
}

/* Children of such a process are gone as soon as they have ended. */
static int ignores_children(void) {
    signal(SIGCHLD, SIG_IGN);
    if (fork() == 0) _exit(6);
    while (wait(NULL) > 0) {
    }
    return 0;
}

static int executes(void) {
    char *argv[] = {"by path", "exit", ".", "", "two words", NULL};
    pid_t child = vfork();
    if (child == 0) {
        execv("none", argv);
        execv(self, argv);
        _exit(1);
    }
    ended(child);
    argv[0] = "spawned";
    check(posix_spawn(&child, self, NULL, NULL, argv, environ) == 0, "posix_spawn");
    ended(child);
    argv[0] = "by descriptor";
    child = fork();
    if (child == 0) {
        fexecve(open(self, O_PATH | O_CLOEXEC), argv, environ);
        _exit(1);
    }
    ended(child);
    argv[0] = "last";
    execv(self, argv);
    return 1;
}

static int exits(void) {
    return 3;
}

static int killed(void) {
    raise(SIGKILL);
    return 1;
}

static int crashes(void) {
    prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
    raise(SIGSEGV);
    return 1;
}

static void *open_files(void *context) {
    char name[32];
    int n = (int)(long)context;
    for (int i = 0; i < 20; i++) {
        snprintf(name, sizeof name, "t%d-%d", n, i);
        check(touch(name), "touch");
    }
    return NULL;
}

static int threads(void) {
    pthread_t list[40];
    for (long round = 0; round < 5; round++) {
        for (long i = 0; i < 8; i++) {
            check(pthread_create(&list[i], NULL, open_files, (void *)(round * 8 + i)) == 0,
                  "pthread_create");
        }
        for (int i = 0; i < 8; i++) pthread_join(list[i], NULL);
    }
    return 0;
}

/* Makes changes until somebody ends it. */
static void *change_files(void *context) {
    char name[32], moved[40];
    for (int i = 0;; i++) {
        snprintf(name, sizeof name, "%d-%d", (int)(long)context, i);
        snprintf(moved, sizeof moved, "%s-moved", name);
        touch(name);
        if (i % 4 == 1) unlink(name);
        if (i % 4 == 2) rename(name, moved);
        if (i % 4 == 3) mkdir(moved, 0755);
    }
    return context;
}

static void *end_now(void *context) {
    char *argv[] = {"exec", "exit", ".", NULL};
    pause_ms(4);
    if (strcmp(args[0], "killed") == 0) kill(getpid(), SIGKILL);
    if (strcmp(args[0], "exec") == 0) execv(self, argv);
    _exit(3);
    return context;
}

/* Ends while all its threads are in the middle of something, the first one as well. */
static int ends_busy(void) {
    pthread_t thread;
    pthread_create(&thread, NULL, end_now, NULL);
    for (long i = 1; i < 8; i++) pthread_create(&thread, NULL, change_files, (void *)i);
    change_files(NULL);
    return 1;
}

static void *exec_now(void *context) {
    char *argv[] = {"from thread", "exit", ".", NULL};
    (void)context;
    check(touch("before"), "touch");
    execv(self, argv);
    return NULL;
}

static void *wait_forever(void *context) {
    for (;;) pause();
    return context;
}

static int exec_thread(void) {
    pthread_t thread;
    for (int i = 0; i < 8; i++) pthread_create(&thread, NULL, wait_forever, NULL);
    pthread_create(&thread, NULL, exec_now, NULL);
    pthread_exit(NULL); /* the first thread is already gone */
}

static void *late(void *context) {
    pause_ms(50);
    check(touch("late"), "touch");
    exit(4);
    return context;
}

static int first_thread_ends(void) {
    pthread_t thread;
    pthread_create(&thread, NULL, late, NULL);
    pthread_exit(NULL);
}

static int many(void) {
    for (int round = 0; round < 10; round++) {
        for (int i = 0; i < 20; i++) {
            if (fork() == 0) {
                pthread_t a, b;
                pthread_create(&a, NULL, open_files, (void *)(long)(1000 + round * 40 + i * 2));
                pthread_create(&b, NULL, open_files, (void *)(long)(1001 + round * 40 + i * 2));
                if (i % 4 == 0) { /* ends while the threads are busy */
                    pause_ms(1);
                    if (i % 8 == 0) kill(getpid(), SIGKILL);
                    _exit(0);
                }
                pthread_join(a, NULL);
                pthread_join(b, NULL);
                _exit(0);
            }
        }
        while (wait(NULL) > 0) {
        }
    }
    return 0;
}

/* Goes on after the command has ended. */
static int leaves_behind(void) {
    if (fork() == 0) {
        close(0);
        close(1);
        close(2);
        pause_ms(1500);
        _exit(!touch("late"));
    }
    return 0;
}

static int untraced(void) {
    pid_t child = (pid_t)syscall(SYS_clone, CLONE_UNTRACED | SIGCHLD, 0, 0, 0, 0);
    if (child == 0) _exit(touch("escaped") ? 0 : 1);
    check(child > 0, "clone");
    return WEXITSTATUS(ended(child));
}

static int other_user(void) {
    char *argv[] = {"other", "files", args[0], NULL};
    check(chown(args[0], 65534, 65534) == 0, "chown");
    check(setresgid(65534, 65534, 65534) == 0 && setresuid(65534, 65534, 65534) == 0, "setresuid");
    execv(self, argv);
    return 1;
}

/* Which rights it has got from its file: 1 of a user, 2 of a group, 4 for raw sockets. */
static int rights(void) {
    struct __user_cap_header_struct header = {_LINUX_CAPABILITY_VERSION_3, 0};
    struct __user_cap_data_struct data[2] = {{0, 0, 0}, {0, 0, 0}};
    check(syscall(SYS_capget, &header, data) == 0, "capget");
    if (geteuid() != getuid()) return 1;
    if (getegid() != getgid()) return 2;
    return data[0].effective & 1u << CAP_NET_RAW ? 4 : 0;
}

/* execs what it is told to */
static int runs(void) {
    if (fork() == 0) {
        execv(args[0], args + 1);
        _exit(98);
    }
    int status;
    wait(&status);
    return WIFSIGNALED(status) ? 97 : WEXITSTATUS(status);
}

/* ---- Special ---- */

static int traces(void) {
    pid_t child = fork();
    if (child == 0) {
        long result = syscall(SYS_ptrace, PTRACE_TRACEME, 0, 0, 0);
        _exit(result == 0 ? 0 : errno);
    }
    int status = ended(child);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

/*
 * Lets somebody else decide about its calls. They are made without a tracer hearing of
 * it. This goes on in every program that it starts.
 */
static int listener(void) {
    struct sock_filter code[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_mkdirat, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, 0x7fc00000 /* SECCOMP_RET_USER_NOTIF */),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    struct sock_fprog program = {sizeof code / sizeof *code, code};
    struct seccomp_notif call;
    char *argv[] = {"later", "exit", ".", NULL};
    prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
    /* Without a listener nothing is hidden. */
    code[1].k = ~0u;
    check(syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, &program) == 0, "seccomp");
    check(touch("before"), "touch");
    code[1].k = SYS_mkdirat;
    int fd = (int)syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER,
                          8 /* SECCOMP_FILTER_FLAG_NEW_LISTENER */, &program);
    if (fd < 0) return 77;
    pid_t child = fork();
    if (child == 0) {
        check(syscall(SYS_mkdirat, AT_FDCWD, "hidden", 0755) == 0 && touch("child"), "mkdirat");
        execv(self, argv);
        _exit(1);
    }
    memset(&call, 0, sizeof call);
    check(ioctl(fd, SECCOMP_IOCTL_NOTIF_RECV, &call) == 0, "receive");
    struct seccomp_notif_resp answer = {.id = call.id, .flags = 1 /* CONTINUE */};
    if (ioctl(fd, SECCOMP_IOCTL_NOTIF_SEND, &answer) != 0) return 77; /* before Linux 5.5 */
    ended(child);
    return 0;
}

/* Opens a file without a system call for it. The first request only does nothing. */
static int ring(void) {
    struct io_uring_params p;
    memset(&p, 0, sizeof p);
    if (args[0]) p.flags = IORING_SETUP_SQPOLL; /* then there are no calls at all */
    int fd = (int)syscall(SYS_io_uring_setup, 4, &p);
    if (fd < 0) return 77;
    if (args[0]) return 0;
    char *queue = mmap(NULL, p.sq_off.array + p.sq_entries * sizeof(unsigned),
                       PROT_READ | PROT_WRITE, MAP_SHARED, fd, IORING_OFF_SQ_RING);
    struct io_uring_sqe *requests = mmap(NULL, p.sq_entries * sizeof *requests,
                                         PROT_READ | PROT_WRITE, MAP_SHARED, fd, IORING_OFF_SQES);
    check(queue != MAP_FAILED && requests != MAP_FAILED, "mmap");
    memset(requests, 0, 2 * sizeof *requests);
    requests[0].opcode = IORING_OP_NOP;
    requests[1].opcode = IORING_OP_OPENAT;
    requests[1].fd = AT_FDCWD;
    requests[1].addr = (unsigned long)"by ring";
    requests[1].len = 0644;
    requests[1].open_flags = O_CREAT | O_WRONLY;
    for (unsigned i = 0; i < 2; i++) {
        ((unsigned *)(void *)(queue + p.sq_off.array))[i] = i;
        __atomic_store_n((unsigned *)(void *)(queue + p.sq_off.tail), i + 1, __ATOMIC_RELEASE);
        /* Waits until as many are done as were made, the first one stays in the list. */
        check(syscall(SYS_io_uring_enter, fd, 1, i + 1, IORING_ENTER_GETEVENTS, NULL, 0) == 1,
              "io_uring_enter");
        check(touch(i == 0 ? "after nothing" : "after open"), "touch");
    }
    return access("by ring", F_OK) != 0;
}

static volatile sig_atomic_t counts[65];

static void count(int signal) {
    counts[signal]++;
}

/* Counts the signals it gets until SIGTERM or SIGINT. */
static int signals(void) {
    static const int list[] = {SIGINT, SIGTERM, SIGCONT, SIGUSR1, SIGTSTP};
    struct sigaction action = {.sa_handler = count, .sa_flags = SA_RESTART};
    int handled = args[0] ? 5 : 4; /* the last one only if asked to */
    for (int i = 0; i < handled; i++) sigaction(list[i], &action, NULL);
    check(touch("ready"), "touch");
    for (int i = 0; i < 1000 && !counts[SIGINT] && !counts[SIGTERM]; i++) pause_ms(10);
    pause_ms(200); /* for one too many */
    printf("INT %d TERM %d CONT %d USR1 %d TSTP %d\n", counts[SIGINT], counts[SIGTERM],
           counts[SIGCONT], counts[SIGUSR1], counts[SIGTSTP]);
    return 0;
}

/* Takes a signal without ever being interrupted by it, and looks for a second one. */
static int waits(void) {
    const struct timespec moment = {0, 200000000};
    sigset_t set;
    int signal, n = 1;
    sigemptyset(&set);
    sigaddset(&set, SIGTERM);
    sigprocmask(SIG_BLOCK, &set, NULL);
    check(touch("ready"), "touch");
    check(sigwait(&set, &signal) == 0, "sigwait");
    pause_ms(5);
    while (sigtimedwait(&set, NULL, &moment) > 0) n++;
    printf("TERM %d\n", n);
    return 0;
}

/* A child sends every signal to the whole group, except those nobody can block. */
static int group_signals(void) {
    const struct timespec now = {0, 0};
    unsigned long long all = ~0ULL; /* the C library would leave two out */
    int got[65] = {0}, signal, wrong = 0;
    syscall(SYS_rt_sigprocmask, SIG_SETMASK, &all, NULL, sizeof all);
    pid_t child = fork();
    if (child == 0) {
        for (signal = 1; signal <= 64; signal++) {
            if (signal == SIGKILL || signal == SIGSTOP || signal == SIGTSTP || signal == SIGTTIN ||
                signal == SIGTTOU || signal == SIGCHLD) {
                continue;
            }
            syscall(SYS_kill, 0, signal);
        }
        _exit(0);
    }
    pause_ms(200);
    while ((signal = (int)syscall(SYS_rt_sigtimedwait, &all, NULL, &now, sizeof all)) > 0) {
        got[signal]++;
    }
    for (signal = 1; signal <= 64; signal++) {
        if (signal == SIGCHLD || got[signal] == 1) continue;
        wrong += got[signal] > 1;
        printf("%d x%d\n", signal, got[signal]);
    }
    return wrong ? 1 : 5;
}

/* Starts a program with more arguments than Runtell has room for. */
static int many_arguments(void) {
    static char argument[1000];
    static char *argv[400] = {"many", "exit", "."};
    memset(argument, 'x', sizeof argument - 1);
    for (int i = 3; i < 399; i++) argv[i] = argument;
    check(touch("ready"), "touch");
    while (access("go", F_OK) != 0) pause_ms(5);
    pid_t child = fork();
    if (child == 0) {
        execv(self, argv);
        _exit(1);
    }
    check(WEXITSTATUS(ended(child)) == 3, "child");
    check(touch("after"), "touch");
    return 3;
}

/* Stops itself once. */
static int suspends(void) {
    check(touch("ready"), "touch");
    raise(SIGSTOP);
    return !touch("continued");
}

static int slow(void) {
    check(touch("ready"), "touch");
    for (int i = 0; i < 20; i++) {
        pause_ms(20);
        check(touch("working"), "touch");
    }
    return !touch("done");
}

static const struct {
    const char *name;
    int (*play)(void);
} scenes[] = {
    {"files", files},
    {"descriptors", descriptors},
    {"existed", existed},
    {"every-call", every_call},
    {"no-files", no_files},
    {"own-view", own_view},
    {"addresses", addresses},
    {"deep", deep},
    {"own-root", own_root},
    {"denied", denied},
#ifndef STATIC
    {"library", library},
#endif
    {"interrupted", interrupted},
    {"no-descriptors", no_descriptors},
    {"forks", forks},
    {"ignores-children", ignores_children},
    {"executes", executes},
    {"exit", exits},
    {"killed", killed},
    {"crashes", crashes},
    {"threads", threads},
    {"ends-busy", ends_busy},
    {"exec-thread", exec_thread},
    {"first-thread-ends", first_thread_ends},
    {"many", many},
    {"leaves-behind", leaves_behind},
    {"untraced", untraced},
    {"other-user", other_user},
    {"rights", rights},
    {"runs", runs},
    {"traces", traces},
    {"listener", listener},
    {"ring", ring},
    {"signals", signals},
    {"waits", waits},
    {"group-signals", group_signals},
    {"many-arguments", many_arguments},
    {"suspends", suspends},
    {"slow", slow},
};

int main(int argc, char **argv) {
    if (argc < 3 || chdir(argv[2]) != 0) return 98;
    args = argv + 3;
    ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
    if (n > 0) self[n] = '\0';
    for (size_t i = 0; i < sizeof scenes / sizeof *scenes; i++) {
        if (strcmp(argv[1], scenes[i].name) == 0) return scenes[i].play();
    }
    return 98;
}
