#include "copy.h"
#include "channel.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define REQUEST_TIMEOUT_US 5000000
#define STOPPED_TIMEOUT_US 100000
#define REQUEST_STEP_US 200

/* Shells, because they start programs, and env, because so many scripts begin with it. */
static const char *const sources[] = {"/bin/bash", "/bin/zsh",  "/bin/dash",   "/bin/ksh",
                                      "/bin/csh",  "/bin/tcsh", "/usr/bin/env"};
#define SOURCES (sizeof sources / sizeof *sources)

static const char *known(const char *path, size_t count) {
    for (size_t i = 0; i < count; i++) {
        if (strcmp(path, sources[i]) == 0) return sources[i];
    }
    return NULL;
}

const char *rt_copy_source(const char *path) {
    char target[64]; /* longer ones are none of ours */
    if (strcmp(path, "/bin/sh") != 0) return known(path, SOURCES);
    ssize_t n = readlink("/private/var/select/sh", target, sizeof target - 1);
    if (n < 0) return NULL;
    target[n] = '\0';
    return known(target, 3); /* /bin/sh accepts no others */
}

const char *rt_copy_name(const char *source) {
    return strrchr(source, '/') + 1;
}

const char *rt_copy_source_named(const char *name) {
    for (size_t i = 0; i < SOURCES; i++) {
        if (strcmp(name, rt_copy_name(sources[i])) == 0) return sources[i];
    }
    return NULL;
}

bool rt_copy_request(const char *session_dir, uint64_t runtell, const char *source,
                     char out[RT_PATH_SIZE]) {
    const char *name = rt_copy_name(source);
    rt_path_join(out, session_dir, "/" RT_COPY_DIRECTORY "/", name);
    if (access(out, X_OK) == 0) return true;
    strlcat(out, RT_COPY_FAILED, RT_PATH_SIZE);
    if (access(out, F_OK) == 0) return false;

    if (!rt_is_running(runtell)) return false;

    /* Runtell removes the request when it is done. */
    rt_path_join(out, session_dir, "/" RT_REQUEST_DIRECTORY "/", name);
    if (mkdir(out, 0700) != 0 && errno != EEXIST) return false;
    uint64_t start = rt_clock_us();
    while (access(out, F_OK) == 0) {
        if (!rt_is_running(runtell)) return false;
        /* After Ctrl+Z and fg it can take a moment until everybody is awake again. */
        uint64_t limit = rt_is_stopped(runtell) ? STOPPED_TIMEOUT_US : REQUEST_TIMEOUT_US;
        if (rt_clock_us() - start > limit) { /* no answer; nobody has to wait again */
            rt_path_join(out, session_dir, "/" RT_COPY_DIRECTORY "/", name);
            strlcat(out, RT_COPY_FAILED, RT_PATH_SIZE);
            mkdir(out, 0700);
            return false;
        }
        usleep(REQUEST_STEP_US);
    }
    rt_path_join(out, session_dir, "/" RT_COPY_DIRECTORY "/", name);
    return access(out, X_OK) == 0;
}
