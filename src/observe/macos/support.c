#include "support.h"

#include <errno.h>
#include <libproc.h>
#include <paths.h>
#include <string.h>
#include <sys/attr.h>
#include <sys/mman.h>
#include <sys/proc.h>
#include <sys/proc_info.h>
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

bool rt_is_running(uint64_t pid) {
    struct proc_bsdshortinfo info;
    int size = (int)sizeof info, saved = errno;
    int n = proc_pidinfo((pid_t)pid, PROC_PIDT_SHORTBSDINFO, 0, &info, size);
    bool running = n == size ? info.pbsi_status != SZOMB : errno != ESRCH;
    errno = saved;
    return running;
}

/* One system call and no descriptor, unlike getcwd. */
static bool working_directory(char out[PATH_MAX]) {
    struct {
        uint32_t size;
        attrreference_t name;
        char text[PATH_MAX];
    } __attribute__((packed, aligned(4))) answer;
    struct attrlist want = {ATTR_BIT_MAP_COUNT, 0, ATTR_CMN_FULLPATH, 0, 0, 0, 0};
    if (getattrlist(".", &want, &answer, sizeof answer, 0) != 0) return false;
    const char *text = (const char *)&answer.name + answer.name.attr_dataoffset;
    return strlcpy(out, text, PATH_MAX) < PATH_MAX;
}

bool rt_absolute(const char *directory, const char *path, char out[RT_PATH_SIZE]) {
    char base[PATH_MAX];
    size_t n = 0;
    if (path[0] != '/') {
        if (!directory) {
            if (!working_directory(base)) return false;
            directory = base;
        }
        n = strlcpy(out, directory, RT_PATH_SIZE);
        if (n >= RT_PATH_SIZE - 1) return false;
        while (path[0] == '.' && path[1] == '/') {
            path++;
            while (*path == '/') path++;
        }
        if (strcmp(path, ".") == 0) path = "";
        if (*path && (n == 0 || out[n - 1] != '/')) out[n++] = '/';
    }
    return strlcpy(out + n, path, RT_PATH_SIZE - n) < RT_PATH_SIZE - n;
}

const char *rt_env_get(char *const *env, const char *name) {
    size_t n = strlen(name);
    for (; env && *env; env++) {
        if (strncmp(*env, name, n) == 0 && (*env)[n] == '=') return *env + n + 1;
    }
    return NULL;
}

static bool is_program(const char *directory, const char *path) {
    char full[RT_PATH_SIZE];
    struct stat st;
    return rt_absolute(directory, path, full) && stat(full, &st) == 0 && S_ISREG(st.st_mode) &&
           access(full, X_OK) == 0;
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
