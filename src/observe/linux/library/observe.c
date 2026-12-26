/*
 * Loaded into observed programs, for what no system call shows: which environment variables
 * they look up. The tracer adds it to a program at its start, see
 * ../stack.c.
 *
 * It must fit every program, whatever its C library, and it must not be noticed. So it needs
 * no other library, takes no lock, uses no memory but its own and does not touch errno.
 */
#include "report.h"

#include "runtell/event.h"

#include <elf.h>
#include <stdbool.h>
#include <stddef.h>
#include <sys/syscall.h>

#define EXPORT __attribute__((visibility("default")))

/*
 * Where the C library does not have it, its address is 0. Not `environ`: a program can have a
 * variable of its own with that name.
 */
extern char **__environ __attribute__((weak));

/* ---- Talking to the tracer ---- */

static long report(rt_report what, uint64_t a, uint64_t b, uint64_t c) {
#if defined(__x86_64__)
    long result;
    register uint64_t r10 __asm__("r10") = b;
    register uint64_t r8 __asm__("r8") = c;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"((long)SYS_prctl), "D"((uint64_t)RT_REPORT), "S"((uint64_t)what),
                       "d"(a), "r"(r10), "r"(r8)
                     : "rcx", "r11", "memory");
    return result;
#else
    register uint64_t x8 __asm__("x8") = SYS_prctl;
    register uint64_t x0 __asm__("x0") = RT_REPORT;
    register uint64_t x1 __asm__("x1") = what;
    register uint64_t x2 __asm__("x2") = a;
    register uint64_t x3 __asm__("x3") = b;
    register uint64_t x4 __asm__("x4") = c;
    __asm__ volatile("svc #0"
                     : "+r"(x0)
                     : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4)
                     : "memory", "cc");
    return (long)x0;
#endif
}

static uint64_t address(const void *p) {
    return (uint64_t)(uintptr_t)p;
}

/* Without a tracer there is no note, and nobody to talk to. */
static rt_library_note nobody = {.quiet = 1};
static rt_library_note *note; /* NULL until we have looked for it */

/* A program that was not started by the tracer can have got our variable, but without a note. */
static rt_library_note *note_before(const char *variable) {
    static const char name[] = "LD_PRELOAD=";
    for (size_t i = 0; i < sizeof name - 1; i++) {
        if (variable[i] != name[i]) return NULL;
    }
    uint64_t at = address(variable) - sizeof *note;
    if (at % 8 || at / RT_PAGE != address(variable) / RT_PAGE) return NULL;
    rt_library_note *found = (rt_library_note *)(uintptr_t)at;
    return found->check == ~at ? found : NULL;
}

/* Neither the program nor what it starts should see the variable that has loaded us. */
static void remove_variable(const rt_library_note *n) {
    char **entry = (char **)(uintptr_t)n->entry, *ours = (char *)(uintptr_t)address(n + 1);
    char *original = (char *)(uintptr_t)n->original;
    if (original) {
        if (*entry == ours) *entry = original;
    } else if (entry[0] == ours && entry[1] == ours) {
        /*
         * The environment ends here now, and what follows its NULL is a pair of numbers that
         * everybody ignores. The other pairs come after it, where they have always been: so
         * they are found by those who look behind the environment, and by those who remember.
         */
        entry[0] = NULL;
        entry[1] = (char *)(uintptr_t)AT_IGNORE;
    }
    /* Somebody who was quicker than us can have made a copy. */
    for (entry = &__environ ? __environ : NULL; entry && *entry;) {
        if (*entry != ours) {
            entry++;
        } else if (original) {
            *entry++ = original;
        } else {
            for (char **p = entry; (p[0] = p[1]); p++) {
            }
        }
    }
}

static void find_note(char **variables) {
    rt_library_note *found = NULL;
    for (; *variables && !found; variables++) found = note_before(*variables);
    __atomic_store_n(&note, found ? found : &nobody, __ATOMIC_RELEASE);
    if (found) remove_variable(found);
}

/* musl passes on nothing here, but has set `environ`. With glibc we can be called before that. */
__attribute__((constructor)) static void start(int argc, char **argv, char **variables) {
    (void)argc;
    (void)argv;
    if (!note) find_note(&__environ && __environ ? __environ : variables);
}

static bool talks(void) {
    const rt_library_note *n = __atomic_load_n(&note, __ATOMIC_ACQUIRE);
    if (!n && &__environ && __environ) { /* others can start before us */
        find_note(__environ);
        n = note;
    }
    return n && !__atomic_load_n(&n->quiet, __ATOMIC_RELAXED);
}

/* ---- Environment variables ---- */

/*
 * What was reported already. Only ever filled, never emptied: this works without a lock, in
 * signal handlers and at any time. When there is no room left, the rest is not reported.
 */
#define SEEN 1024
#define TRIES 64
static uint64_t seen[SEEN];

static bool is_news(uint64_t key) {
    if (!key) key = 1;
    for (unsigned i = 0; i < TRIES; i++) {
        uint64_t *place = &seen[(key + i) % SEEN];
        uint64_t old = __atomic_load_n(place, __ATOMIC_RELAXED);
        if (!old && __atomic_compare_exchange_n(place, &old, key, false, __ATOMIC_RELAXED,
                                                __ATOMIC_RELAXED)) {
            return true;
        }
        if (old == key) return false;
    }
    return false;
}

static char *find_variable(const char *name, size_t length) {
    char **entry = &__environ ? __atomic_load_n(&__environ, __ATOMIC_ACQUIRE) : NULL;
    for (char *e; entry && (e = __atomic_load_n(entry, __ATOMIC_ACQUIRE)); entry++) {
        size_t i = 0;
        while (i < length && e[i] == name[i]) i++;
        if (i == length && e[i] == '=') return e + length + 1;
    }
    return NULL;
}

EXPORT char *getenv(const char *name) {
    uint64_t key = 0xcbf29ce484222325u; /* FNV-1a */
    size_t length = 0;
    for (; name[length]; length++) key = (key ^ (unsigned char)name[length]) * 0x100000001b3u;
    if (!length) return NULL;
    char *value = find_variable(name, length);
    if (!talks()) return value;
    key = (key ^ (value ? 1 : 2)) * 0x100000001b3u;
    key ^= key >> 32;
    if (is_news(key)) {
        bool harmless = rt_env_value_is_harmless(name, length);
        report(RT_REPORT_ENV, address(name), value != NULL, harmless ? address(value) : 0);
    }
    return value;
}

/* The library is never loaded into programs where this would be different. */
EXPORT char *secure_getenv(const char *name) {
    return getenv(name);
}
