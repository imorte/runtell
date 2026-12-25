#include "library.h"
#include "channel.h"
#include "segment.h"

#include <crt_externs.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define WATCH_TIMEOUT_US 50000

static struct {
    _Atomic(bool) ready;
    _Atomic(pid_t) pid;
    _Atomic(void *) segment;
    _Atomic(uint64_t) segments; /* made by this process, for their names */
    pthread_key_t quiet;        /* unlike __thread it never allocates */
    bool starter;
    bool from_shell;
    uint64_t nearest;
    char library[PATH_MAX];
    char starter_path[PATH_MAX];
    char directory[PATH_MAX];
    char program[RT_PATH_SIZE];
    char **argv;
} state;

extern const struct mach_header_64 this_image __asm("___dso_handle");

/* ---- Segments ---- */

/* <session directory>/<folder><process id><rest>. */
static void session_path(char out[RT_PATH_SIZE], const char *folder, uint64_t pid,
                         const char *rest) {
    char number[24];
    strlcpy(out, state.directory, RT_PATH_SIZE);
    strlcat(out, "/", RT_PATH_SIZE);
    strlcat(out, folder, RT_PATH_SIZE);
    strlcat(out, rt_number_text(pid, number), RT_PATH_SIZE);
    strlcat(out, rest, RT_PATH_SIZE);
}

/* Takes no descriptor, so it works when the program has used them all up. */
static void mark_lost(void) {
    char path[RT_PATH_SIZE];
    session_path(path, "", (uint64_t)getpid(), RT_LOST_SUFFIX);
    mkdir(path, 0700);
}

static void *map_segment(void) {
    char path[RT_PATH_SIZE], number[24];
    void *p = MAP_FAILED;
    /* The time tells programs apart that ran one after the other in this process. */
    session_path(path, "", (uint64_t)getpid(), "-");
    strlcat(path, rt_number_text(rt_clock_us(), number), sizeof path);
    strlcat(path, "-", sizeof path);
    strlcat(path, rt_number_text(atomic_fetch_add(&state.segments, 1), number), sizeof path);
    strlcat(path, RT_SEGMENT_SUFFIX, sizeof path);
    int fd = rt_open(path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd >= 0) {
        if (ftruncate(fd, RT_SEGMENT_SIZE) == 0) {
            p = mmap(NULL, RT_SEGMENT_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        }
        rt_close(fd);
    }
    return p == MAP_FAILED ? NULL : p;
}

static void append(const rt_event *event) {
    void *segment = atomic_load(&state.segment);
    for (int fresh = 0; fresh < 2;) {
        if (segment && rt_segment_append(segment, event)) return;
        void *next = map_segment();
        if (!next) break;
        /* Another thread may have been faster: use its segment, ours stays empty. */
        if (atomic_compare_exchange_strong(&state.segment, &segment, next)) {
            segment = next;
            fresh++;
        } else {
            munmap(next, RT_SEGMENT_SIZE);
        }
    }
    mark_lost();
}

/* ---- Reporting ---- */

bool rt_observing(void) {
    return atomic_load_explicit(&state.ready, memory_order_acquire) &&
           !pthread_getspecific(state.quiet);
}

void rt_quiet_begin(void) {
    if (!atomic_load(&state.ready)) return;
    uintptr_t depth = (uintptr_t)pthread_getspecific(state.quiet);
    pthread_setspecific(state.quiet, (void *)(depth + 1));
}

void rt_quiet_end(void) {
    if (!atomic_load(&state.ready)) return;
    uintptr_t depth = (uintptr_t)pthread_getspecific(state.quiet);
    if (depth) pthread_setspecific(state.quiet, (void *)(depth - 1));
}

bool rt_is_starter(void) {
    return state.starter;
}

static void report_start(rt_start_kind kind, uint64_t pid, uint64_t parent, uint64_t time_us) {
    rt_start start = {kind, false, parent, state.nearest};
    rt_event e;
    memset(&e, 0, sizeof e);
    e.type = RT_EVENT_PROCESS;
    e.proc = pid;
    e.time_us = time_us;
    e.u.process.parent = rt_start_encode(start);
    e.u.process.path = state.program;
    e.u.process.argv = (const char *const *)state.argv;
    append(&e);
}

void rt_report_fork(uint64_t child, uint64_t parent, uint64_t time_us) {
    report_start(RT_START_FORK, child, parent, time_us);
}

/* vfork does not run the handlers of pthread_atfork, so rt_emit checks as well. */
static void notice_fork(void) {
    pid_t now = getpid(), before = atomic_exchange(&state.pid, now);
    if (now == before || !atomic_load(&state.ready)) return;
    int saved = errno;
    rt_report_fork((uint64_t)now, (uint64_t)before, rt_clock_us());
    errno = saved;
}

void rt_emit(rt_event *event) {
    int saved = errno;
    notice_fork();
    if (!event->proc) event->proc = (uint64_t)atomic_load(&state.pid);
    if (!event->time_us) event->time_us = rt_clock_us();
    append(event);
    errno = saved;
}

bool rt_current_session(rt_session *out) {
    if (access(state.directory, W_OK) != 0 && errno == ENOENT) return false;
    notice_fork();
    out->library = state.library;
    out->starter = state.starter_path;
    out->directory = state.directory;
    out->self = (uint64_t)atomic_load(&state.pid);
    /* A sandbox can keep them out of reach. */
    out->reachable = access(state.directory, W_OK) == 0 && access(state.library, R_OK) == 0;
    return true;
}

const char *rt_locate(int fd, const char *path, char buffer[RT_PATH_SIZE]) {
    char directory[PATH_MAX];
    if (path[0] == '/') return path;
    if (fd == AT_FDCWD) return rt_absolute(NULL, path, buffer) ? buffer : NULL;
    if (rt_fcntl(fd, F_GETPATH, directory) != 0) return NULL;
    return rt_absolute(directory, path, buffer) ? buffer : NULL;
}

/* ---- Loaded libraries ---- */

static void image_added(const struct mach_header *header, intptr_t slide) {
    Dl_info info;
    char buffer[RT_PATH_SIZE];
    rt_event e;
    (void)slide;
    /* Libraries of macOS come out of one shared cache, not out of files. */
    if (header->flags & MH_DYLIB_IN_CACHE || header->filetype == MH_EXECUTE) return;
    if ((const void *)header == (const void *)&this_image || !rt_observing()) return;
    if (!dladdr(header, &info) || !info.dli_fname) return;
    memset(&e, 0, sizeof e);
    e.type = RT_EVENT_FILE;
    e.u.file.op = RT_FILE_LOAD;
    e.u.file.result = RT_RESULT_OK;
    e.u.file.path = rt_locate(AT_FDCWD, info.dli_fname, buffer);
    if (e.u.file.path) rt_emit(&e);
}

/* ---- Setting up ---- */

/*
 * The program should not see our variables: it may print its environment or decide
 * something by it. Every program it starts gets them back from the hooks.
 *
 * The kernel puts another list right behind the environment, starting with the path of
 * the program. Go looks for it there, so the places that become free repeat that path.
 */
static void hide_variables(char **env, char **behind) {
    char **to = env, **from = env;
    for (; *from; from++) {
        if (strncmp(*from, RT_ENV_SESSION "=", sizeof RT_ENV_SESSION) == 0) continue;
        if (strncmp(*from, RT_ENV_INSERT "=", sizeof RT_ENV_INSERT) == 0) {
            char *value = *from + sizeof RT_ENV_INSERT;
            size_t n = strlen(state.library);
            if (strncmp(value, state.library, n) == 0) {
                if (value[n] == '\0') continue;
                if (value[n] == ':') memmove(value, value + n + 1, strlen(value + n + 1) + 1);
            }
        }
        *to++ = *from;
    }
    *to = NULL;
    if (behind != from + 1) return;
    while (to < from) *++to = behind[0];
}

/* Takes the session out of our variable, see channel.h, and finds our own files. */
static bool read_session(char *const *env) {
    const char *value = rt_env_get(env, RT_ENV_SESSION);
    char *end;
    Dl_info info;
    if (!value) return false;
    state.nearest = strtoull(value, &end, 10) & (((uint64_t)1 << RT_PID_BITS) - 1);
    if (*end == RT_FROM_SHELL[0]) {
        state.from_shell = true;
        end++;
    }
    if (*end != ':' || end[1] != '/') return false;
    if (strlcpy(state.directory, end + 1, PATH_MAX) >= PATH_MAX) return false;

    if (!dladdr(&this_image, &info) || !info.dli_fname) return false;
    if (strlcpy(state.library, info.dli_fname, PATH_MAX) >= PATH_MAX) return false;
    const char *slash = strrchr(state.library, '/');
    int length = slash ? (int)(slash - state.library) : 0;
    int n = snprintf(state.starter_path, PATH_MAX, "%.*s/" RT_STARTER_NAME, length, state.library);
    return n > 0 && n < PATH_MAX;
}

static void read_program(char **argv) {
    char path[PATH_MAX];
    uint32_t size = sizeof path;
    state.argv = argv;
    if (_NSGetExecutablePath(path, &size) != 0 || !rt_absolute(NULL, path, state.program)) {
        strlcpy(state.program, "/", sizeof state.program);
    }
    state.starter = strcmp(state.program, state.starter_path) == 0;
}

void rt_ask_for_watch(uint64_t pid, bool wait) {
    char path[RT_PATH_SIZE];
    int saved = errno;
    session_path(path, RT_WATCH_DIRECTORY "/", pid, "");
    if (mkdir(path, 0700) == 0 && wait) {
        uint64_t limit = rt_clock_us() + WATCH_TIMEOUT_US;
        while (access(path, F_OK) == 0 && rt_clock_us() < limit) usleep(20);
    }
    errno = saved;
}

/* If our parent cannot be observed, it will not report how we end. */
static bool parent_is_blind(void) {
    if (state.nearest == (uint64_t)getpid()) return false; /* the shell itself, after exec */
    return state.from_shell || state.nearest != (uint64_t)getppid();
}

__attribute__((constructor)) static void set_up(int argc, char **argv, char **env,
                                                char **behind) {
    int saved = errno;
    (void)argc;
    if (!read_session(env)) return;
    hide_variables(env, behind);
    read_program(argv);
    atomic_store(&state.pid, getpid());
    if (pthread_key_create(&state.quiet, NULL) != 0) return;
    /* Without a session there is nobody to report to. */
    if (access(state.directory, W_OK) == 0) {
        /* The program after runtell-start may be over in no time and cannot report. */
        if (parent_is_blind()) rt_ask_for_watch((uint64_t)getpid(), state.starter);
        if (!state.starter) {
            report_start(RT_START_LOADED, (uint64_t)getpid(), (uint64_t)getppid(), rt_clock_us());
        }
        atomic_store(&state.ready, true);
        pthread_atfork(NULL, NULL, notice_fork);
        _dyld_register_func_for_add_image(image_added);
    }
    errno = saved;
}
