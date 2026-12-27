#include "library.h"
#include "remote.h"

#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#define NAME "/runtell-observe.so"

/* ---- The library ---- */

/* The loader takes some characters for the end of a path or for a variable. */
static bool is_plain(const char *path) {
    return !path[strcspn(path, " \t\n\v\f\r:$")];
}

/* Works on `path`, but leaves it as it was. */
static bool is_for_everyone(char *path) {
    struct stat st;
    if (stat(path, &st) != 0 || !(st.st_mode & S_IROTH)) return false;
    for (char *slash = path + strlen(path); slash > path; slash--) {
        if (*slash != '/') continue;
        *slash = '\0';
        bool open = stat(path, &st) == 0 && st.st_mode & S_IXOTH;
        *slash = '/';
        if (!open) return false;
    }
    return true;
}

/* User, groups and special rights: with the same ones the program can read what we can. */
static char *read_rights(pid_t pid) {
    static const char *const fields[] = {"\nUid:", "\nGid:", "\nGroups:", "\nCapEff:"};
    size_t size;
    char *text = rt_remote_text(pid, "status", &size), *to = text;
    for (size_t i = 0; text && i < sizeof fields / sizeof *fields; i++) {
        const char *field = strstr(to, fields[i]);
        if (!field) {
            free(text);
            return NULL;
        }
        size_t length = strcspn(field + 1, "\n") + 1;
        memmove(to, field, length);
        to += length;
        *to = i + 1 < sizeof fields / sizeof *fields ? '\n' : '\0';
    }
    return text;
}

/* Security modules decide by this one, which can change when a program starts. */
static char *read_label(pid_t pid) {
    size_t size;
    return rt_remote_text(pid, "attr/current", &size);
}

static bool is_same(const char *ours, char *theirs) {
    bool same = ours && theirs && strcmp(ours, theirs) == 0;
    free(theirs);
    return same;
}

rt_status rt_library_check(const char *directory, rt_error *err) {
    char name[PATH_MAX];
    int n = snprintf(name, sizeof name, "%s" NAME, directory);
    if (n < 0 || (size_t)n >= sizeof name) errno = ENAMETOOLONG;
    else if (access(name, R_OK) == 0) return RT_OK;
    return rt_fail(err, RT_ERR_IO, 0, "cannot use %s" NAME ": %s", directory, strerror(errno));
}

/* Sets the path. */
static bool find_in(rt_library *l, const char *directory) {
    char name[PATH_MAX];
    int n = snprintf(name, sizeof name, "%s" NAME, directory);
    return n > 0 && (size_t)n < sizeof name && realpath(name, l->path);
}

static bool can_be_loaded(const char *path) {
    struct statvfs fs;
    return is_plain(path) && access(path, R_OK) == 0 && statvfs(path, &fs) == 0 &&
           !(fs.f_flag & ST_NOEXEC);
}

static bool copy(const char *from, const char *directory) {
    char name[PATH_MAX], piece[16384];
    int n = snprintf(name, sizeof name, "%s" NAME, directory);
    if (n < 0 || (size_t)n >= sizeof name) return false;
    int in = open(from, O_RDONLY | O_CLOEXEC);
    int out = open(name, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    ssize_t size = -1;
    while (in >= 0 && out >= 0 && (size = read(in, piece, sizeof piece)) > 0) {
        if (write(out, piece, (size_t)size) != size) break;
    }
    if (in >= 0) close(in);
    if (out >= 0) close(out);
    return size == 0;
}

void rt_library_find(rt_library *l, const char *directory, const char *session_dir) {
    char original[PATH_MAX];
    bool found = find_in(l, directory);
    if (!found || !can_be_loaded(l->path)) {
        snprintf(original, sizeof original, "%s", found ? l->path : directory);
        l->copied = found && copy(original, session_dir) && find_in(l, session_dir) &&
                    can_be_loaded(l->path);
        if (!l->copied) {
            l->unusable = strdup(original);
            l->path[0] = '\0';
            return;
        }
    }
    l->for_everyone = is_for_everyone(l->path);
    l->rights = read_rights(getpid());
    l->label = read_label(getpid());
}

/* ---- The program ---- */

/* Finds the parts of the program that has just been put into memory. */
typedef struct image {
    pid_t pid;
    uint64_t base;
    uint64_t dynamic;
    uint64_t dynamic_size;
    uint64_t loader; /* its path */
} image;

static bool find_parts(image *m, const rt_stack *stack) {
    Elf64_Phdr parts[32];
    uint64_t at = rt_stack_number(stack, AT_PHDR), count = rt_stack_number(stack, AT_PHNUM);
    bool known = false;
    if (rt_stack_number(stack, AT_PHENT) != sizeof *parts || !count || count > 32 ||
        !rt_remote_read(m->pid, at, parts, count * sizeof *parts)) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        if (parts[i].p_type != PT_PHDR) continue;
        m->base = at - parts[i].p_vaddr;
        known = true;
    }
    for (size_t i = 0; i < count; i++) {
        if (parts[i].p_type == PT_INTERP) m->loader = m->base + parts[i].p_vaddr;
        if (parts[i].p_type != PT_DYNAMIC) continue;
        m->dynamic = m->base + parts[i].p_vaddr;
        m->dynamic_size = parts[i].p_filesz;
    }
    return known && m->loader && m->dynamic;
}

/* Those of glibc and musl. Others may not know the variable, and would leave it there. */
static bool has_known_loader(const image *m) {
    char path[PATH_MAX];
    if (!rt_remote_path(m->pid, m->loader, path)) return false;
    const char *name = strrchr(path, '/');
    return name && strncmp(name, "/ld", 3) == 0;
}

/* The first library that the program itself wants, in `name`. */
static bool find_first_library(const image *m, char name[PATH_MAX]) {
    Elf64_Dyn entries[512];
    uint64_t strings = 0, first = 0;
    size_t count = m->dynamic_size / sizeof *entries;
    if (count > 512) count = 512;
    if (!rt_remote_read(m->pid, m->dynamic, entries, count * sizeof *entries)) return false;
    for (size_t i = count; i-- > 0;) {
        if (entries[i].d_tag == DT_STRTAB) strings = m->base + entries[i].d_un.d_ptr;
        if (entries[i].d_tag == DT_NEEDED) first = entries[i].d_un.d_val;
    }
    name[0] = '\0';
    return strings && (!first || rt_remote_path(m->pid, strings + first, name));
}

bool rt_library_fits(const rt_library *l, pid_t pid, const rt_stack *stack, bool own_view) {
    char first[PATH_MAX];
    image m = {.pid = pid};
    if (!l->path[0] || !stack->native || stack->loader_talks) return false;
    /* Without a loader the program is static. */
    if (!rt_stack_number(stack, AT_BASE) || rt_stack_number(stack, AT_SECURE)) return false;
    if (!find_parts(&m, stack) || !has_known_loader(&m) || !find_first_library(&m, first)) {
        return false;
    }
    /* AddressSanitizer refuses to work if it is not the first library. */
    if (strstr(first, "libasan") || strstr(first, "libclang_rt.asan")) return false;
    if (l->label && !is_same(l->label, read_label(pid))) return false;
    if (!l->for_everyone && !is_same(l->rights, read_rights(pid))) return false;
    return !own_view || rt_remote_can_load(pid, l->path);
}
