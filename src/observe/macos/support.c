#include "support.h"
#include "runtell/event.h"

#include <errno.h>
#include <libproc.h>
#include <paths.h>
#include <stdatomic.h>
#include <string.h>
#include <sys/attr.h>
#include <sys/mman.h>
#include <sys/proc.h>
#include <sys/proc_info.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* Arguments and environment are limited to 1 MB; only pages that are used cost anything. */
#define SCRATCH_SIZE ((size_t)16 * 1024 * 1024)

bool rt_scratch_open(rt_scratch *s) {
    void *p = mmap(NULL, SCRATCH_SIZE, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    s->base = p == MAP_FAILED ? NULL : p;
    s->used = 0;
    return s->base != NULL;
}

void rt_scratch_close(rt_scratch *s) {
    if (s->base) munmap(s->base, SCRATCH_SIZE);
    s->base = NULL;
}

void *rt_scratch_alloc(rt_scratch *s, size_t size) {
    if (!s->base || size > SCRATCH_SIZE - s->used - 16) return NULL;
    void *p = s->base + s->used;
    s->used += (size + 15) / 16 * 16;
    return p;
}

char *rt_scratch_join(rt_scratch *s, const char *const *parts, size_t count) {
    size_t size = 1;
    for (size_t i = 0; i < count; i++) size += strlen(parts[i]);
    char *out = rt_scratch_alloc(s, size), *p = out;
    if (!out) return NULL;
    for (size_t i = 0; i < count; i++) {
        size_t n = strlen(parts[i]);
        memcpy(p, parts[i], n);
        p += n;
    }
    *p = '\0';
    return out;
}

char *rt_number_text(uint64_t number, char out[24]) {
    char digits[24];
    size_t n = 0, length = 0;
    do {
        digits[n++] = (char)('0' + number % 10);
    } while (number /= 10);
    while (n) out[length++] = digits[--n];
    out[length] = '\0';
    return out;
}

void rt_path_join(char out[RT_PATH_SIZE], const char *a, const char *b, const char *c) {
    strlcpy(out, a, RT_PATH_SIZE);
    strlcat(out, b, RT_PATH_SIZE);
    strlcat(out, c, RT_PATH_SIZE);
}

uint64_t rt_clock_us(void) {
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000;
}

/* 0 if there is no such process. */
static uint32_t status_of(uint64_t pid) {
    struct proc_bsdshortinfo info;
    int size = (int)sizeof info, saved = errno;
    int n = proc_pidinfo((pid_t)pid, PROC_PIDT_SHORTBSDINFO, 0, &info, size);
    uint32_t status = n == size ? info.pbsi_status : errno == ESRCH ? 0 : SRUN;
    errno = saved;
    return status;
}

bool rt_is_running(uint64_t pid) {
    uint32_t status = status_of(pid);
    return status != 0 && status != SZOMB;
}

bool rt_is_stopped(uint64_t pid) {
    return status_of(pid) == SSTOP;
}

bool rt_may_write(uint64_t size) {
    struct rlimit limit;
    return getrlimit(RLIMIT_FSIZE, &limit) != 0 || size <= limit.rlim_cur;
}

/* ---- Buffers ---- */

#define BUFFERS 32

static char buffers[BUFFERS][RT_PATH_SIZE];
static _Atomic(bool) taken[BUFFERS];

char *rt_buffer_take(void) {
    for (size_t i = 0; i < BUFFERS; i++) {
        if (!atomic_exchange(&taken[i], true)) return buffers[i];
    }
    void *p = mmap(NULL, RT_PATH_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    return p == MAP_FAILED ? NULL : p;
}

void rt_buffer_give(char *buffer) {
    if (!buffer) return;
    for (size_t i = 0; i < BUFFERS; i++) {
        if (buffer == buffers[i]) {
            atomic_store(&taken[i], false);
            return;
        }
    }
    munmap(buffer, RT_PATH_SIZE);
}

void rt_buffers_reset(void) {
    for (size_t i = 0; i < BUFFERS; i++) atomic_store(&taken[i], false);
}

/* ---- Paths ---- */

/* One system call and no descriptor, unlike getcwd. */
static bool working_directory(char out[RT_PATH_SIZE]) {
    struct {
        uint32_t size;
        attrreference_t name;
    } head;
    struct attrlist want = {ATTR_BIT_MAP_COUNT, 0, ATTR_CMN_FULLPATH, 0, 0, 0, 0};
    if (getattrlist(".", &want, out, RT_PATH_SIZE, 0) != 0) return false;
    memcpy(&head, out, sizeof head);
    /* The text is in the same buffer; its place counts from the reference to it. */
    const char *text = out + sizeof head.size + head.name.attr_dataoffset;
    memmove(out, text, strlen(text) + 1);
    return true;
}

bool rt_path_append(char out[RT_PATH_SIZE], const char *path) {
    size_t n = strlen(out);
    if (n >= RT_PATH_SIZE - 1) return false;
    while (path[0] == '.' && path[1] == '/') {
        path++;
        while (*path == '/') path++;
    }
    if (strcmp(path, ".") == 0) path = "";
    if (*path && (n == 0 || out[n - 1] != '/')) out[n++] = '/';
    return strlcpy(out + n, path, RT_PATH_SIZE - n) < RT_PATH_SIZE - n;
}

bool rt_absolute(const char *directory, const char *path, char out[RT_PATH_SIZE]) {
    if (path[0] == '/') return strlcpy(out, path, RT_PATH_SIZE) < RT_PATH_SIZE;
    if (!directory) return working_directory(out) && rt_path_append(out, path);
    return strlcpy(out, directory, RT_PATH_SIZE) < RT_PATH_SIZE && rt_path_append(out, path);
}

const char *rt_env_get(char *const *env, const char *name) {
    size_t n = strlen(name);
    for (; env && *env; env++) {
        if (strncmp(*env, name, n) == 0 && (*env)[n] == '=') return *env + n + 1;
    }
    return NULL;
}

const char *const *rt_env_names(rt_scratch *memory, char *const *env, const char *without) {
    size_t count = 0, kept = 0, skip = without ? strlen(without) : 0;
    while (env && env[count]) count++;
    const char **names = rt_scratch_alloc(memory, (count + 1) * sizeof *names);
    if (!names) return NULL;
    for (size_t i = 0; i < count; i++) {
        const char *entry = env[i];
        size_t n = strcspn(entry, "=");
        /* What has no name is not a variable, and may be a part of a value. */
        if (n == 0 || !entry[n] || (skip && strncmp(entry, without, skip) == 0)) continue;
        if (!rt_env_value_is_harmless(entry, n)) {
            char *name = rt_scratch_alloc(memory, n + 1);
            if (!name) return NULL;
            memcpy(name, entry, n);
            name[n] = '\0';
            entry = name;
        }
        names[kept++] = entry;
    }
    names[kept] = NULL;
    return names;
}

static bool is_program(const char *directory, const char *path) {
    struct stat st;
    char *full = NULL;
    if (directory && path[0] != '/') {
        full = rt_buffer_take();
        path = full && rt_absolute(directory, path, full) ? full : "";
    }
    bool found = stat(path, &st) == 0 && S_ISREG(st.st_mode) && access(path, X_OK) == 0;
    rt_buffer_give(full);
    return found;
}

bool rt_find_program(const char *directory, const char *path, const char *name,
                     char out[RT_PATH_SIZE]) {
    size_t length = strlen(name);
    if (length == 0 || length >= PATH_MAX) return false;
    if (strchr(name, '/')) {
        memcpy(out, name, length + 1);
        return is_program(directory, out);
    }
    if (!path) path = _PATH_DEFPATH;
    for (;;) {
        size_t n = strcspn(path, ":");
        if (n < PATH_MAX) {
            size_t at = n;
            memcpy(out, path, n);
            if (n == 0) out[at++] = '.'; /* an empty entry is the working directory */
            out[at++] = '/';
            memcpy(out + at, name, length + 1);
            if (is_program(directory, out)) return true;
        }
        if (path[n] == '\0') return false;
        path += n + 1;
    }
}
