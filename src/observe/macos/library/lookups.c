/* Hooks for looking up host names. */
#include "address.h"
#include "library.h"
#include "support.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <string.h>

/* ---- Reporting ---- */

/* Addresses that were found, each once. */
typedef struct found {
    rt_scratch memory;
    const char **list; /* NULL if there is no memory */
    size_t count;
} found;

static void found_open(found *f, size_t most) {
    f->count = 0;
    f->list = NULL;
    if (rt_scratch_open(&f->memory)) {
        f->list = rt_scratch_alloc(&f->memory, (most + 1) * sizeof *f->list);
    }
    if (f->list) f->list[0] = NULL;
}

static void found_add(found *f, int family, const void *bytes) {
    rt_address address;
    if (!f->list || !rt_address_set(family, bytes, 0, &address)) return;
    char *text = rt_scratch_alloc(&f->memory, RT_ADDRESS_TEXT);
    if (!text) return;
    rt_address_text(&address, text);
    for (size_t i = 0; i < f->count; i++) {
        if (strcmp(f->list[i], text) == 0) return;
    }
    f->list[f->count++] = text;
    f->list[f->count] = NULL;
}

/* No name, or an address: nobody has to be asked. */
static bool is_name(const char *name) {
    struct in_addr address;
    return name && *name && !strchr(name, ':') && !inet_aton(name, &address);
}

static void report(const char *name, rt_result result, const char *const *addresses) {
    rt_event e;
    memset(&e, 0, sizeof e);
    e.type = RT_EVENT_NET;
    e.u.net.op = RT_NET_RESOLVE;
    e.u.net.result = result;
    e.u.net.host = name;
    e.u.net.addrs = addresses;
    rt_emit(&e);
}

/* ---- getaddrinfo ---- */

static rt_result result_of(int error) {
    switch (error) {
    case EAI_NONAME:
    case EAI_NODATA:
    case EAI_ADDRFAMILY: return RT_RESULT_MISSING;
    case EAI_AGAIN: return RT_RESULT_UNREACHABLE;
    default: return RT_RESULT_ERROR;
    }
}

static void report_addresses(const char *name, const struct addrinfo *all) {
    size_t count = 0;
    found f;
    for (const struct addrinfo *a = all; a; a = a->ai_next) count++;
    found_open(&f, count);
    for (const struct addrinfo *a = all; a; a = a->ai_next) {
        rt_address address;
        if (!a->ai_addr || !rt_address_read(a->ai_addr, a->ai_addrlen, &address)) continue;
        found_add(&f, address.wide ? AF_INET6 : AF_INET, address.bytes);
    }
    report(name, RT_RESULT_OK, f.list);
    rt_scratch_close(&f.memory);
}

static int hook_getaddrinfo(const char *name, const char *service, const struct addrinfo *hints,
                            struct addrinfo **out) {
    if (!rt_lookup_begin()) return getaddrinfo(name, service, hints, out);
    bool wanted = is_name(name) && !(hints && hints->ai_flags & AI_NUMERICHOST);
    void *mark = wanted ? rt_lost_unless_finished(RT_LOST_NET) : NULL;
    int rc = getaddrinfo(name, service, hints, out), saved = errno;
    rt_lookup_end();
    if (wanted && rc == 0) report_addresses(name, *out);
    else if (wanted) report(name, result_of(rc), NULL);
    rt_finished(mark);
    errno = saved;
    return rc;
}
RT_INTERPOSE(hook_getaddrinfo, getaddrinfo);

/* ---- The older functions ---- */

static rt_result result_of_host(int error) {
    switch (error) {
    case HOST_NOT_FOUND:
    case NO_DATA: return RT_RESULT_MISSING;
    case TRY_AGAIN: return RT_RESULT_UNREACHABLE;
    default: return RT_RESULT_ERROR;
    }
}

static void report_host(const char *name, const struct hostent *host) {
    size_t count = 0;
    found f;
    while (host->h_addr_list[count]) count++;
    found_open(&f, count);
    for (size_t i = 0; i < count; i++) found_add(&f, host->h_addrtype, host->h_addr_list[i]);
    report(name, RT_RESULT_OK, f.list);
    rt_scratch_close(&f.memory);
}

/* `error` is where the function leaves the reason if it returns NULL. */
#define HOST_HOOK(function, parameters, arguments, error)                            \
    static struct hostent *hook_##function parameters {                              \
        if (!rt_lookup_begin()) return function arguments;                           \
        bool wanted = is_name(name);                                                 \
        void *mark = wanted ? rt_lost_unless_finished(RT_LOST_NET) : NULL;           \
        struct hostent *host = function arguments;                                   \
        int saved = errno;                                                           \
        rt_lookup_end();                                                             \
        if (wanted && host) report_host(name, host);                                 \
        else if (wanted) report(name, result_of_host(error), NULL);                  \
        rt_finished(mark);                                                           \
        errno = saved;                                                               \
        return host;                                                                 \
    }                                                                                \
    RT_INTERPOSE(hook_##function, function)

HOST_HOOK(gethostbyname, (const char *name), (name), h_errno);
HOST_HOOK(gethostbyname2, (const char *name, int family), (name, family), h_errno);
HOST_HOOK(getipnodebyname, (const char *name, int family, int flags, int *why),
          (name, family, flags, why), *why);

/* ---- What we do not follow ---- */

/*
 * The answers of these arrive later, on other threads. And the frameworks of Apple can send
 * and receive without sockets, through a channel to the network card. A gap says so. The
 * types do not matter, all arguments are pointers or numbers. Weak, because some of these
 * are private or in a library that few programs load. Only what Apple's own frameworks call:
 * every hook makes all programs start later.
 */
#define UNSEEN(name)                                                                      \
    __attribute__((weak_import)) long unseen_##name(long, long, long, long, long, long,   \
                                                    long, long) __asm("_" #name);         \
    static long hook_##name(long a, long b, long c, long d, long e, long f, long g,       \
                            long h) {                                                     \
        if (rt_observing_network()) rt_report_lost(RT_LOST_NET);                          \
        return unseen_##name(a, b, c, d, e, f, g, h);                                     \
    }                                                                                     \
    RT_INTERPOSE(hook_##name, unseen_##name)

UNSEEN(getaddrinfo_async_start);
UNSEEN(DNSServiceGetAddrInfo);
UNSEEN(DNSServiceGetAddrInfoEx);
UNSEEN(dnssd_getaddrinfo_activate);
UNSEEN(os_channel_create_extended);
