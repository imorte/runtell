#include "platform.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pwd.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

const char *rt_os_name(void) {
#ifdef __APPLE__
    return "macos";
#else
    return "linux";
#endif
}

const char *rt_arch_name(void) {
#if defined(__aarch64__)
    return "arm64";
#elif defined(__x86_64__)
    return "x86_64";
#else
    return "other";
#endif
}

char **rt_take_arguments(int argc, char **argv) {
    static char **copy; /* until the end */
    copy = calloc((size_t)argc + 1, sizeof *copy);
    bool complete = copy != NULL;
    for (int i = 0; complete && i < argc; i++) {
        copy[i] = strdup(argv[i]);
        complete = copy[i] != NULL;
    }
    if (!complete) return argv; /* it works without, too */
    for (int i = 1; i < argc; i++) memset(argv[i], 0, strlen(argv[i]));
    return copy;
}

/* ---- Directories ---- */

char *rt_current_directory(void) {
    return realpath(".", NULL);
}

static void add_place(rt_paths *paths, rt_place place, const char *directory) {
    if (!directory || !directory[0]) return;
    rt_paths_add(paths, place, directory);
    char *real = realpath(directory, NULL);
    if (real && strcmp(real, directory) != 0) rt_paths_add(paths, place, real);
    free(real);
}

/* The shell's name for the current directory differs if there are symlinks in it. */
static const char *logical_directory(void) {
    struct stat here, there;
    const char *pwd = getenv("PWD");
    if (!pwd || pwd[0] != '/' || stat(".", &here) != 0 || stat(pwd, &there) != 0) return NULL;
    return here.st_dev == there.st_dev && here.st_ino == there.st_ino ? pwd : NULL;
}

void rt_find_places(rt_paths *paths) {
#ifdef __APPLE__
    paths->style = RT_PATHS_MACOS;
#else
    paths->style = RT_PATHS_LINUX;
#endif
    const char *home = getenv("HOME");
    if (!home || !home[0]) {
        const struct passwd *user = getpwuid(getuid());
        home = user ? user->pw_dir : NULL;
    }
    add_place(paths, RT_PLACE_PROJECT, ".");
    add_place(paths, RT_PLACE_PROJECT, logical_directory());
    add_place(paths, RT_PLACE_HOME, home);
    /* One directory only: two files must not get the same name in the record. */
    const char *temporary = getenv("TMPDIR");
    add_place(paths, RT_PLACE_TMP, temporary && temporary[0] == '/' ? temporary : "/tmp");
}

static char *program_path(void) {
#ifdef __APPLE__
    char path[PATH_MAX];
    uint32_t size = sizeof path;
    if (_NSGetExecutablePath(path, &size) != 0) return NULL;
    return realpath(path, NULL);
#else
    return realpath("/proc/self/exe", NULL);
#endif
}

char *rt_library_directory(void) {
    static const char library[] = "/lib/runtell";
    char *program = program_path();
    if (!program) return NULL;
    for (int i = 0; i < 2; i++) { /* the program, then bin */
        char *slash = strrchr(program, '/');
        if (slash) *slash = '\0';
    }
    char *directory = malloc(strlen(program) + sizeof library);
    if (directory) {
        strcpy(directory, program);
        strcat(directory, library);
    }
    free(program);
    return directory;
}

/* ---- Session directory and signals ---- */

static const char session_prefix[] = "runtell-";
static const char lock_name[] = "runtell.lock";
static const char files_name[] = "session";
static const char lock_text[] = "This directory belongs to a Runtell that is running.\n";

/*
 * The directory of this run, its parent and its name there. Files are deleted only through
 * descriptors: behind a path there could be something else by then. A signal handler can
 * use them, too, while `has_session` is set.
 */
static int session_directory = -1;
static int session_parent = -1;
static char session_name[sizeof session_prefix + 6];
static volatile sig_atomic_t has_session;

/*
 * Ctrl+C, Ctrl+\ and closing the terminal reach the command as well, so we only wait for
 * it to end.
 */
static void on_terminal_signal(int number) {
    (void)number;
}

/*
 * `kill` reaches only us. Observers pass it on to the command while it runs; this is for
 * the moments when they do not. Little is allowed in a signal handler, but starting rm is.
 */
static void on_terminate(int number) {
    if (has_session) {
        pid_t child = fork();
        if (child == 0) {
            if (fchdir(session_directory) != 0) _exit(127);
            execl("/bin/rm", "rm", "-rf", "--", files_name, lock_name, (char *)NULL);
            _exit(127);
        }
        if (child > 0) waitpid(child, NULL, 0);
        unlinkat(session_parent, session_name, AT_REMOVEDIR);
    }
    signal(number, SIG_DFL);
    raise(number);
}

static void catch_signal(int number, void (*handler)(int)) {
    struct sigaction old, action;
    /* Under nohup and the like the command must go on ignoring the signal. */
    if (sigaction(number, NULL, &old) != 0 || old.sa_handler == SIG_IGN) return;
    memset(&action, 0, sizeof action);
    action.sa_handler = handler;
    action.sa_flags = SA_RESTART;
    sigemptyset(&action.sa_mask);
    sigaction(number, &action, NULL);
}

void rt_hold_signals(void) {
    catch_signal(SIGINT, on_terminal_signal);
    catch_signal(SIGQUIT, on_terminal_signal);
    catch_signal(SIGHUP, on_terminal_signal);
    catch_signal(SIGTERM, on_terminate);
}

/*
 * Creates the lock under another name and gives it its own only once it is locked. So
 * whoever finds a lock that is free knows that its Runtell is gone.
 */
static int make_lock(int directory) {
    static const char draft[] = "runtell.lock.new";
    int fd = openat(directory, draft, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    if (flock(fd, LOCK_EX | LOCK_NB) == 0 &&
        write(fd, lock_text, strlen(lock_text)) == (ssize_t)strlen(lock_text) &&
        renameat(directory, draft, directory, lock_name) == 0) {
        return fd;
    }
    /* Without a lock the directory is never taken for a left one. */
    unlinkat(directory, draft, 0);
    close(fd);
    return -1;
}

/* Can only we and those who can do anything change what is in this directory? */
static bool is_safe(const struct stat *info, uid_t owner_of_all) {
    if (!S_ISDIR(info->st_mode)) return false;
    bool trusted = info->st_uid == geteuid() || info->st_uid == 0 || info->st_uid == owner_of_all;
    if (!trusted) return false;
    if (info->st_mode & S_ISVTX) return true; /* like /tmp: only the owner can delete a file */
    /* A group with the number of its user has no other members. */
    return !(info->st_mode & S_IWOTH) &&
           (!(info->st_mode & S_IWGRP) || info->st_gid == info->st_uid);
}

/*
 * Opens a directory for our files. After `su` or `sudo -E` TMPDIR can still be the one of
 * somebody else, who could put links in the place of what we create or delete there. The
 * same goes for every directory above it, so this starts at the top: what is in a safe
 * directory stays what it is. `path` has no links in it.
 */
static int open_parent(const char *path) {
    char part[PATH_MAX];
    struct stat info;
    if (strlen(path) >= sizeof part || lstat("/", &info) != 0) return -1;
    uid_t owner_of_all = info.st_uid; /* not 0 in some containers */
    for (size_t n = 0;; n++) {
        if (path[n] == '/' || !path[n]) {
            part[n] = '\0';
            if (lstat(n ? part : "/", &info) != 0) return -1;
            if (!is_safe(&info, owner_of_all)) {
                errno = EPERM;
                return -1;
            }
        }
        if (!path[n]) break;
        part[n] = path[n];
    }
    return open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
}

/* ---- What killed runs have left ---- */

/* A budget for all of it, so that a slow disk or a crowded directory delays nobody. */
#define CLEANING_MS 50

static bool time_is_up(const struct timespec *start) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return true;
    return (now.tv_sec - start->tv_sec) * 1000 + (now.tv_nsec - start->tv_nsec) / 1000000 >
           CLEANING_MS;
}

/* Deeper directories are not what an observer makes. */
#define MAX_LEVELS 64

/* Follows no links. Returns false if something is left. `start` is NULL if there is time. */
static bool remove_at(int parent, const char *name, int levels, const struct timespec *start) {
    struct stat info;
    if (fstatat(parent, name, &info, AT_SYMLINK_NOFOLLOW) != 0) return errno == ENOENT;
    if (!S_ISDIR(info.st_mode)) return unlinkat(parent, name, 0) == 0 || errno == ENOENT;
    int fd = levels ? openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC) : -1;
    DIR *d = fd >= 0 ? fdopendir(fd) : NULL;
    if (!d) {
        if (fd >= 0) close(fd);
        return false;
    }
    bool in_time = true;
    struct dirent *entry;
    while (in_time && (entry = readdir(d))) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;
        in_time = !start || !time_is_up(start);
        if (in_time) remove_at(dirfd(d), entry->d_name, levels - 1, start);
    }
    closedir(d);
    return in_time && unlinkat(parent, name, AT_REMOVEDIR) == 0;
}

static bool is_session_name(const char *name) {
    size_t n = strlen(session_prefix);
    if (strncmp(name, session_prefix, n) != 0 || strlen(name + n) != 6) return false;
    for (name += n; *name; name++) {
        bool letter = (*name >= 'a' && *name <= 'z') || (*name >= 'A' && *name <= 'Z');
        if (!letter && !(*name >= '0' && *name <= '9')) return false;
    }
    return true;
}

/* Is this our own private lock file, and nobody holds it? Then we hold it now. */
static bool take_lock(int directory, int lock) {
    char text[sizeof lock_text];
    struct stat file, named;
    if (fstat(lock, &file) != 0 || !S_ISREG(file.st_mode) || file.st_uid != geteuid()) return false;
    if (read(lock, text, sizeof text) != (ssize_t)strlen(lock_text) ||
        memcmp(text, lock_text, strlen(lock_text)) != 0) {
        return false;
    }
    if (flock(lock, LOCK_EX | LOCK_NB) != 0) return false;
    /* Another one may have deleted it all while we were waiting for our turn. */
    return fstatat(directory, lock_name, &named, AT_SYMLINK_NOFOLLOW) == 0 &&
           named.st_dev == file.st_dev && named.st_ino == file.st_ino;
}

static void remove_if_left(int temporary, const char *name, const struct timespec *start) {
    struct stat info;
    int directory = openat(temporary, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (directory < 0) return;
    int lock = -1;
    if (fstat(directory, &info) == 0 && info.st_uid == geteuid() && (info.st_mode & 0777) == 0700) {
        lock = openat(directory, lock_name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    }
    /* The lock goes last: if we do not get that far, the next run can go on. */
    if (lock >= 0 && take_lock(directory, lock) &&
        remove_at(directory, files_name, MAX_LEVELS, start) &&
        unlinkat(directory, lock_name, 0) == 0) {
        unlinkat(temporary, name, AT_REMOVEDIR);
    }
    if (lock >= 0) close(lock);
    close(directory);
}

static void remove_left_sessions(int parent) {
    struct timespec start;
    int error = errno;
    int fd = openat(parent, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    DIR *d = fd >= 0 && clock_gettime(CLOCK_MONOTONIC, &start) == 0 ? fdopendir(fd) : NULL;
    struct dirent *entry;
    if (!d && fd >= 0) close(fd);
    while (d && !time_is_up(&start) && (entry = readdir(d))) {
        if (is_session_name(entry->d_name)) remove_if_left(dirfd(d), entry->d_name, &start);
    }
    if (d) closedir(d);
    errno = error;
}

/* ---- The session of this run ---- */

/* Returns `a/b`, or NULL. */
static char *join(const char *a, const char *b) {
    char *both = malloc(strlen(a) + strlen(b) + 2);
    if (!both) return NULL;
    strcpy(both, a);
    if (strcmp(a, "/") != 0) strcat(both, "/");
    return strcat(both, b);
}

static void close_session(void) {
    if (session_directory >= 0) close(session_directory);
    if (session_parent >= 0) close(session_parent);
    session_directory = session_parent = -1;
}

/* Makes a directory with a new name in `parent`, the path of `session_parent`. */
static bool make_directories(rt_session *session, const char *parent) {
    char pattern[] = "runtell-XXXXXX";
    session->path = join(parent, pattern);
    if (!session->path || !mkdtemp(session->path)) return false;
    strcpy(session_name, session->path + strlen(session->path) - strlen(pattern));
    session->directory = join(session->path, files_name);
    session_directory = openat(session_parent, session_name,
                               O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (session->directory && session_directory >= 0 &&
        mkdirat(session_directory, files_name, 0700) == 0) {
        return true;
    }
    int error = errno;
    unlinkat(session_parent, session_name, AT_REMOVEDIR);
    errno = error;
    return false;
}

static bool make_session(rt_session *session, const char *parent) {
    if (!parent || !parent[0]) return false;
    char *real = realpath(parent, NULL);
    session_parent = real ? open_parent(real) : -1;
    bool made = session_parent >= 0 && make_directories(session, real);
    int error = errno;
    free(real);
    if (made) {
        session->lock = make_lock(session_directory);
        remove_left_sessions(session_parent);
        return true;
    }
    close_session();
    free(session->directory);
    free(session->path);
    session->directory = session->path = NULL;
    errno = error;
    return false;
}

rt_status rt_session_create(rt_session *session, rt_error *err) {
    if (make_session(session, getenv("TMPDIR")) || make_session(session, "/tmp")) {
        has_session = 1;
        return RT_OK;
    }
    if (errno == EPERM) {
        return rt_fail(err, RT_ERR_IO, 0,
                       "cannot make a temporary directory: others can change what is in /tmp, "
                       "set TMPDIR to a directory of your own");
    }
    return rt_fail(err, RT_ERR_IO, 0, "cannot make a temporary directory: %s", strerror(errno));
}

bool rt_session_remove(rt_session *session) {
    bool gone = false;
    /* More than once: what the command left running may still be adding files. */
    for (int i = 0; i < 5 && !gone; i++) {
        gone = remove_at(session_directory, files_name, MAX_LEVELS, NULL);
    }
    /* If something is left, the lock stays, so that the next run finds it. */
    if (gone) {
        unlinkat(session_directory, lock_name, 0);
        gone = unlinkat(session_parent, session_name, AT_REMOVEDIR) == 0;
    }
    has_session = 0;
    close_session();
    if (session->lock >= 0) close((int)session->lock);
    free(session->directory);
    free(session->path);
    memset(session, 0, sizeof *session);
    return gone;
}

/* ---- The record ---- */

static bool read_at(void *file, uint64_t at, void *buffer, size_t size) {
    char *to = buffer;
    while (size > 0) {
        ssize_t n = pread(*(const int *)file, to, size, (off_t)at);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        to += n;
        at += (uint64_t)n;
        size -= (size_t)n;
    }
    return true;
}

static bool is_ordinary(const struct stat *st) {
#ifdef SF_DATALESS
    if (st->st_flags & SF_DATALESS) return false; /* macOS would download it */
#endif
    return S_ISREG(st->st_mode);
}

bool rt_measure_file(const char *path, bool whole, uint64_t *size, char *hash) {
    struct stat st;
    /* Opening a pipe and closing it again would end the program that writes to it. */
    if (stat(path, &st) != 0 || !is_ordinary(&st)) return false;
    *size = (uint64_t)st.st_size;
    if (!hash) return true;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY);
    if (fd < 0) return false;
    bool ok = fstat(fd, &st) == 0 && is_ordinary(&st);
    if (ok) *size = (uint64_t)st.st_size;
    if (ok) ok = rt_content_fingerprint(read_at, &fd, *size, whole, hash);
    close(fd);
    return ok;
}

void rt_survive_write_errors(void) {
    signal(SIGPIPE, SIG_IGN);
    signal(SIGXFSZ, SIG_IGN);
}

bool rt_is_same_file(const char *a, const char *b) {
    struct stat x, y;
    return stat(a, &x) == 0 && stat(b, &y) == 0 && S_ISREG(x.st_mode) && x.st_dev == y.st_dev &&
           x.st_ino == y.st_ino;
}

static rt_status fail_with_errno(rt_error *err) {
    int code = errno;
    return rt_fail(err, RT_ERR_IO, 0, "cannot write this file: %s", strerror(code));
}

/* The number in /dev/fd/3, or -1. */
static int descriptor_in(const char *path) {
    static const char *const directories[] = {"/dev/fd/", "/proc/self/fd/"};
    if (strcmp(path, "/dev/stdout") == 0) return STDOUT_FILENO;
    if (strcmp(path, "/dev/stderr") == 0) return STDERR_FILENO;
    for (size_t i = 0; i < sizeof directories / sizeof *directories; i++) {
        size_t n = strlen(directories[i]);
        char *end;
        if (strncmp(path, directories[i], n) != 0) continue;
        long number = strtol(path + n, &end, 10);
        if (end > path + n && !*end && number >= 0 && number <= INT_MAX) return (int)number;
    }
    return -1;
}

/*
 * Is it something we have open already? Opening such a path anew would, on some systems,
 * empty the file that the command writes to. Links are followed: images for containers like
 * to have a log file that is a link to /dev/stdout.
 */
static int find_descriptor(const char *path) {
    char link[PATH_MAX], next[PATH_MAX];
    struct stat target, open;
    if (strlen(path) < sizeof link) {
        strcpy(link, path);
        for (int i = 0; i < 16; i++) {
            int fd = descriptor_in(link);
            if (fd >= 0) return fd;
            ssize_t n = readlink(link, next, sizeof next - 1);
            if (n <= 0 || next[0] != '/') break;
            next[n] = '\0';
            strcpy(link, next);
        }
    }
    if (stat(path, &target) != 0 || !S_ISREG(target.st_mode)) return -1;
    for (int fd = STDOUT_FILENO; fd <= STDERR_FILENO; fd++) {
        if (fstat(fd, &open) == 0 && open.st_dev == target.st_dev && open.st_ino == target.st_ino) {
            return fd;
        }
    }
    return -1;
}

static void forget(rt_output *o) {
    free(o->path);
    free(o->temporary);
    memset(o, 0, sizeof *o);
}

rt_status rt_output_check(rt_output *o, const char *path, rt_error *err) {
    static const char suffix[] = ".XXXXXX";
    struct stat info;
    memset(o, 0, sizeof *o);
    int fd = find_descriptor(path);
    bool exists = stat(path, &info) == 0;
    if (fd >= 0 || (exists && !S_ISREG(info.st_mode))) {
        /* The command must not get this one: a pipe ends when its last writer closes it. */
        fd = fd >= 0 ? fcntl(fd, F_DUPFD_CLOEXEC, STDERR_FILENO + 1)
                     : open(path, O_WRONLY | O_NOCTTY | O_CLOEXEC);
        if (fd >= 0 && (fcntl(fd, F_GETFL) & O_ACCMODE) == O_RDONLY) {
            close(fd);
            errno = EBADF;
            fd = -1;
        }
        o->file = fd >= 0 ? fdopen(fd, "wb") : NULL;
        if (o->file) return RT_OK;
        rt_status status = fail_with_errno(err);
        if (fd >= 0) close(fd);
        return status;
    }
    o->path = exists ? realpath(path, NULL) : strdup(path);
    o->temporary = o->path ? malloc(strlen(o->path) + sizeof suffix) : NULL;
    if (!o->temporary) {
        forget(o);
        return rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
    }
    strcpy(o->temporary, o->path);
    strcat(o->temporary, suffix);
    rt_status status = rt_output_open(o, err);
    if (status == RT_OK) {
        /* Not kept, or the command would see it. */
        fclose(o->file);
        o->file = NULL;
        unlink(o->temporary);
    } else {
        forget(o);
    }
    return status;
}

rt_status rt_output_open(rt_output *o, rt_error *err) {
    if (!o->path) return RT_OK;
    strcpy(o->temporary + strlen(o->path), ".XXXXXX"); /* mkstemp has filled it in before */
    int fd = mkstemp(o->temporary); /* readable only by the owner */
    if (fd >= 0) o->file = fdopen(fd, "wb");
    if (o->file) return RT_OK;
    rt_status status = fail_with_errno(err);
    if (fd >= 0) {
        close(fd);
        unlink(o->temporary);
    }
    return status;
}

rt_status rt_output_close(rt_output *o, bool keep, rt_error *err) {
    rt_status status = RT_OK;
    bool opened = o->file != NULL;
    if (opened && fclose(o->file) != 0 && keep) status = fail_with_errno(err);
    if (opened && o->path) {
        bool kept = false;
        if (keep && status == RT_OK) {
            kept = rename(o->temporary, o->path) == 0;
            if (!kept) status = fail_with_errno(err);
        }
        if (!kept) unlink(o->temporary);
    }
    forget(o);
    return status;
}

/* ---- Terminal ---- */

bool rt_terminal_begin(FILE *stream) {
    const char *no_color = getenv("NO_COLOR");
    const char *terminal = getenv("TERM");
    if (no_color && no_color[0]) return false;
    return isatty(fileno(stream)) && terminal && strcmp(terminal, "dumb") != 0;
}

void rt_terminal_end(void) {
}
