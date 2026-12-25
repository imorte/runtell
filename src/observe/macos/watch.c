#include "watch.h"
#include "channel.h"
#include "support.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event.h>
#include <sys/stat.h>
#include <unistd.h>

#define BATCH 16

bool rt_watch_open(rt_watch *w, const char *session_dir) {
    struct kevent change;
    memset(w, 0, sizeof *w);
    w->directory = -1;
    w->queue = kqueue();
    if (w->queue < 0) return false;
    fcntl(w->queue, F_SETFD, FD_CLOEXEC);
    int n = snprintf(w->path, sizeof w->path, "%s/" RT_WATCH_DIRECTORY, session_dir);
    if (n >= (int)sizeof w->path || mkdir(w->path, 0700) != 0) return false;
    w->directory = open(w->path, O_EVTONLY | O_CLOEXEC);
    if (w->directory >= 0) {
        EV_SET(&change, w->directory, EVFILT_VNODE, EV_ADD | EV_CLEAR, NOTE_WRITE, 0, 0);
        if (kevent(w->queue, &change, 1, NULL, 0, NULL) == 0) return true;
    }
    rmdir(w->path); /* or programs would wait for an answer */
    return false;
}

void rt_watch_close(rt_watch *w) {
    if (w->directory >= 0) {
        close(w->directory);
        rmdir(w->path);
    }
    if (w->queue >= 0) close(w->queue);
    free(w->exits);
    w->exits = NULL;
}

bool rt_watch_process(rt_watch *w, pid_t pid) {
    struct kevent change;
    EV_SET(&change, pid, EVFILT_PROC, EV_ADD | EV_ONESHOT, NOTE_EXIT | NOTE_EXITSTATUS, 0, 0);
    return kevent(w->queue, &change, 1, NULL, 0, NULL) == 0;
}

static void answer_requests(rt_watch *w) {
    DIR *d = opendir(w->path);
    struct dirent *entry;
    while (d && (entry = readdir(d))) {
        char *end, path[PATH_MAX + NAME_MAX + 2];
        long pid = strtol(entry->d_name, &end, 10);
        if (pid <= 0 || *end) continue;
        rt_watch_process(w, (pid_t)pid);
        snprintf(path, sizeof path, "%s/%s", w->path, entry->d_name);
        rmdir(path);
    }
    if (d) closedir(d);
}

static void add_exit(rt_watch *w, pid_t pid, int status) {
    if (w->count == w->capacity) {
        size_t bigger = w->capacity ? w->capacity * 2 : 64;
        rt_exit *exits = realloc(w->exits, bigger * sizeof *exits);
        if (!exits) return;
        w->exits = exits;
        w->capacity = bigger;
    }
    rt_exit e = {pid, status, rt_clock_us()};
    w->exits[w->count++] = e;
}

bool rt_watch_step(rt_watch *w, pid_t child, int64_t timeout_us) {
    struct timespec limit = {(time_t)(timeout_us / 1000000), (long)(timeout_us % 1000000) * 1000};
    const struct timespec *wait = timeout_us < 0 ? NULL : &limit;
    static const struct timespec no_time = {0, 0};
    bool ended = false;
    for (int n = BATCH; n == BATCH; wait = &no_time) {
        struct kevent events[BATCH];
        n = kevent(w->queue, NULL, 0, events, BATCH, wait);
        for (int i = 0; i < n; i++) {
            if (events[i].filter == EVFILT_VNODE) {
                answer_requests(w);
            } else if (events[i].filter == EVFILT_PROC) {
                if ((pid_t)events[i].ident == child) ended = true;
                else add_exit(w, (pid_t)events[i].ident, (int)events[i].data);
            }
        }
    }
    return ended;
}
