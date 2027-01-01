#include "remote.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <linux/ptrace.h>
#include <sys/fsuid.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/xattr.h>
#include <unistd.h>

#ifndef SYS_openat2
#define SYS_openat2 437
#endif

/* The smallest page. A read must not fail because of what follows the string. */
#define PAGE 4096

#define TEXT_LIMIT (1u << 20)
/* Linux allows up to 6 MiB for arguments and environment together. */
#define ARGUMENT_LIMIT (6u << 20)

ssize_t rt_remote_some(pid_t tid, uint64_t address, void *to, size_t size) {
    size_t in_page = PAGE - (size_t)(address % PAGE);
    if (size > in_page) size = in_page;
    struct iovec local = {to, size};
    struct iovec remote = {(void *)(uintptr_t)address, size};
    ssize_t n = process_vm_readv(tid, &local, 1, &remote, 1, 0);
    if (n >= 0 || errno == EFAULT || errno == ESRCH) return n;

    /* A program of another user. This way is slow, but open to whoever traces it. */
    long word;
    size_t skip = (size_t)(address % sizeof word);
    if (syscall(SYS_ptrace, PTRACE_PEEKDATA, (long)tid, address - skip, &word) != 0) {
        if (errno == EIO) errno = EPERM;
        return -1;
    }
    if (size > sizeof word - skip) size = sizeof word - skip;
    memcpy(to, (char *)&word + skip, size);
    return (ssize_t)size;
}

bool rt_remote_read(pid_t tid, uint64_t address, void *to, size_t size) {
    char *p = to;
    while (size > 0) {
        ssize_t n = rt_remote_some(tid, address, p, size);
        if (n <= 0) return false;
        p += n;
        address += (uint64_t)n;
        size -= (size_t)n;
    }
    return true;
}

bool rt_remote_write(pid_t tid, uint64_t address, const void *from, size_t size) {
    struct iovec local = {(void *)(uintptr_t)from, size};
    struct iovec remote = {(void *)(uintptr_t)address, size};
    return process_vm_writev(tid, &local, 1, &remote, 1, 0) == (ssize_t)size;
}

bool rt_remote_path(pid_t tid, uint64_t address, char *to) {
    size_t size = 0;
    while (size < PATH_MAX - 1) {
        ssize_t n = rt_remote_some(tid, address + size, to + size, PATH_MAX - 1 - size);
        if (n <= 0) return false;
        if (memchr(to + size, '\0', (size_t)n)) return true;
        size += (size_t)n;
    }
    to[size] = '\0';
    return true;
}

/*
 * The system marks files that no longer have a name, but a real name can look the
 * same.
 */
static void remove_mark(const char *link, char *path, size_t length) {
    static const char mark[] = " (deleted)";
    size_t mark_length = sizeof mark - 1;
    if (length <= mark_length || strcmp(path + length - mark_length, mark) != 0) return;
    struct stat file, named;
    if (stat(link, &file) == 0 && lstat(path, &named) == 0 && file.st_dev == named.st_dev &&
        file.st_ino == named.st_ino) {
        return;
    }
    path[length - mark_length] = '\0';
}

/*
 * In a container even root may not look at processes of other users, but it may act
 * as one of them. Called after a failure; true if it is worth trying again.
 */
static bool act_as_owner(pid_t tid) {
    char name[32];
    struct stat st;
    if (errno != EACCES || geteuid() != 0) return false;
    snprintf(name, sizeof name, "/proc/%d", (int)tid);
    if (stat(name, &st) != 0) return false;
    setfsgid(st.st_gid);
    setfsuid(st.st_uid);
    return true;
}

static void act_as_myself(void) {
    int error = errno;
    setfsuid(geteuid());
    setfsgid(getegid());
    errno = error;
}

static bool read_link(const char *link, char *to) {
    ssize_t n = readlink(link, to, RT_LINK_SIZE - 1);
    if (n <= 0) return false;
    to[n] = '\0';
    if (to[0] != '/') { /* "socket:[1]" */
        errno = EINVAL;
        return false;
    }
    remove_mark(link, to, (size_t)n);
    return true;
}

bool rt_remote_link(pid_t tid, const char *name, char *to) {
    char link[64];
    snprintf(link, sizeof link, "/proc/%d/%s", (int)tid, name);
    bool ok = read_link(link, to);
    if (!ok && act_as_owner(tid)) {
        ok = read_link(link, to);
        act_as_myself();
    }
    return ok;
}

char *rt_remote_text(pid_t pid, const char *name, size_t *size) {
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/%s", (int)pid, name);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0 && act_as_owner(pid)) {
        fd = open(path, O_RDONLY | O_CLOEXEC);
        act_as_myself();
    }
    if (fd < 0) return NULL;
    const bool arguments = strcmp(name, "cmdline") == 0;
    /* One extra byte distinguishes an exact fit from a cut. */
    const size_t limit = arguments ? ARGUMENT_LIMIT + 1 : TEXT_LIMIT;
    char *text = NULL;
    size_t used = 0, capacity = 0;
    bool complete = false;
    for (;;) {
        if (used == capacity) {
            if (capacity == limit) break;
            capacity = capacity ? capacity * 4 : 4096;
            if (capacity > limit) capacity = limit;
            char *bigger = realloc(text, capacity + 1);
            if (!bigger) break;
            text = bigger;
        }
        ssize_t n = read(fd, text + used, capacity - used);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            complete = n == 0;
            break;
        }
        used += (size_t)n;
    }
    close(fd);
    /* A partial argument can lose the context needed to mask a secret. */
    if ((arguments && !complete) || (!arguments && !used)) {
        free(text);
        return NULL;
    }
    text[used] = '\0';
    *size = used && text[used - 1] ? used + 1 : used;
    return text;
}

bool rt_remote_stat(pid_t tid, const char *name, struct stat *st) {
    char link[64];
    snprintf(link, sizeof link, "/proc/%d/%s", (int)tid, name);
    bool ok = stat(link, st) == 0;
    if (!ok && act_as_owner(tid)) {
        ok = stat(link, st) == 0;
        act_as_myself();
    }
    return ok;
}

bool rt_remote_attribute(pid_t tid, const char *name, const char *attribute, char *to,
                         size_t size) {
    char link[64];
    snprintf(link, sizeof link, "/proc/%d/%s", (int)tid, name);
    ssize_t n = getxattr(link, attribute, to, size - 1);
    if (n < 0 && act_as_owner(tid)) {
        n = getxattr(link, attribute, to, size - 1);
        act_as_myself();
    }
    to[n > 0 ? n : 0] = '\0';
    return n > 0;
}

#define NO_LINKS 0x04 /* RESOLVE_NO_SYMLINKS */
#define IN_ROOT 0x10  /* RESOLVE_IN_ROOT */

/* Never follows a link: fails with ELOOP if it had to. */
static int step(int at, const char *name, bool follow, uint64_t resolve) {
    struct stat st;
    if (resolve == IN_ROOT && strcmp(name, "..") == 0) {
        errno = EXDEV; /* at the root directory it would lead nowhere */
        return -1;
    }
    int next = openat(at, name, O_PATH | O_NOFOLLOW | O_CLOEXEC);
    if (next < 0 || !follow || fstat(next, &st) != 0 || !S_ISLNK(st.st_mode)) return next;
    close(next);
    errno = ELOOP;
    return -1;
}

/* Like openat2 with `resolve`, but gives up where `step` does. */
static int walk(int dir, const char *path, int flags, uint64_t resolve) {
    char name[NAME_MAX + 2]; /* if one is too long, the system says so */
    int at = fcntl(dir, F_DUPFD_CLOEXEC, 0);
    path += strspn(path, "/");
    while (at >= 0 && *path) {
        size_t n = strcspn(path, "/");
        snprintf(name, sizeof name, "%.*s", (int)n, path);
        path += n;
        path += strspn(path, "/");
        int next = step(at, name, *path || !(flags & O_NOFOLLOW), resolve);
        int error = errno;
        close(at);
        errno = error;
        at = next;
    }
    return at;
}

/* Opens it without effect, as a program with another view of the files would find it. */
static int open_path(int dir, const char *path, int flags, uint64_t resolve) {
    struct {
        uint64_t flags, mode, resolve;
    } how = {(uint64_t)(O_PATH | O_CLOEXEC | flags), 0, resolve};
    int fd = (int)syscall(SYS_openat2, dir, path, &how, sizeof how);
    if (fd >= 0 || errno != ENOSYS) return fd;
    /* Before Linux 5.6. */
    return resolve ? walk(dir, path, flags, resolve) : openat(dir, path, O_PATH | O_CLOEXEC | flags);
}

/* What is at the end of the path, not following a last link. */
static bool identify(int dir, const char *path, uint64_t resolve, struct stat *st) {
    if (!path[0]) return fstat(dir, st) == 0;
    int fd = open_path(dir, path, O_NOFOLLOW, resolve);
    if (fd < 0) return false;
    bool ok = fstat(fd, st) == 0;
    close(fd);
    return ok;
}

static int open_link(pid_t tid, const char *name) {
    char link[64];
    snprintf(link, sizeof link, "/proc/%d/%s", (int)tid, name);
    int fd = open(link, O_PATH | O_CLOEXEC);
    if (fd < 0 && act_as_owner(tid)) {
        fd = open(link, O_PATH | O_CLOEXEC);
        act_as_myself();
    }
    return fd;
}

bool rt_remote_same_file(pid_t tid, const char *name, const char *base, const char *path) {
    int there = open_link(tid, name);
    int here = open(base, O_PATH | O_CLOEXEC);
    /* Links to absolute paths must not lead out of its root. */
    uint64_t resolve = strcmp(name, "root") == 0 ? IN_ROOT : 0;
    while (*path == '/') path++;
    char *rest = strdup(path);
    bool same = false;
    while (there >= 0 && here >= 0 && rest) {
        struct stat a, b;
        bool found_there = identify(there, rest, resolve, &a);
        if (!found_there && (errno == ELOOP || errno == EXDEV)) break; /* nobody knows */
        bool found_here = identify(here, rest, resolve, &b);
        if (found_there || found_here) {
            same = found_there && found_here && a.st_dev == b.st_dev && a.st_ino == b.st_ino;
            break;
        }
        /* It exists for neither of us. Would it be created in the same directory? */
        char *slash = strrchr(rest, '/');
        rest[slash ? slash - rest : 0] = '\0';
    }
    free(rest);
    if (there >= 0) close(there);
    if (here >= 0) close(here);
    return same;
}

bool rt_remote_can_load(pid_t tid, const char *path) {
    struct stat a, b;
    struct statvfs fs;
    int root = open_link(tid, "root");
    int there = root < 0 ? -1 : open_path(root, path, 0, IN_ROOT);
    bool ok = there >= 0 && stat(path, &a) == 0 && fstat(there, &b) == 0 &&
              a.st_dev == b.st_dev && a.st_ino == b.st_ino && fstatvfs(there, &fs) == 0 &&
              !(fs.f_flag & ST_NOEXEC);
    if (there >= 0) close(there);
    if (root >= 0) close(root);
    return ok;
}

/* Like identify, but from the link `name` on. With `resolve` 0 one call is enough. */
static bool look(pid_t tid, const char *name, const char *path, uint64_t resolve,
                 struct stat *st) {
    char full[RT_LINK_SIZE];
    if (resolve) {
        int start = open_link(tid, name);
        if (start < 0) return false;
        bool found = identify(start, path + strspn(path, "/"), resolve, st);
        int error = errno;
        close(start);
        errno = error;
        return found;
    }
    if (path[0] != '/') {
        snprintf(full, sizeof full, "/proc/%d/%s/%s", (int)tid, name, path);
        path = full;
    }
    bool found = lstat(path, st) == 0;
    if (!found && act_as_owner(tid)) {
        found = lstat(path, st) == 0;
        act_as_myself();
    }
    return found;
}

/*
 * Some paths lead every process to its own files, /dev/fd/3 for instance. They all go
 * through /proc, where a program cannot create anything.
 */
static bool is_in_proc(const struct stat *st) {
    static struct stat proc;
    if (!proc.st_ino) stat("/proc", &proc);
    return st->st_dev == proc.st_dev;
}

rt_existed rt_remote_existed(pid_t tid, const char *name, const char *path, bool own_view,
                             bool below) {
    char parent[PATH_MAX + 1];
    struct stat st;
    /*
     * A link to an absolute path must be followed from its root and not from ours. Where
     * that cannot be done we do not follow any.
     */
    uint64_t resolve = 0;
    if (below || (own_view && strcmp(name, "root") == 0)) resolve = IN_ROOT;
    else if (own_view) resolve = NO_LINKS;
    if (look(tid, name, path, resolve, &st)) return RT_EXISTED_YES;
    if (errno != ENOENT) return RT_EXISTED_UNKNOWN;

    const char *slash = strrchr(path, '/');
    int length = slash ? (int)(slash + 1 - path) : 0;
    snprintf(parent, sizeof parent, "%.*s.", length, path);
    if (!look(tid, name, parent, resolve, &st) || is_in_proc(&st)) return RT_EXISTED_UNKNOWN;
    return RT_EXISTED_NO;
}

bool rt_remote_is_directory(pid_t tid, int fd) {
    char name[24];
    struct stat st;
    snprintf(name, sizeof name, "fd/%d", fd);
    return rt_remote_stat(tid, name, &st) && S_ISDIR(st.st_mode);
}

/*
 * Requests without a path or an address, by the names the system gives them. Anything
 * new counts as interesting.
 */
static bool is_harmless(const char *name, size_t length) {
    static const char *const list[] = {
        "NOP", "READ", "READV", "READ_FIXED", "READV_FIXED", "READ_MULTISHOT", "WRITE", "WRITEV",
        "WRITE_FIXED", "WRITEV_FIXED", "FSYNC", "SYNC_FILE_RANGE", "FALLOCATE", "FTRUNCATE",
        "FADVISE", "MADVISE", "CLOSE", "SPLICE", "TEE", "PIPE", "POLL_ADD", "POLL_REMOVE",
        "EPOLL", "EPOLL_WAIT", "TIMEOUT", "TIMEOUT_REMOVE", "LINK_TIMEOUT", "ASYNC_CANCEL",
        "PROVIDE_BUFFERS", "REMOVE_BUFFERS", "FILES_UPDATE", "FIXED_FD_INSTALL", "MSG_RING",
        "ACCEPT", "SEND", "RECV", "RECVMSG", "SHUTDOWN", "FUTEX_WAIT", "FUTEX_WAKE",
        "FUTEX_WAITV", "WAITID"};
    for (size_t i = 0; i < sizeof list / sizeof *list; i++) {
        if (strlen(list[i]) == length && memcmp(list[i], name, length) == 0) return true;
    }
    return false;
}

/* The system lists the waiting requests: "    0: opcode:EPOLL, fd:7, ..." */
bool rt_remote_ring_is_harmless(pid_t tid, int fd) {
    static const char start[] = "opcode:";
    char name[48], line[512];
    bool listed = false, harmless = true;
    snprintf(name, sizeof name, "/proc/%d/fdinfo/%d", (int)tid, fd);
    FILE *f = fopen(name, "re");
    if (!f) return false;
    while (harmless && fgets(line, sizeof line, f)) {
        const char *request = strstr(line, start);
        if (strncmp(line, "SQEs:", 5) == 0) listed = true;
        if (!request) continue;
        request += sizeof start - 1;
        harmless = is_harmless(request, strcspn(request, ","));
    }
    fclose(f);
    return listed && harmless;
}

static pid_t find_number(const char *text, const char *field) {
    const char *p = strstr(text, field);
    return p ? (pid_t)strtol(p + strlen(field), NULL, 10) : 0;
}

bool rt_remote_family(pid_t tid, rt_family *family) {
    char name[32], text[1024];
    snprintf(name, sizeof name, "/proc/%d/status", (int)tid);
    int fd = open(name, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    ssize_t n = read(fd, text, sizeof text - 1);
    int error = errno;
    close(fd);
    text[n > 0 ? n : 0] = '\0';
    /* The program chooses its own name in the first line, but not a line break. */
    family->process = find_number(text, "\nTgid:");
    family->parent = find_number(text, "\nPPid:");
    family->tracer = find_number(text, "\nTracerPid:");
    errno = n < 0 ? error : ESRCH;
    return family->process > 0;
}
