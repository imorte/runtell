/*
 * Loaded into observed programs, for what no system call shows: which host names and which
 * environment variables they look up. The tracer adds it to a program at its start, see
 * ../stack.c.
 *
 * It must fit every program, whatever its C library, and it must not be noticed. So it needs
 * no other library, takes no lock once the program runs, uses no memory but its own and does
 * not touch errno.
 */
#include "report.h"
#include "symbols.h"

#include "runtell/event.h"

#include <elf.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <stddef.h>
#include <sys/syscall.h>

#define EXPORT __attribute__((visibility("default")))

/*
 * Where the C library does not have it, its address is 0. Not `environ`: a program can have a
 * variable of its own with that name.
 */
extern char **__environ __attribute__((weak));
extern int *__h_errno_location(void) __attribute__((weak));
extern const char *gnu_get_libc_version(void) __attribute__((weak));

/* ---- What we stand in front of ---- */

typedef enum hook {
    GETENV,
    SECURE_GETENV,
    GETADDRINFO,
    GETHOSTBYNAME,
    GETHOSTBYNAME2,
    GETHOSTBYNAME_R,
    GETHOSTBYNAME2_R,
    LONGJMP,
    BSD_LONGJMP,
    SIGLONGJMP,
    LONGJMP_CHK,
    HOOKS
} hook;

static rt_symbol originals[HOOKS] = {
    [GETENV] = {"getenv", NULL},
    [SECURE_GETENV] = {"secure_getenv", NULL},
    [GETADDRINFO] = {"getaddrinfo", NULL},
    [GETHOSTBYNAME] = {"gethostbyname", NULL},
    [GETHOSTBYNAME2] = {"gethostbyname2", NULL},
    [GETHOSTBYNAME_R] = {"gethostbyname_r", NULL},
    [GETHOSTBYNAME2_R] = {"gethostbyname2_r", NULL},
    [LONGJMP] = {"longjmp", NULL},
    [BSD_LONGJMP] = {"_longjmp", NULL},
    [SIGLONGJMP] = {"siglongjmp", NULL},
    [LONGJMP_CHK] = {"__longjmp_chk", NULL},
};
static bool originals_known;

/*
 * All of them are found at once, before the program has threads. Later another one could be
 * loading a library, and a lock against that would never be given back after fork.
 */
static void find_originals(void) {
    if (__atomic_load_n(&originals_known, __ATOMIC_ACQUIRE)) return;
    if (!rt_find_symbols(originals, HOOKS)) return;
    __atomic_store_n(&originals_known, true, __ATOMIC_RELEASE);
}

static void *find_original(hook which) {
    find_originals(); /* libraries that start before us can already call us */
    return __atomic_load_n(&originals[which].function, __ATOMIC_RELAXED);
}

/* ---- Talking to the tracer ---- */

static void call(rt_report what, uint64_t a, uint64_t b, uint64_t c) {
#if defined(__x86_64__)
    long result;
    register uint64_t r10 __asm__("r10") = b;
    register uint64_t r8 __asm__("r8") = c;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"((long)SYS_prctl), "D"((uint64_t)RT_REPORT), "S"((uint64_t)what),
                       "d"(a), "r"(r10), "r"(r8)
                     : "rcx", "r11", "memory");
    (void)result;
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

static bool is_same(const char *a, const char *b) {
    while (*a && *a == *b) a++, b++;
    return *a == *b;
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
    /* Somebody who was quicker than us can have made a copy, even of the text. */
    for (entry = &__environ ? __environ : NULL; entry && *entry;) {
        if (*entry != ours && !is_same(*entry, ours)) {
            entry++;
        } else if (original) {
            *entry++ = original;
        } else {
            for (char **p = entry; (p[0] = p[1]); p++) {
            }
        }
    }
}

static bool find_note(char **variables) {
    rt_library_note *found = NULL;
    for (; *variables && !found; variables++) found = note_before(*variables);
    if (!found) return false;
    __atomic_store_n(&note, found, __ATOMIC_RELEASE);
    remove_variable(found);
    return true;
}

/*
 * With glibc this comes before all other libraries, and before `environ` is set. musl knows no
 * such order and passes on nothing here, but has set `environ`.
 */
__attribute__((constructor)) static void start(int argc, char **argv, char **variables) {
    (void)argc;
    (void)argv;
    find_originals();
    if (note || (&__environ && __environ && find_note(__environ))) return;
    if (gnu_get_libc_version && find_note(variables)) return;
    __atomic_store_n(&note, &nobody, __ATOMIC_RELEASE);
}

static bool talks(void) {
    const rt_library_note *n = __atomic_load_n(&note, __ATOMIC_ACQUIRE);
    if (!n && &__environ && __environ) { /* others can start before us */
        find_note(__environ);
        n = note;
    }
    return n && !__atomic_load_n(&n->quiet, __ATOMIC_ACQUIRE);
}

/*
 * Asks every time, right before the call: since the last one another thread can have installed
 * a filter that ends the program for it.
 */
static void report(rt_report what, uint64_t a, uint64_t b, uint64_t c) {
    if (talks()) call(what, a, b, c);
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

/* Only for a C library without the function. */
static char *find_variable(const char *name) {
    char **entry = &__environ ? __atomic_load_n(&__environ, __ATOMIC_ACQUIRE) : NULL;
    for (char *e; entry && (e = __atomic_load_n(entry, __ATOMIC_ACQUIRE)); entry++) {
        size_t i = 0;
        while (name[i] && e[i] == name[i]) i++;
        if (i && !name[i] && e[i] == '=') return e + i + 1;
    }
    return NULL;
}

static char *look_up(hook which, const char *name) {
    char *(*function)(const char *) = find_original(which);
    char *value = function ? function(name) : find_variable(name);
    uint64_t key = 0xcbf29ce484222325u; /* FNV-1a */
    size_t length = 0;
    if (!talks()) return value;
    for (; name[length]; length++) key = (key ^ (unsigned char)name[length]) * 0x100000001b3u;
    key = (key ^ (value ? 1 : 2)) * 0x100000001b3u;
    key ^= key >> 32;
    if (length && is_news(key)) {
        bool harmless = rt_env_value_is_harmless(name, length);
        report(RT_REPORT_ENV, address(name), value != NULL, harmless ? address(value) : 0);
    }
    return value;
}

EXPORT char *getenv(const char *name) {
    return look_up(GETENV, name);
}

EXPORT char *secure_getenv(const char *name) {
    return look_up(SECURE_GETENV, name);
}

/* ---- Host names ---- */

#define BATCH 16

typedef struct lookup {
    uint64_t number; /* 0: nobody wants to hear of it */
    unsigned count;
    unsigned char addresses[BATCH][16];
} lookup;

/* A signal handler can come at any time, and never return. So the order matters. */
static __thread volatile rt_lookup_state state;
static __thread uint64_t lookups;

/* Inlined, so that the tracer sees the stack of the function that also calls the original. */
__attribute__((always_inline)) static inline void begin(lookup *l, const char *name) {
    l->count = 0;
    l->number = 0;
    /* One inside the other. If the last one is not above us on the stack, it was left. */
    if (state.running && address(l) < state.frame) return;
    l->number = ++lookups;
    state.frame = address(l);
    state.running = l->number;
    report(RT_REPORT_LOOKUP, address((const void *)&state), address(name), l->number);
}

static void flush(lookup *l) {
    if (l->count) report(RT_REPORT_FOUND, l->number, address(l->addresses), l->count);
    l->count = 0;
}

static void add(lookup *l, int family, const void *from) {
    const unsigned char *bytes = from;
    if (!l->number || !from || (family != AF_INET && family != AF_INET6)) return;
    unsigned char *to = l->addresses[l->count];
    unsigned start = family == AF_INET ? 12 : 0;
    for (unsigned i = 0; i < start; i++) to[i] = i < 10 ? 0 : 0xff;
    for (unsigned i = start; i < 16; i++) to[i] = bytes[i - start];
    if (++l->count == BATCH) flush(l);
}

static void end_number(uint64_t number, unsigned result) {
    state.result = result;
    state.ended = number;
    state.running = 0;
    report(RT_REPORT_LOOKUP_END, number, result, 0);
}

static void end(lookup *l, unsigned result) {
    if (!l->number || state.running != l->number) return;
    flush(l);
    end_number(l->number, result);
}

/*
 * Programs that lose patience leave a lookup from a signal handler, and what they do then is
 * not a part of it. The C library itself does not jump in there, so any jump leaves it.
 * The original is called last and not from here, as if we had not been there.
 */
static void leave_lookup(void) {
    if (state.running) end_number(state.running, RT_RESULT_ERROR);
}

#define JUMP(name, which)                                     \
    EXPORT void name(void *to, int value) {                   \
        void (*jump)(void *, int) = find_original(which);     \
        leave_lookup();                                       \
        if (!jump) __builtin_trap(); /* there is no return */ \
        jump(to, value);                                      \
    }

JUMP(longjmp, LONGJMP)
JUMP(_longjmp, BSD_LONGJMP)
JUMP(siglongjmp, SIGLONGJMP)
JUMP(__longjmp_chk, LONGJMP_CHK)

static rt_result to_result(int code) {
    switch (code) {
    case 0:
        return RT_RESULT_OK;
    case EAI_NONAME:
    case EAI_NODATA:
    case EAI_ADDRFAMILY:
        return RT_RESULT_MISSING;
    case EAI_AGAIN:
        return RT_RESULT_UNREACHABLE;
    default:
        return RT_RESULT_ERROR;
    }
}

EXPORT int getaddrinfo(const char *restrict node, const char *restrict service,
                       const struct addrinfo *restrict hints,
                       struct addrinfo **restrict result) {
    int (*original)(const char *, const char *, const struct addrinfo *, struct addrinfo **) =
        find_original(GETADDRINFO);
    lookup l;
    if (!original) return EAI_FAIL;
    begin(&l, hints && hints->ai_flags & AI_NUMERICHOST ? NULL : node);
    int code = original(node, service, hints, result);
    for (const struct addrinfo *a = code ? NULL : *result; a; a = a->ai_next) {
        if (a->ai_family == AF_INET) {
            add(&l, AF_INET, &((const struct sockaddr_in *)(const void *)a->ai_addr)->sin_addr);
        } else if (a->ai_family == AF_INET6) {
            add(&l, AF_INET6, &((const struct sockaddr_in6 *)(const void *)a->ai_addr)->sin6_addr);
        }
    }
    end(&l, to_result(code));
    return code;
}

/* What the older functions have in common. `error` is read only without a host, or NULL. */
static void end_with_host(lookup *l, const struct hostent *host, const int *from) {
    int error = host || !from ? NO_RECOVERY : *from;
    if (host) {
        for (char **a = host->h_addr_list; a && *a; a++) add(l, host->h_addrtype, *a);
        end(l, RT_RESULT_OK);
    } else if (error == HOST_NOT_FOUND || error == NO_DATA) {
        end(l, RT_RESULT_MISSING);
    } else {
        end(l, error == TRY_AGAIN ? RT_RESULT_UNREACHABLE : RT_RESULT_ERROR);
    }
}

static const int *last_error(void) {
    return __h_errno_location ? __h_errno_location() : NULL;
}

EXPORT struct hostent *gethostbyname(const char *name) {
    struct hostent *(*original)(const char *) = find_original(GETHOSTBYNAME);
    lookup l;
    if (!original) return NULL;
    begin(&l, name);
    struct hostent *host = original(name);
    end_with_host(&l, host, last_error());
    return host;
}

EXPORT struct hostent *gethostbyname2(const char *name, int family) {
    struct hostent *(*original)(const char *, int) = find_original(GETHOSTBYNAME2);
    lookup l;
    if (!original) return NULL;
    begin(&l, name);
    struct hostent *host = original(name, family);
    end_with_host(&l, host, last_error());
    return host;
}

EXPORT int gethostbyname_r(const char *restrict name, struct hostent *restrict host,
                           char *restrict buffer, size_t size, struct hostent **restrict result,
                           int *restrict error) {
    int (*original)(const char *, struct hostent *, char *, size_t, struct hostent **, int *) =
        find_original(GETHOSTBYNAME_R);
    lookup l;
    if (!original) return ENOSYS;
    begin(&l, name);
    int code = original(name, host, buffer, size, result, error);
    if (code == ERANGE) end(&l, RT_NO_RESULT);
    else end_with_host(&l, code ? NULL : *result, error);
    return code;
}

EXPORT int gethostbyname2_r(const char *restrict name, int family, struct hostent *restrict host,
                            char *restrict buffer, size_t size, struct hostent **restrict result,
                            int *restrict error) {
    int (*original)(const char *, int, struct hostent *, char *, size_t, struct hostent **,
                    int *) = find_original(GETHOSTBYNAME2_R);
    lookup l;
    if (!original) return ENOSYS;
    begin(&l, name);
    int code = original(name, family, host, buffer, size, result, error);
    if (code == ERANGE) end(&l, RT_NO_RESULT);
    else end_with_host(&l, code ? NULL : *result, error);
    return code;
}
