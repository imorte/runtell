#include "command.h"

#include <errno.h>
#include <linux/capability.h>
#include <linux/seccomp.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/xattr.h>
#include <unistd.h>

extern char **environ;

/* What the C library uses if PATH is not set. */
#define DEFAULT_PATH "/bin:/usr/bin"

/* ---- Finding ---- */

static bool is_program(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode) && access(path, X_OK) == 0;
}

/* An empty directory in PATH is the current one. */
static char *in_directory(const char *dir, size_t length, const char *name) {
    size_t name_size = strlen(name) + 1;
    char *path = malloc(length + 1 + name_size);
    if (!path) return NULL;
    memcpy(path, dir, length);
    if (length > 0) path[length++] = '/';
    memcpy(path + length, name, name_size);
    return path;
}

rt_status rt_command_find(rt_command *c, const char *const *argv, rt_error *err) {
    const char *name = argv[0], *search = getenv("PATH");
    size_t argc = 0, count = 1, n = 0;
    memset(c, 0, sizeof *c);
    c->argv = argv;
    while (argv[argc]) argc++;
    if (!search) search = DEFAULT_PATH;
    for (const char *p = search; *p; p++) count += *p == ':';

    c->paths = calloc(count + 1, sizeof *c->paths);
    c->script_argv = calloc(argc + 2, sizeof *c->script_argv);
    if (!c->paths || !c->script_argv) goto nomem;
    c->script_argv[0] = "/bin/sh";
    for (size_t i = 1; i < argc; i++) c->script_argv[i + 1] = argv[i];

    if (name[0] == '\0') return RT_OK; /* no candidates: not found */
    if (strchr(name, '/')) {
        if (!(c->paths[n++] = strdup(name))) goto nomem;
    } else {
        for (const char *p = search;; p++) {
            size_t length = strcspn(p, ":");
            if (!(c->paths[n++] = in_directory(p, length, name))) goto nomem;
            p += length;
            if (!*p) break;
        }
    }
    for (size_t i = 0; i < n && !c->path; i++) {
        if (is_program(c->paths[i])) c->path = c->paths[i];
    }
    return RT_OK;
nomem:
    rt_command_free(c);
    return rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
}

void rt_command_free(rt_command *c) {
    for (size_t i = 0; c->paths && c->paths[i]; i++) free(c->paths[i]);
    free(c->paths);
    free(c->script_argv);
    memset(c, 0, sizeof *c);
}

/* With these the filter needs no promise and the tracer may follow anywhere. */
static bool is_almighty(void) {
    struct __user_cap_header_struct header = {_LINUX_CAPABILITY_VERSION_3, 0};
    struct __user_cap_data_struct data[2];
    memset(data, 0, sizeof data);
    if (syscall(SYS_capget, &header, data) != 0) return false;
    unsigned needed = 1u << CAP_SYS_ADMIN | 1u << CAP_SYS_PTRACE;
    return (data[0].effective & needed) == needed;
}

bool rt_command_needs_privileges(const rt_command *c) {
    struct stat st;
    struct statvfs fs;
    if (!c->path || stat(c->path, &st) != 0) return false;
    bool user = st.st_mode & S_ISUID && st.st_uid != geteuid();
    bool group =
        (st.st_mode & (S_ISGID | S_IXGRP)) == (S_ISGID | S_IXGRP) && st.st_gid != getegid();
    bool capable = geteuid() != 0 && getxattr(c->path, "security.capability", NULL, 0) > 0;
    if (!user && !group && !capable) return false;
    if (statvfs(c->path, &fs) == 0 && fs.f_flag & ST_NOSUID) return false;
    return prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0) != 1 && !is_almighty();
}

rt_status rt_command_failed(const rt_command *c, int error, rt_error *err) {
    const char *name = c->argv[0];
    if (error == ENOENT && c->path) {
        return rt_fail(err, RT_ERR_NOT_RUNNABLE, 0,
                       "cannot run %s: the program that should interpret it does not exist", name);
    }
    if (error == ENOENT || error == ENOTDIR) {
        return rt_fail(err, RT_ERR_NOT_FOUND, 0, "command not found: %s", name);
    }
    return rt_fail(err, RT_ERR_NOT_RUNNABLE, 0, "cannot run %s: %s", name, strerror(error));
}

/* ---- Starting ---- */

/* Asks the tracer to attach and waits for it. */
static bool get_traced(const rt_start *s) {
    pid_t self = getpid();
    char traced = 0;
    ssize_t n;
    /* Some systems only let ancestors trace a process, unless it agrees. */
    prctl(PR_SET_PTRACER, (unsigned long)s->tracer, 0, 0, 0);
    if (write(s->link, &self, sizeof self) != (ssize_t)sizeof self) return false;
    do {
        n = read(s->link, &traced, 1);
    } while (n < 0 && errno == EINTR);
    prctl(PR_SET_PTRACER, 0, 0, 0, 0);
    return n == 1 && traced;
}

static bool set_filter(const struct sock_fprog *filter) {
    /* The flag keeps the processor's speculation as it was; old systems lack it. */
    return syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_SPEC_ALLOW, filter) ==
               0 ||
           (errno == EINVAL && syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, filter) == 0);
}

static void install_filter(const rt_start *s) {
    unsigned action = SECCOMP_RET_TRACE;
    if (syscall(SYS_seccomp, SECCOMP_GET_ACTION_AVAIL, 0, &action) != 0) {
        atomic_store(&s->shared->unfiltered, true);
        return;
    }
    if (set_filter(s->filter)) return;
    /* Without special rights a filter is allowed only together with this promise. */
    if (prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0) == 0) {
        prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
        atomic_store(&s->shared->no_privileges, true);
    }
    if (!set_filter(s->filter)) atomic_store(&s->shared->unfiltered, true);
}

/* Like execvp, but the list of places was made before. Returns errno. */
static int execute(const rt_command *c) {
    int error = ENOENT;
    for (size_t i = 0; c->paths[i]; i++) {
        execve(c->paths[i], (char *const *)c->argv, environ);
        if (errno == ENOEXEC) {
            c->script_argv[1] = c->paths[i];
            execve(c->script_argv[0], (char *const *)c->script_argv, environ);
        }
        switch (errno) {
        case EACCES: /* another one may work, but this is worth telling */
            error = EACCES;
            break;
        case ENOENT:
        case ENOTDIR:
        case ESTALE:
        case ENODEV:
        case ETIMEDOUT:
            break;
        default:
            return errno;
        }
    }
    return error;
}

/* A signal must not run Runtell's handlers here. Ignored ones stay ignored. */
static void remove_handlers(void) {
    struct sigaction action;
    for (int signal = 1; signal < NSIG; signal++) {
        if (sigaction(signal, NULL, &action) != 0 || action.sa_handler == SIG_IGN) continue;
        memset(&action, 0, sizeof action);
        sigaction(signal, &action, NULL);
    }
}

noreturn void rt_command_run(const rt_start *s) {
    if (s->link >= 0 && get_traced(s)) install_filter(s);
    sigaction(SIGCHLD, &s->child_action, NULL);
    remove_handlers();
    sigprocmask(SIG_SETMASK, &s->signals, NULL);
    int error = execute(s->command);
    ssize_t n = write(s->failure, &error, sizeof error);
    (void)n; /* Runtell was killed */
    _exit(127);
}
