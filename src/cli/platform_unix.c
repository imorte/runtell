#include "platform.h"

#include <errno.h>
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

/* ---- Private files ---- */

static rt_status fail_with_errno(rt_error *err) {
    int code = errno;
    return rt_fail(err, RT_ERR_IO, 0, "cannot write the record: %s", strerror(code));
}

static void free_names(rt_private_file *f) {
    free(f->path);
    free(f->temporary);
    memset(f, 0, sizeof *f);
}

rt_status rt_private_file_open(rt_private_file *f, const char *path, rt_error *err) {
    static const char suffix[] = ".XXXXXX";
    struct stat info;
    memset(f, 0, sizeof *f);
    bool exists = stat(path, &info) == 0;
    if (exists && !S_ISREG(info.st_mode)) { /* /dev/stdout, a pipe */
        f->file = fopen(path, "wb");
        return f->file ? RT_OK : fail_with_errno(err);
    }
    f->path = exists ? realpath(path, NULL) : strdup(path);
    f->temporary = f->path ? malloc(strlen(f->path) + sizeof suffix) : NULL;
    if (!f->temporary) {
        free_names(f);
        return rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
    }
    strcpy(f->temporary, f->path);
    strcat(f->temporary, suffix);
    int fd = mkstemp(f->temporary); /* readable only by the owner */
    if (fd >= 0) f->file = fdopen(fd, "wb");
    if (f->file) return RT_OK;
    rt_status status = fail_with_errno(err);
    if (fd >= 0) {
        close(fd);
        unlink(f->temporary);
    }
    free_names(f);
    return status;
}

rt_status rt_private_file_close(rt_private_file *f, bool keep, rt_error *err) {
    rt_status status = RT_OK;
    if (fclose(f->file) != 0 && keep) status = fail_with_errno(err);
    if (f->temporary) {
        bool kept = false;
        if (keep && status == RT_OK) {
            kept = rename(f->temporary, f->path) == 0;
            if (!kept) status = fail_with_errno(err);
        }
        if (!kept) unlink(f->temporary);
    }
    free_names(f);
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
