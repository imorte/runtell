#include "library.h"
#include "channel.h"
#include "copy.h"
#include "segment.h"

#include <crt_externs.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <pthread.h>
#include <setjmp.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define MARKS 16

/* What a thread is doing: how many quiet calls it is in, and whether it looks up a name. */
#define QUIET ((uintptr_t)0xffff)
#define LOOKING_UP ((uintptr_t)0x10000)

static struct {
    _Atomic(bool) ready;
    _Atomic(pid_t) pid;
    _Atomic(void *) segment;
    _Atomic(uint64_t) segments; /* made by this process, for their names */
    _Atomic(unsigned) lost;     /* what has been reported so far */
    _Atomic(void *) marks[MARKS]; /* for calls in progress, the ones not in use */
    pthread_key_t busy;         /* what the thread is doing; unlike __thread it never allocates */
    uint64_t nearest;
    uint64_t runtell;
    char library[PATH_MAX];
    char directory[PATH_MAX];
    char copies[PATH_MAX]; /* if this is a copy, the directory with all of them, see copy.h */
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
    char *path = rt_buffer_take();
    if (!path) return;
    session_path(path, "", (uint64_t)getpid(), RT_LOST_SUFFIX);
    mkdir(path, 0700);
    rt_buffer_give(path);
}

static void *map_segment(void) {
    char number[24];
    void *p = MAP_FAILED;
    if (!rt_may_write(RT_SEGMENT_SIZE)) return NULL;
    char *path = rt_buffer_take();
    if (!path) return NULL;
    /* The time tells programs apart that ran one after the other in this process. */
    session_path(path, "", (uint64_t)getpid(), "-");
    strlcat(path, rt_number_text(rt_clock_us(), number), RT_PATH_SIZE);
    strlcat(path, "-", RT_PATH_SIZE);
    strlcat(path, rt_number_text(atomic_fetch_add(&state.segments, 1), number), RT_PATH_SIZE);
    strlcat(path, RT_SEGMENT_SUFFIX, RT_PATH_SIZE);
    int fd = rt_open(path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    rt_buffer_give(path);
    if (fd >= 0) {
        if (ftruncate(fd, RT_SEGMENT_SIZE) == 0) {
            p = mmap(NULL, RT_SEGMENT_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        }
        rt_close(fd);
    }
    return p == MAP_FAILED ? NULL : p;
}

/* Returns the place if the event is only reserved, see segment.h. */
static void *add(const rt_event *event, bool reserved) {
    void *segment = atomic_load(&state.segment);
    for (int fresh = 0; fresh < 2;) {
        if (segment && reserved) {
            void *place = rt_segment_reserve(segment, event);
            if (place) return place;
        } else if (segment && rt_segment_append(segment, event)) {
            return NULL;
        }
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
    return NULL;
}

static void append(const rt_event *event) {
    add(event, false);
}

/* ---- Reporting ---- */

bool rt_observing(void) {
    return atomic_load_explicit(&state.ready, memory_order_acquire) &&
           !((uintptr_t)pthread_getspecific(state.busy) & QUIET);
}

bool rt_observing_network(void) {
    return atomic_load_explicit(&state.ready, memory_order_acquire) &&
           !pthread_getspecific(state.busy);
}

bool rt_lookup_begin(void) {
    if (!rt_observing_network()) return false;
    pthread_setspecific(state.busy, (void *)LOOKING_UP);
    return true;
}

void rt_lookup_end(void) {
    pthread_setspecific(state.busy, NULL);
}

void rt_quiet_begin(void) {
    if (!atomic_load(&state.ready)) return;
    uintptr_t busy = (uintptr_t)pthread_getspecific(state.busy);
    pthread_setspecific(state.busy, (void *)(busy + 1));
}

void rt_quiet_end(void) {
    if (!atomic_load(&state.ready)) return;
    uintptr_t busy = (uintptr_t)pthread_getspecific(state.busy);
    if (busy & QUIET) pthread_setspecific(state.busy, (void *)(busy - 1));
}

/*
 * A signal handler can leave any call for good, and programs do that when a lookup takes too
 * long. Then this thread is not inside of ours any more.
 */
static void leave_calls(void) {
    if (atomic_load(&state.ready) && pthread_getspecific(state.busy)) {
        pthread_setspecific(state.busy, NULL);
    }
}

#define JUMP_HOOK(name, type)                                              \
    static __attribute__((noreturn)) void hook_##name(type to, int value) { \
        leave_calls();                                                     \
        name(to, value);                                                   \
    }                                                                      \
    RT_INTERPOSE(hook_##name, name)

JUMP_HOOK(longjmp, jmp_buf);
JUMP_HOOK(_longjmp, jmp_buf);
JUMP_HOOK(siglongjmp, sigjmp_buf);

static void report_start(rt_start_kind kind, uint64_t pid, uint64_t parent, uint64_t time_us,
                         const char *script, const char *const *names) {
    rt_start start = {kind, false, parent, state.nearest};
    rt_event e;
    memset(&e, 0, sizeof e);
    e.type = RT_EVENT_PROCESS;
    e.proc = pid;
    e.time_us = time_us;
    e.u.process.parent = rt_start_encode(start);
    e.u.process.path = state.program;
    e.u.process.argv = (const char *const *)state.argv;
    e.u.process.script = script;
    e.u.process.env = names;
    e.u.process.same_env = kind == RT_START_FORK;
    append(&e);
}

void rt_report_fork(uint64_t child, uint64_t parent, uint64_t time_us) {
    report_start(RT_START_FORK, child, parent, time_us, NULL, NULL);
}

/* vfork does not run the handlers of pthread_atfork, so rt_emit checks as well. */
static void notice_fork(void) {
    pid_t now = getpid(), before = atomic_exchange(&state.pid, now);
    if (now == before || !atomic_load(&state.ready)) return;
    int saved = errno;
    atomic_store(&state.lost, 0);
    rt_network_forked();
    /* These speak for the other process. */
    for (size_t i = 0; i < MARKS; i++) atomic_store(&state.marks[i], NULL);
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

void rt_report_lost(unsigned lost) {
    rt_event e;
    if (!rt_observing()) return;
    notice_fork();
    if (!(lost & ~atomic_fetch_or(&state.lost, lost))) return;
    memset(&e, 0, sizeof e);
    e.type = RT_EVENT_GAP;
    e.u.gap.reason = RT_GAP_DROPPED;
    e.u.gap.lost = lost;
    e.u.gap.what = state.program;
    rt_emit(&e);
}

/* ---- Calls in progress ---- */

void *rt_unless_finished(rt_event *event) {
    int saved = errno;
    notice_fork();
    event->proc = (uint64_t)atomic_load(&state.pid);
    void *mark = add(event, true);
    if (mark) rt_segment_switch_on(mark, rt_clock_us());
    errno = saved;
    return mark;
}

void rt_finished(void *mark) {
    if (mark) rt_segment_switch_off(mark);
}

static void *new_mark(void) {
    rt_event e;
    memset(&e, 0, sizeof e);
    e.type = RT_EVENT_GAP;
    e.proc = (uint64_t)atomic_load(&state.pid);
    e.u.gap.reason = RT_GAP_DROPPED;
    e.u.gap.lost = RT_LOST_FILES;
    e.u.gap.what = state.program;
    return add(&e, true);
}

void *rt_lost_unless_finished(unsigned lost) {
    rt_event e;
    memset(&e, 0, sizeof e);
    e.type = RT_EVENT_GAP;
    e.u.gap.reason = RT_GAP_DROPPED;
    e.u.gap.lost = lost;
    e.u.gap.what = state.program;
    return rt_unless_finished(&e);
}

void *rt_change_begin(void) {
    void *mark = NULL;
    if (!rt_observing()) return NULL;
    int saved = errno;
    notice_fork();
    for (size_t i = 0; i < MARKS && !mark; i++) {
        if (atomic_load(&state.marks[i])) mark = atomic_exchange(&state.marks[i], NULL);
    }
    if (!mark) mark = new_mark();
    if (mark) rt_segment_switch_on(mark, rt_clock_us());
    errno = saved;
    return mark;
}

void rt_change_end(void *mark) {
    if (!mark) return;
    rt_segment_switch_off(mark);
    for (size_t i = 0; i < MARKS; i++) {
        void *none = NULL;
        if (atomic_compare_exchange_strong(&state.marks[i], &none, mark)) return;
    }
}

static bool ask_for_copy(const rt_session *session, const char *source, char out[RT_PATH_SIZE]) {
    return rt_copy_request(session->directory, session->runtell, source, out);
}

bool rt_current_session(rt_session *out) {
    if (access(state.directory, W_OK) != 0 && errno == ENOENT) return false;
    notice_fork();
    out->library = state.library;
    out->directory = state.directory;
    out->self = (uint64_t)atomic_load(&state.pid);
    out->runtell = state.runtell;
    out->copy = ask_for_copy;
    /* A sandbox can keep them out of reach. */
    out->reachable = access(state.directory, W_OK) == 0 && access(state.library, R_OK) == 0;
    return true;
}

const char *rt_locate(int fd, const char *path, char **buffer) {
    *buffer = NULL;
    if (path[0] == '/') return path;
    errno = 0;
    if ((*buffer = rt_buffer_take())) {
        if (fd == AT_FDCWD) {
            if (rt_absolute(NULL, path, *buffer)) return *buffer;
        } else if (rt_fcntl(fd, F_GETPATH, *buffer) == 0) {
            if (rt_path_append(*buffer, path)) return *buffer;
        } else if (errno == EBADF) {
            return NULL; /* not a directory, so the program has got nowhere either */
        }
    }
    rt_report_lost(RT_LOST_FILES);
    return NULL;
}

/* /var and /tmp are links into /private. */
static const char *without_private(const char *path) {
    return strncmp(path, "/private/", 9) == 0 ? path + 8 : path;
}

static bool is_below(const char *path, const char *directory) {
    size_t n = strlen(directory);
    return n && strncmp(path, directory, n) == 0 && (path[n] == '/' || path[n] == '\0');
}

bool rt_is_own_path(const char *path) {
    path = without_private(path);
    return is_below(path, without_private(state.directory)) ||
           is_below(path, without_private(state.copies));
}

/* ---- Loaded libraries ---- */

static void image_added(const struct mach_header *header, intptr_t slide) {
    Dl_info info;
    char *buffer;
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
    e.u.file.path = rt_locate(AT_FDCWD, info.dli_fname, &buffer);
    if (e.u.file.path) rt_emit(&e);
    rt_buffer_give(buffer);
}

/* ---- Setting up ---- */

static bool is_ours(char *entry) {
    if (strncmp(entry, RT_ENV_SESSION "=", sizeof RT_ENV_SESSION) == 0) return true;
    if (strncmp(entry, RT_ENV_PROGRAM "=", sizeof RT_ENV_PROGRAM) == 0) return true;
    if (strncmp(entry, RT_ENV_SCRIPT "=", sizeof RT_ENV_SCRIPT) == 0) return true;
    if (strncmp(entry, RT_ENV_INSERT "=", sizeof RT_ENV_INSERT) != 0) return false;
    char *value = entry + sizeof RT_ENV_INSERT;
    size_t n = strlen(state.library);
    if (strncmp(value, state.library, n) != 0) return false;
    if (value[n] == ':') memmove(value, value + n + 1, strlen(value + n + 1) + 1);
    else return value[n] == '\0';
    return false; /* what is left is the program's own */
}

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
        if (!is_ours(*from)) *to++ = *from;
    }
    *to = NULL;
    if (behind != from + 1) return;
    while (to < from) *++to = behind[0];
}

/* The environment is the program's own again, and nobody has changed it yet. */
static bool report_loaded(uint64_t self, uint64_t parent, const char *script, char *const *env) {
    rt_scratch memory;
    const char *const *names = rt_scratch_open(&memory) ? rt_env_names(&memory, env, NULL) : NULL;
    report_start(RT_START_LOADED, self, parent, rt_clock_us(), script, names);
    rt_scratch_close(&memory);
    return names != NULL;
}

/* Takes the session out of our variable, see channel.h, and finds our own file. */
static bool read_session(char *const *env) {
    const char *value = rt_env_get(env, RT_ENV_SESSION);
    char *end;
    Dl_info info;
    if (!value) return false;
    state.nearest = strtoull(value, &end, 10) & (((uint64_t)1 << RT_PID_BITS) - 1);
    if (*end != ':') return false;
    state.runtell = strtoull(end + 1, &end, 10);
    if (*end != ':' || end[1] != '/') return false;
    if (strlcpy(state.directory, end + 1, PATH_MAX) >= PATH_MAX) return false;
    if (!dladdr(&this_image, &info) || !info.dli_fname) return false;
    return strlcpy(state.library, info.dli_fname, PATH_MAX) < PATH_MAX;
}

static void read_program(char **argv, char *const *env) {
    const char *original = rt_env_get(env, RT_ENV_PROGRAM);
    char *path = rt_buffer_take();
    uint32_t size = RT_PATH_SIZE;
    const bool found = path && _NSGetExecutablePath(path, &size) == 0;
    state.argv = argv;
    if (original) {
        strlcpy(state.program, original, sizeof state.program);
        /* In the session there is only a link to it. */
        ssize_t n = found ? readlink(path, state.copies, sizeof state.copies - 1) : -1;
        while (n > 0 && state.copies[n - 1] != '/') n--;
        state.copies[n > 0 ? n - 1 : 0] = '\0';
    } else if (!found || !rt_absolute(NULL, path, state.program)) {
        strlcpy(state.program, "/", sizeof state.program);
    }
    rt_buffer_give(path);
}

void rt_ask_for_watch(uint64_t pid) {
    int saved = errno;
    char *path = rt_buffer_take();
    if (path) {
        session_path(path, RT_REQUEST_DIRECTORY "/", pid, "");
        mkdir(path, 0700);
        rt_buffer_give(path);
    }
    errno = saved;
}

static void after_fork(void) {
    rt_buffers_reset();
    notice_fork();
}

__attribute__((constructor)) static void set_up(int argc, char **argv, char **env,
                                                char **behind) {
    int saved = errno;
    (void)argc;
    if (!read_session(env)) return;
    read_program(argv, env);
    const char *script = rt_env_get(env, RT_ENV_SCRIPT);
    hide_variables(env, behind);
    atomic_store(&state.pid, getpid());
    if (pthread_key_create(&state.busy, NULL) != 0) return;
    /* Without a session there is nobody to report to. */
    if (access(state.directory, W_OK) == 0) {
        uint64_t self = (uint64_t)getpid(), parent = (uint64_t)getppid();
        /* If our parent cannot be observed, it will not report how we end. */
        if (state.nearest != self && state.nearest != parent) rt_ask_for_watch(self);
        bool complete = report_loaded(self, parent, script, env);
        atomic_store(&state.ready, true);
        if (!complete) rt_report_lost(RT_LOST_ENV);
        pthread_atfork(NULL, NULL, after_fork);
        _dyld_register_func_for_add_image(image_added);
    }
    errno = saved;
}
