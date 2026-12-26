/*
 * Hooks for looking up the addresses of host names. What such a function does itself is a part
 * of the lookup and not reported, except for the files it reads.
 */
#include "network.h"

#include <string.h>

#define MOST_NAME 255 /* a host name cannot be longer */

typedef void(CALLBACK *looked_up_routine)(DWORD error, DWORD size, WSAOVERLAPPED *o);

static INT(WSAAPI *get_w)(const wchar_t *name, const wchar_t *service, const ADDRINFOW *hints,
                          ADDRINFOW **result);
static INT(WSAAPI *get_a)(const char *name, const char *service, const ADDRINFOA *hints,
                          ADDRINFOA **result);
static INT(WSAAPI *get_ex_w)(const wchar_t *name, const wchar_t *service, DWORD space,
                             GUID *provider, const ADDRINFOEXW *hints, ADDRINFOEXW **result,
                             struct timeval *timeout, WSAOVERLAPPED *o, looked_up_routine done,
                             HANDLE *cancel);
static INT(WSAAPI *get_ex_a)(const char *name, const char *service, DWORD space, GUID *provider,
                             const ADDRINFOEXA *hints, ADDRINFOEXA **result,
                             struct timeval *timeout, WSAOVERLAPPED *o, looked_up_routine done,
                             HANDLE *cancel);
static INT(WSAAPI *get_ex_result)(WSAOVERLAPPED *o);
static HOSTENT *(WSAAPI *by_name)(const char *name);

/* ---- Reporting ---- */

/* Uses the buffers of an rt_paths: `first` for addresses, `second` for the name. */
typedef struct answer {
    rt_paths *p;
    DWORD error; /* the last error of the program */
    size_t count;
    size_t used;
} answer;

#define MOST_ADDRESSES 1000

static const char **list_of(answer *a) {
    return (const char **)(void *)a->p->object.space;
}

static bool is_number(const wchar_t *name) {
    const wchar_t *end;
    unsigned char address[16];
    return (rt_nt.parse_ipv4 && NT_SUCCESS(rt_nt.parse_ipv4(name, FALSE, &end, address)) &&
            !*end) ||
           (rt_nt.parse_ipv6 && NT_SUCCESS(rt_nt.parse_ipv6(name, &end, address)) &&
            (!*end || *end == L'%'));
}

/* Returns false if this is not a lookup, or the part of one. Otherwise finish must follow. */
static bool begin(answer *a, const wchar_t *name, int flags) {
    memset(a, 0, sizeof *a);
    a->error = GetLastError();
    if (rt_network_is_quiet() || !name || !*name || flags & AI_NUMERICHOST || is_number(name)) {
        return false;
    }
    a->p = rt_paths_take();
    if (!a->p) {
        rt_log_gap(RT_GAP_DROPPED, RT_LOST_NET);
        return false;
    }
    rt_utf8(a->p->second, name, wcsnlen(name, MOST_NAME));
    return true;
}

static bool begin_narrow(answer *a, const char *name, int flags) {
    wchar_t wide[MOST_NAME + 1];
    const DWORD error = GetLastError();
    int n = name ? MultiByteToWideChar(CP_ACP, 0, name, (int)strnlen(name, MOST_NAME), wide,
                                       MOST_NAME)
                 : 0;
    wide[n] = L'\0';
    SetLastError(error);
    return begin(a, wide, flags);
}

static void add(answer *a, const struct sockaddr *address, size_t length) {
    char *text = a->p->first + a->used;
    const char **list = list_of(a);
    if (!address || a->count == MOST_ADDRESSES || !rt_ip_text(text, address, length)) return;
    for (size_t i = 0; i < a->count; i++) {
        if (strcmp(list[i], text) == 0) return;
    }
    list[a->count++] = text;
    a->used += strlen(text) + 1;
}

/* The list of addresses has four types that differ only in what does not matter here. */
#define ADD_ALL(a, type, list)                                                                     \
    for (const type *at_ = (list); at_; at_ = at_->ai_next) add(a, at_->ai_addr, at_->ai_addrlen)

static rt_result result_of(DWORD code) {
    switch (code) {
    case NO_ERROR:
        return RT_RESULT_OK;
    case WSAHOST_NOT_FOUND:
    case WSANO_DATA:
        return RT_RESULT_MISSING;
    case WSATRY_AGAIN:
        return RT_RESULT_UNREACHABLE;
    default:
        return RT_RESULT_ERROR;
    }
}

static void finish(answer *a, DWORD code) {
    rt_event e;
    memset(&e, 0, sizeof e);
    e.type = RT_EVENT_NET;
    e.proc = GetCurrentProcessId();
    e.time_us = rt_log_now();
    e.u.net.op = RT_NET_RESOLVE;
    e.u.net.result = result_of(code);
    e.u.net.host = a->p->second;
    if (a->count) {
        list_of(a)[a->count] = NULL;
        e.u.net.addrs = list_of(a);
    }
    rt_log_event(&e);
    rt_paths_give(a->p);
    SetLastError(a->error);
}

/* ---- Lookups that wait ---- */

static INT WSAAPI on_get_w(const wchar_t *name, const wchar_t *service, const ADDRINFOW *hints,
                           ADDRINFOW **result) {
    answer a;
    void *old = rt_thread_enter(RT_NETWORK);
    INT code = get_w(name, service, hints, result);
    rt_thread_leave(old);
    if (begin(&a, name, hints ? hints->ai_flags : 0)) {
        if (!code) ADD_ALL(&a, ADDRINFOW, *result);
        finish(&a, (DWORD)code);
    }
    return code;
}

static INT WSAAPI on_get_a(const char *name, const char *service, const ADDRINFOA *hints,
                           ADDRINFOA **result) {
    answer a;
    void *old = rt_thread_enter(RT_NETWORK);
    INT code = get_a(name, service, hints, result);
    rt_thread_leave(old);
    if (begin_narrow(&a, name, hints ? hints->ai_flags : 0)) {
        if (!code) ADD_ALL(&a, ADDRINFOA, *result);
        finish(&a, (DWORD)code);
    }
    return code;
}

/* Knows only IPv4. */
static HOSTENT *WSAAPI on_by_name(const char *name) {
    answer a;
    void *old = rt_thread_enter(RT_NETWORK);
    HOSTENT *found = by_name(name);
    rt_thread_leave(old);
    if (begin_narrow(&a, name, 0)) {
        for (int i = 0; found && found->h_addrtype == AF_INET && found->h_addr_list[i]; i++) {
            struct sockaddr_in address;
            memset(&address, 0, sizeof address);
            address.sin_family = AF_INET;
            memcpy(&address.sin_addr, found->h_addr_list[i], sizeof address.sin_addr);
            add(&a, (const void *)&address, sizeof address);
        }
        finish(&a, found ? NO_ERROR : a.error);
    }
    return found;
}

/* ---- Lookups that do not ---- */

#define MOST_LOOKUPS 256

#define FREE 0
#define BUSY 1 /* somebody is writing or reading it */
#define READY 2

typedef struct lookup {
    volatile LONG state;
    const WSAOVERLAPPED *overlapped;
    ADDRINFOEXW **result;
    looked_up_routine done; /* what the program wants to be called, or NULL: then it will ask */
    wchar_t name[MOST_NAME + 1];
} lookup;

static lookup lookups[MOST_LOOKUPS];

static bool take_lookup(const WSAOVERLAPPED *o, bool asked, lookup *out) {
    for (int i = 0; i < MOST_LOOKUPS; i++) {
        lookup *l = &lookups[i];
        if (l->state != READY || l->overlapped != o || (asked && l->done) ||
            InterlockedCompareExchange(&l->state, BUSY, READY) != READY) {
            continue;
        }
        *out = *l;
        InterlockedExchange(&l->state, FREE);
        return true;
    }
    return false;
}

static bool add_lookup(const wchar_t *name, const WSAOVERLAPPED *o, ADDRINFOEXW **result,
                       looked_up_routine done) {
    lookup old;
    take_lookup(o, true, &old); /* the program has never asked */
    for (int i = 0; i < MOST_LOOKUPS; i++) {
        lookup *l = &lookups[i];
        if (l->state != FREE || InterlockedCompareExchange(&l->state, BUSY, FREE) != FREE) continue;
        size_t n = wcsnlen(name, MOST_NAME);
        memcpy(l->name, name, n * sizeof *name);
        l->name[n] = L'\0';
        l->overlapped = o;
        l->result = result;
        l->done = done;
        InterlockedExchange(&l->state, READY);
        return true;
    }
    return false;
}

static void report_lookup(const lookup *l, DWORD code) {
    answer a;
    if (!begin(&a, l->name, 0)) return;
    if (!code) ADD_ALL(&a, ADDRINFOEXW, *l->result);
    finish(&a, code);
}

static void CALLBACK on_looked_up(DWORD error, DWORD size, WSAOVERLAPPED *o) {
    lookup l;
    if (!take_lookup(o, false, &l)) return; /* cannot be: nobody else takes those with a routine */
    report_lookup(&l, error);
    l.done(error, size, o);
}

static INT WSAAPI on_get_ex_result(WSAOVERLAPPED *o) {
    INT code = get_ex_result(o);
    lookup l;
    if (code != WSAEINPROGRESS && code != WSA_IO_INCOMPLETE && code != WSA_IO_PENDING &&
        take_lookup(o, true, &l)) {
        report_lookup(&l, (DWORD)code);
    }
    return code;
}

static INT WSAAPI on_get_ex_w(const wchar_t *name, const wchar_t *service, DWORD space,
                              GUID *provider, const ADDRINFOEXW *hints, ADDRINFOEXW **result,
                              struct timeval *timeout, WSAOVERLAPPED *o, looked_up_routine done,
                              HANDLE *cancel) {
    const int flags = hints ? hints->ai_flags : 0;
    answer a;
    lookup l;
    bool added = o && name && !rt_network_is_quiet() && add_lookup(name, o, result, done);
    void *old = rt_thread_enter(RT_NETWORK);
    INT code = get_ex_w(name, service, space, provider, hints, result, timeout, o,
                        added && done ? on_looked_up : done, cancel);
    rt_thread_leave(old);
    if (code == WSA_IO_PENDING) {
        if (!added && name && !rt_network_is_quiet()) rt_log_gap(RT_GAP_DROPPED, RT_LOST_NET);
        return code;
    }
    if (added) take_lookup(o, false, &l); /* it did not have to wait, so nobody is called */
    if (begin(&a, name, flags)) {
        if (!code) ADD_ALL(&a, ADDRINFOEXW, *result);
        finish(&a, (DWORD)code);
    }
    return code;
}

/* This one always waits. */
static INT WSAAPI on_get_ex_a(const char *name, const char *service, DWORD space, GUID *provider,
                              const ADDRINFOEXA *hints, ADDRINFOEXA **result,
                              struct timeval *timeout, WSAOVERLAPPED *o, looked_up_routine done,
                              HANDLE *cancel) {
    answer a;
    void *old = rt_thread_enter(RT_NETWORK);
    INT code = get_ex_a(name, service, space, provider, hints, result, timeout, o, done, cancel);
    rt_thread_leave(old);
    if (begin_narrow(&a, name, hints ? hints->ai_flags : 0)) {
        if (!code) ADD_ALL(&a, ADDRINFOEXA, *result);
        finish(&a, (DWORD)code);
    }
    return code;
}

/* ---- */

static const rt_late_hook names[] = {
    {"GetAddrInfoW", (void **)&get_w, on_get_w},
    {"getaddrinfo", (void **)&get_a, on_get_a},
    {"GetAddrInfoExW", (void **)&get_ex_w, on_get_ex_w},
    {"GetAddrInfoExA", (void **)&get_ex_a, on_get_ex_a},
    {"GetAddrInfoExOverlappedResult", (void **)&get_ex_result, on_get_ex_result},
    {"gethostbyname", (void **)&by_name, on_by_name},
};
rt_late_library rt_lookups = {L"ws2_32.dll", names, sizeof names / sizeof *names, RT_LOST_NET,
                              NULL};
