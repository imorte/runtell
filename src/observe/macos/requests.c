#include "requests.h"
#include "channel.h"
#include "copy.h"
#include "support.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event.h>
#include <sys/stat.h>
#include <unistd.h>

#define BATCH 16

rt_status rt_requests_open(rt_requests *r, const char *session_dir, const char *library,
                           rt_signals *signals, rt_error *err) {
    struct kevent change;
    memset(r, 0, sizeof *r);
    r->session_dir = session_dir;
    r->library = library;
    r->signals = signals;
    r->directory = -1;
    r->queue = kqueue();
    if (r->queue < 0) return rt_fail(err, RT_ERR_IO, 0, "kqueue: %s", strerror(errno));
    fcntl(r->queue, F_SETFD, FD_CLOEXEC);
    rt_signals_open(signals, r->queue);
    /* Also for the notes that a copy did not work. Without it there are no copies at all. */
    rt_path_join(r->path, session_dir, "/", RT_COPY_DIRECTORY);
    mkdir(r->path, 0700);
    rt_path_join(r->path, session_dir, "/", RT_REQUEST_DIRECTORY);
    if (mkdir(r->path, 0700) == 0) r->directory = open(r->path, O_EVTONLY | O_CLOEXEC);
    EV_SET(&change, r->directory, EVFILT_VNODE, EV_ADD | EV_CLEAR, NOTE_WRITE, 0, 0);
    if (r->directory < 0 || kevent(r->queue, &change, 1, NULL, 0, NULL) != 0) {
        return rt_fail(err, RT_ERR_IO, 0, "cannot use %s: %s", r->path, strerror(errno));
    }
    return RT_OK;
}

/* Removes all requests, so that nobody waits for an answer. */
static void refuse(rt_requests *r) {
    DIR *d = opendir(r->path);
    struct dirent *entry;
    while (d && (entry = readdir(d))) {
        if (entry->d_name[0] != '.') unlinkat(dirfd(d), entry->d_name, AT_REMOVEDIR);
    }
    if (d) closedir(d);
    rmdir(r->path);
}

void rt_requests_close(rt_requests *r) {
    if (r->queue < 0) return;
    rt_copy_finish(r->session_dir);
    refuse(r);
    if (r->directory >= 0) close(r->directory);
    rt_signals_close(r->signals);
    close(r->queue);
    free(r->exits);
    r->queue = -1;
}

bool rt_requests_watch(rt_requests *r, pid_t pid) {
    struct kevent change;
    EV_SET(&change, pid, EVFILT_PROC, EV_ADD | EV_ONESHOT, NOTE_EXIT | NOTE_EXITSTATUS, 0, 0);
    return kevent(r->queue, &change, 1, NULL, 0, NULL) == 0;
}

static void answer(rt_requests *r) {
    DIR *d = opendir(r->path);
    struct dirent *entry;
    while (d && (entry = readdir(d))) {
        char *end, path[RT_PATH_SIZE];
        long pid = strtol(entry->d_name, &end, 10);
        const char *source = rt_copy_source_named(entry->d_name);
        if (source) {
            rt_copy_begin(r->session_dir, r->library, source);
            rt_copy_make(r->session_dir, r->library, source);
        } else if (pid > 0 && !*end) {
            rt_requests_watch(r, (pid_t)pid);
        } else {
            continue;
        }
        rt_path_join(path, r->path, "/", entry->d_name);
        rmdir(path);
    }
    if (d) closedir(d);
    rt_copy_hold(r->session_dir, r->library); /* last, nobody waits for this */
}

static void add_exit(rt_requests *r, pid_t pid, int status) {
    if (r->count == r->capacity) {
        size_t bigger = r->capacity ? r->capacity * 2 : 64;
        rt_exit *exits = realloc(r->exits, bigger * sizeof *exits);
        if (!exits) return; /* the process will count as still running, or as unknown */
        r->exits = exits;
        r->capacity = bigger;
    }
    rt_exit e = {pid, status, rt_clock_us()};
    r->exits[r->count++] = e;
}

bool rt_requests_step(rt_requests *r, pid_t child, int64_t timeout_us, int *status) {
    struct timespec limit = {(time_t)(timeout_us / 1000000), (long)(timeout_us % 1000000) * 1000};
    const struct timespec *wait = &limit;
    static const struct timespec no_time = {0, 0};
    bool news = false;
    for (int n = BATCH; n == BATCH; wait = &no_time) {
        struct kevent events[BATCH];
        n = kevent(r->queue, NULL, 0, events, BATCH, wait);
        for (int i = 0; i < n; i++) {
            const struct kevent *e = &events[i];
            if (e->filter == EVFILT_VNODE) {
                answer(r);
            } else if (e->filter == EVFILT_SIGNAL && e->ident == SIGCHLD) {
                news = true;
            } else if (e->filter == EVFILT_SIGNAL) {
                if (child > 0) rt_signals_pass_on(r->signals, (int)e->ident, child);
                else rt_signals_keep(r->signals, (int)e->ident);
            } else if (e->filter == EVFILT_PROC && (pid_t)e->ident == child) {
                if (status) *status = (int)e->data;
                news = true;
            } else if (e->filter == EVFILT_PROC) {
                add_exit(r, (pid_t)e->ident, (int)e->data);
            }
        }
    }
    return news;
}
