/*
 * Stands in for the real observers in tests of the command line. It runs the command,
 * reports a few made-up events, and checks what it is given. With FAKE_OUT_OF_MEMORY in
 * the environment it pretends that there was no memory for the last event, with
 * FAKE_TEMPORARY it reports a file in /tmp and one in TMPDIR.
 */
#include "clean.h"

#include "runtell/observer.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#include <process.h>
#define make_directory(path) _mkdir(path)
#else
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#define make_directory(path) mkdir(path, 0777)
#endif

#define PID 4711

static bool put_file(const char *directory, const char *name) {
    char path[4096];
    snprintf(path, sizeof path, "%s/%s", directory, name);
    FILE *f = fopen(path, "wx"); /* fails if it is there: the directory must be empty */
    if (!f) return false;
    fputs("x", f);
    return fclose(f) == 0;
}

static rt_status check_options(const rt_run_options *o, rt_error *err) {
    static const char library[] = "runtell";
    char inner[4096];
    size_t n = strlen(o->library_dir);
    if (o->env_values) return rt_fail(err, RT_ERR_IO, 0, "fake: asked for values");
    if (n < sizeof library || strcmp(o->library_dir + n - strlen(library), library) != 0) {
        return rt_fail(err, RT_ERR_IO, 0, "fake: library directory %s", o->library_dir);
    }
#ifndef _WIN32
    struct stat info;
    if (stat(o->session_dir, &info) != 0 || (info.st_mode & 0777) != 0700) {
        return rt_fail(err, RT_ERR_IO, 0, "fake: session directory is not private");
    }
    if (o->session_dir[0] != '/') return rt_fail(err, RT_ERR_IO, 0, "fake: relative session");
#endif
    /* Something to clean up. */
    snprintf(inner, sizeof inner, "%s/inner", o->session_dir);
    if (!put_file(o->session_dir, "1.ev") || make_directory(inner) != 0 ||
        !put_file(inner, "2.ev")) {
        return rt_fail(err, RT_ERR_IO, 0, "fake: cannot use %s", o->session_dir);
    }
    return RT_OK;
}

static rt_status cannot_start(const char *command, int problem, rt_error *err) {
    if (problem == ENOENT) return rt_fail(err, RT_ERR_NOT_FOUND, 0, "%s: no such command", command);
    return rt_fail(err, RT_ERR_NOT_RUNNABLE, 0, "%s: cannot start it", command);
}

#ifdef _WIN32
static rt_status run_command(const char *const *argv, rt_run_result *result, rt_error *err) {
    intptr_t code = _spawnvp(_P_WAIT, argv[0], argv);
    if (code == -1 && errno) return cannot_start(argv[0], errno, err);
    result->code = (int64_t)(unsigned)code;
    return RT_OK;
}
#else
static rt_status run_command(const char *const *argv, rt_run_result *result, rt_error *err) {
    int channel[2], status = 0, problem = 0;
    if (pipe(channel) != 0) return rt_fail(err, RT_ERR_IO, 0, "fake: no pipe");
    fcntl(channel[1], F_SETFD, FD_CLOEXEC);
    pid_t child = fork();
    if (child == 0) {
        execvp(argv[0], (char *const *)argv);
        problem = errno;
        if (write(channel[1], &problem, sizeof problem) < 0) _exit(1);
        _exit(1);
    }
    close(channel[1]);
    if (read(channel[0], &problem, sizeof problem) != sizeof problem) problem = 0;
    close(channel[0]);
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) continue;
    if (problem) return cannot_start(argv[0], problem, err);
    if (WIFSIGNALED(status)) result->signal = WTERMSIG(status);
    else result->code = WEXITSTATUS(status);
    return RT_OK;
}
#endif

static void report(const rt_run_options *o, const rt_run_result *result, rt_sink sink) {
    char path[4096];
    rt_event e;
    const char *home = getenv("HOME");
    memset(&e, 0, sizeof e);
    e.proc = PID;
    e.type = RT_EVENT_PROCESS;
    e.u.process.path = "/bin/fake";
    e.u.process.argv = o->argv;
    sink.event(sink.context, &e);

    memset(&e.u, 0, sizeof e.u);
    e.type = RT_EVENT_FILE;
    e.time_us = 5000;
    e.u.file.op = RT_FILE_WRITE;
    e.u.file.path = path;
    snprintf(path, sizeof path, "%s/1.ev", o->session_dir);
    sink.event(sink.context, &e);
#ifndef _WIN32
    snprintf(path, sizeof path, "%s/written", home ? home : "");
    sink.event(sink.context, &e);
    if (getenv("FAKE_TEMPORARY")) { /* the same name in both temporary directories */
        const char *temporary = getenv("TMPDIR");
        e.u.file.path = "/tmp/fake";
        sink.event(sink.context, &e);
        e.u.file.path = path;
        snprintf(path, sizeof path, "%s/fake", temporary ? temporary : "/tmp");
        sink.event(sink.context, &e);
    }
#else
    (void)home;
    snprintf(path, sizeof path, "%s\\written", getenv("USERPROFILE"));
    sink.event(sink.context, &e);
#endif
    if (getenv("FAKE_OUT_OF_MEMORY")) ((rt_cleaner *)sink.context)->failed = true;
    memset(&e.u, 0, sizeof e.u);
    e.type = RT_EVENT_EXIT;
    e.time_us = 6000;
    e.u.exit.code = result->code;
    e.u.exit.signal = result->signal;
    sink.event(sink.context, &e);
}

static rt_status run(const rt_run_options *options, rt_sink sink, rt_run_result *result,
                     rt_error *err) {
    rt_status status = check_options(options, err);
    if (status == RT_OK) status = run_command(options->argv, result, err);
    if (status == RT_OK) report(options, result, sink);
    return status;
}

const rt_observer *rt_observer_native(void) {
    static const rt_observer fake = {"fake", run};
    return &fake;
}
