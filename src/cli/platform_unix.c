#include "platform.h"

#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <pwd.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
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
    add_place(paths, RT_PLACE_TMP, getenv("TMPDIR"));
    add_place(paths, RT_PLACE_TMP, "/tmp");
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

/* For the signal handler. Set only while there is a directory to delete. */
static char session_to_remove[PATH_MAX];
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
            execl("/bin/rm", "rm", "-rf", "--", session_to_remove, (char *)NULL);
            _exit(127);
        }
        if (child > 0) waitpid(child, NULL, 0);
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

/* Returns the path of a new directory in `parent`, or NULL. */
static char *make_session(const char *parent) {
    static const char name[] = "/runtell-XXXXXX";
    if (!parent || !parent[0]) return NULL;
    char *real = realpath(parent, NULL);
    char *path = real ? malloc(strlen(real) + sizeof name) : NULL;
    if (path) {
        strcpy(path, real);
        strcat(path, name);
        if (strlen(path) >= sizeof session_to_remove || !mkdtemp(path)) {
            free(path);
            path = NULL;
        }
    }
    free(real);
    return path;
}

rt_status rt_session_create(char **directory, rt_error *err) {
    *directory = make_session(getenv("TMPDIR"));
    if (!*directory) *directory = make_session("/tmp");
    if (!*directory) {
        return rt_fail(err, RT_ERR_IO, 0, "cannot make a temporary directory: %s", strerror(errno));
    }
    strcpy(session_to_remove, *directory);
    has_session = 1;
    return RT_OK;
}

static int remove_one(const char *path, const struct stat *info, int type, struct FTW *position) {
    (void)info;
    (void)type;
    (void)position;
    remove(path);
    return 0;
}

bool rt_session_remove(const char *directory) {
    struct stat info;
    /* More than once: what the command left running may still be adding files. */
    for (int i = 0; i < 5; i++) {
        nftw(directory, remove_one, 16, FTW_DEPTH | FTW_PHYS);
        if (lstat(directory, &info) != 0) {
            has_session = 0;
            return true;
        }
    }
    return false;
}

/* ---- The record ---- */

void rt_survive_write_errors(void) {
    signal(SIGPIPE, SIG_IGN);
    signal(SIGXFSZ, SIG_IGN);
}

static rt_status fail_with_errno(rt_error *err) {
    int code = errno;
    return rt_fail(err, RT_ERR_IO, 0, "cannot write the record: %s", strerror(code));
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
