/*
 * Hooks for connections, open ports and datagrams. Programs reach the network through
 * ws2_32.dll, which is there only if they need it. Two functions are not in it: programs ask
 * a socket for ConnectEx and WSASendMsg, and get ours.
 *
 * A connection can take a while. The program asks for the outcome in one of many ways, and
 * all of them are hooked: we never ask for an error ourselves, because it is given only once.
 */
#include "network.h"

#include "detours.h"

#include <afunix.h>
#include <mswsock.h>
#include <stddef.h>
#include <string.h>

typedef LPWSAOVERLAPPED_COMPLETION_ROUTINE completion_routine;

/* The functions as they were. */
static struct {
    int(WSAAPI *connect)(SOCKET s, const struct sockaddr *to, int length);
    int(WSAAPI *wsa_connect)(SOCKET s, const struct sockaddr *to, int length, WSABUF *sent,
                             WSABUF *received, QOS *sending, QOS *receiving);
    BOOL(WSAAPI *connect_by_name_w)(SOCKET s, wchar_t *host, wchar_t *service, DWORD *local_length,
                                    struct sockaddr *local, DWORD *remote_length,
                                    struct sockaddr *remote, const struct timeval *timeout,
                                    WSAOVERLAPPED *reserved);
    BOOL(WSAAPI *connect_by_name_a)(SOCKET s, const char *host, const char *service,
                                    DWORD *local_length, struct sockaddr *local,
                                    DWORD *remote_length, struct sockaddr *remote,
                                    const struct timeval *timeout, WSAOVERLAPPED *reserved);
    BOOL(WSAAPI *connect_by_list)(SOCKET s, SOCKET_ADDRESS_LIST *list, DWORD *local_length,
                                  struct sockaddr *local, DWORD *remote_length,
                                  struct sockaddr *remote, const struct timeval *timeout,
                                  WSAOVERLAPPED *reserved);
    int(WSAAPI *bind)(SOCKET s, const struct sockaddr *at, int length);
    int(WSAAPI *listen)(SOCKET s, int backlog);
    int(WSAAPI *sendto)(SOCKET s, const char *data, int size, int flags, const struct sockaddr *to,
                        int length);
    int(WSAAPI *wsa_sendto)(SOCKET s, WSABUF *data, DWORD count, DWORD *sent, DWORD flags,
                            const struct sockaddr *to, int length, WSAOVERLAPPED *o,
                            completion_routine done);
    int(WSAAPI *sendmsg)(SOCKET s, WSAMSG *message, DWORD flags, DWORD *sent, WSAOVERLAPPED *o,
                         completion_routine done);
    int(WSAAPI *getsockopt)(SOCKET s, int level, int name, char *value, int *size);
    int(WSAAPI *setsockopt)(SOCKET s, int level, int name, const char *value, int size);
    int(WSAAPI *closesocket)(SOCKET s);
    int(WSAAPI *ioctl)(SOCKET s, DWORD code, void *in, DWORD in_size, void *out, DWORD out_size,
                       DWORD *returned, WSAOVERLAPPED *o, completion_routine done);
    int(WSAAPI *enum_events)(SOCKET s, WSAEVENT event, WSANETWORKEVENTS *events);
    BOOL(WSAAPI *overlapped_result)(SOCKET s, WSAOVERLAPPED *o, DWORD *size, BOOL wait,
                                    DWORD *flags);
    int(WSAAPI *getsockname)(SOCKET s, struct sockaddr *name, int *length);
    int(WSAAPI *getpeername)(SOCKET s, struct sockaddr *name, int *length);
} ws;

/* What programs get from WSAIoctl. */
static BOOL(PASCAL *connect_ex)(SOCKET s, const struct sockaddr *to, int length, void *data,
                                DWORD size, DWORD *sent, OVERLAPPED *o);
static int(PASCAL *sendmsg_ex)(SOCKET s, WSAMSG *message, DWORD flags, DWORD *sent,
                               WSAOVERLAPPED *o, completion_routine done);

/* ---- Reporting ---- */

/* `error` is what WSAGetLastError says. */
static rt_result result_of(DWORD error) {
    switch (error) {
    case NO_ERROR:
        return RT_RESULT_OK;
    case WSAECONNREFUSED:
        return RT_RESULT_REFUSED;
    case WSAETIMEDOUT:
        return RT_RESULT_TIMEOUT;
    case WSAENETUNREACH:
    case WSAEHOSTUNREACH:
    case WSAENETDOWN:
    case WSAEHOSTDOWN:
    case WSAEADDRNOTAVAIL:
    case WSATRY_AGAIN:
        return RT_RESULT_UNREACHABLE;
    case WSAEACCES:
        return RT_RESULT_DENIED;
    case WSAEADDRINUSE:
        return RT_RESULT_IN_USE;
    case WSAHOST_NOT_FOUND:
    case WSANO_DATA:
        return RT_RESULT_MISSING;
    default:
        return RT_RESULT_ERROR;
    }
}

/* The same for the status of an overlapped call. */
static rt_result result_of_status(NTSTATUS status) {
    if (NT_SUCCESS(status)) return RT_RESULT_OK;
    switch (status) {
    case STATUS_CONNECTION_REFUSED:
        return RT_RESULT_REFUSED;
    case STATUS_IO_TIMEOUT:
        return RT_RESULT_TIMEOUT;
    case STATUS_NETWORK_UNREACHABLE:
    case STATUS_HOST_UNREACHABLE:
    case STATUS_PROTOCOL_UNREACHABLE:
    case STATUS_PORT_UNREACHABLE:
    case STATUS_INVALID_ADDRESS_COMPONENT:
        return RT_RESULT_UNREACHABLE;
    case STATUS_ACCESS_DENIED:
        return RT_RESULT_DENIED;
    case STATUS_ADDRESS_ALREADY_EXISTS:
    case STATUS_ADDRESS_ALREADY_ASSOCIATED:
        return RT_RESULT_IN_USE;
    default:
        return RT_RESULT_ERROR;
    }
}

static rt_event new_event(uint64_t time, rt_net_op op, rt_net_proto proto, rt_result result) {
    rt_event e;
    memset(&e, 0, sizeof e);
    e.type = RT_EVENT_NET;
    e.proc = GetCurrentProcessId();
    e.time_us = time;
    e.u.net.op = op;
    e.u.net.proto = proto;
    e.u.net.result = result;
    return e;
}

/* Puts the absolute path of a unix socket into p->first and p->wide. */
static bool path_of_socket(rt_paths *p, const struct sockaddr *address, size_t length) {
    const size_t start = offsetof(SOCKADDR_UN, sun_path);
    const char *path = (const char *)address + start;
    wchar_t given[UNIX_PATH_MAX + 1];
    UNICODE_STRING name;
    if (address->sa_family != AF_UNIX || length <= start || !path[0]) return false;
    size_t most = length - start < UNIX_PATH_MAX ? length - start : UNIX_PATH_MAX;
    int units = MultiByteToWideChar(CP_UTF8, 0, path, (int)strnlen(path, most), given,
                                    UNIX_PATH_MAX);
    given[units] = L'\0';
    DWORD full = units ? GetFullPathNameW(given, RT_PATH_UNITS, p->object.text, NULL) : 0;
    name.Buffer = p->object.text;
    name.Length = name.MaximumLength = (USHORT)(full * sizeof(wchar_t));
    if (!full || full >= RT_PATH_UNITS || !rt_path_of_dos_name(p, &name)) return false;
    rt_utf8(p->first, p->wide, p->length);
    return true;
}

/*
 * `a` is NULL if nobody knows the address. If `place` is not NULL, this is something that is
 * going on now, and the event can be switched off again there.
 */
static void write_event(uint64_t time, rt_net_op op, rt_net_proto proto, rt_result result,
                        const struct sockaddr *a, size_t length, void **place) {
    char text[RT_IP_TEXT];
    rt_event e = new_event(time, op, proto, result);
    rt_paths *p = NULL;
    if (a && rt_ip_text(text, a, length)) {
        e.u.net.addr = text;
        e.u.net.port = rt_ip_port(a);
    } else if (a && proto == RT_PROTO_UNIX && (p = rt_paths_take()) != NULL &&
               path_of_socket(p, a, length)) {
        e.u.net.addr = p->first;
        /* Windows has no error of its own for this. */
        if (op == RT_NET_CONNECT && result != RT_RESULT_OK && result != RT_RESULT_PENDING &&
            rt_path_look(p) == RT_EXISTED_NO) {
            e.u.net.result = RT_RESULT_MISSING;
        }
    }
    if (place) {
        *place = rt_log_reserve(&e);
        if (*place) rt_segment_switch_on(*place, time);
    } else {
        rt_log_event(&e);
    }
    if (p) rt_paths_give(p);
}

static void report(uint64_t time, rt_net_op op, rt_net_proto proto, rt_result result,
                   const struct sockaddr *a, size_t length) {
    write_event(time, op, proto, result, a, length, NULL);
}

/* ---- Sockets ---- */

/* Returns false if this is not a socket. The answer comes from inside of the process. */
static bool type_of(SOCKET s, int *type) {
    int size = sizeof *type;
    return ws.getsockopt(s, SOL_SOCKET, SO_TYPE, (char *)type, &size) == 0;
}

static rt_net_proto proto_of(int family, int type) {
    if (family == AF_UNIX) return RT_PROTO_UNIX;
    if (family != AF_INET && family != AF_INET6) return RT_PROTO_OTHER;
    return type == SOCK_STREAM ? RT_PROTO_TCP : type == SOCK_DGRAM ? RT_PROTO_UDP : RT_PROTO_OTHER;
}

/*
 * Neither question takes anything away from the program. The first one is the better one:
 * getpeername knows the address while the socket is still connecting, and does not know it
 * after ConnectEx.
 */
static bool is_connected(SOCKET s) {
    rt_address peer;
    int length = sizeof peer, size = sizeof(DWORD);
    DWORD seconds = MAXDWORD;
    if (ws.getsockopt(s, SOL_SOCKET, SO_CONNECT_TIME, (char *)&seconds, &size) == 0) {
        return seconds != MAXDWORD;
    }
    return ws.getpeername(s, &peer.any, &length) == 0;
}

/* ---- Connections that take a while ---- */

#define MOST_WAITING 2048

#define FREE 0
#define BUSY 1 /* somebody is writing or reading it */
#define READY 2

typedef struct waiting {
    volatile LONG state;
    SOCKET socket;
    const void *overlapped; /* of ConnectEx, else NULL */
    bool pending;           /* the function has returned, and the program knows it must wait */
    uint64_t time;
    rt_net_proto proto;
    size_t length;
    rt_address to;
} waiting;

static waiting all[MOST_WAITING];
static volatile LONG waiting_count; /* nearly always 0, and then nothing has to be looked up */
static volatile LONG waiting_end;   /* nothing has ever been at this place or behind it */

/* Returns false if there are too many. */
static bool add_waiting(const waiting *what) {
    for (LONG i = 0; i < MOST_WAITING; i++) {
        waiting *w = &all[i];
        if (w->state != FREE || InterlockedCompareExchange(&w->state, BUSY, FREE) != FREE) continue;
        w->socket = what->socket;
        w->overlapped = what->overlapped;
        w->pending = false;
        w->time = what->time;
        w->proto = what->proto;
        w->length = what->length;
        w->to = what->to;
        for (LONG last = waiting_end; last <= i; last = waiting_end) {
            InterlockedCompareExchange(&waiting_end, i + 1, last);
        }
        InterlockedIncrement(&waiting_count);
        InterlockedExchange(&w->state, READY);
        return true;
    }
    return false;
}

/* By `overlapped`, or if that is NULL, by its socket. */
static bool is_wanted(const waiting *w, SOCKET s, const void *overlapped) {
    return overlapped ? w->overlapped == overlapped : w->socket == s;
}

static waiting *find_waiting(SOCKET s, const void *overlapped) {
    if (!waiting_count) return NULL;
    for (LONG i = 0; i < waiting_end; i++) {
        if (all[i].state == READY && is_wanted(&all[i], s, overlapped)) return &all[i];
    }
    return NULL;
}

/* Only one thread gets it, so that the outcome is reported once. */
static bool take_waiting(SOCKET s, const void *overlapped, waiting *out) {
    waiting *w = find_waiting(s, overlapped);
    if (!w || InterlockedCompareExchange(&w->state, BUSY, READY) != READY) return false;
    bool same = is_wanted(w, s, overlapped);
    if (same) {
        *out = *w;
        InterlockedDecrement(&waiting_count);
    }
    InterlockedExchange(&w->state, same ? FREE : READY);
    return same;
}

static void settle(const waiting *w, rt_result result) {
    uint64_t now = rt_log_now();
    /* It must not come before the event that says that it takes a while. */
    if (now <= w->time) now = w->time + 1;
    report(now, RT_NET_CONNECT, w->proto, result, &w->to.any, w->length);
}

/* The program has asked the socket how it is, and this was the answer. */
static void on_answer(SOCKET s, DWORD answer) {
    waiting w;
    if (!waiting_count) return;
    DWORD error = GetLastError();
    bool unknown = answer == WSAEWOULDBLOCK || answer == WSAEINPROGRESS || answer == WSAEALREADY;
    /* That there was no error so far does not mean that it is connected. */
    if (!unknown && find_waiting(s, NULL) && (answer || is_connected(s)) &&
        take_waiting(s, NULL, &w)) {
        settle(&w, result_of(answer));
    }
    SetLastError(error);
}

/* The program has learned that something is finished. It may be anything, not only a connection. */
static void on_completed(const void *overlapped, NTSTATUS status) {
    waiting w;
    if (!waiting_count || !overlapped || status == STATUS_PENDING) return;
    DWORD error = GetLastError();
    /* If the program has given up, nobody will ever know the outcome. */
    if (take_waiting(INVALID_SOCKET, overlapped, &w) && status != STATUS_CANCELLED) {
        settle(&w, result_of_status(status));
    }
    SetLastError(error);
}

/* ---- Datagrams ---- */

static rt_seen contacts;

/* What follows the address in the structure can be anything. */
static uint64_t hash_contact(rt_net_proto proto, rt_result result, const struct sockaddr *to,
                             size_t length) {
    const rt_address *a = (const void *)to;
    const int about[] = {proto, result};
    uint64_t hash = rt_hash(RT_HASH_START, about, sizeof about);
    if (to->sa_family == AF_INET && length >= sizeof a->ipv4) {
        return rt_hash(hash, to, offsetof(struct sockaddr_in, sin_zero));
    }
    if (to->sa_family == AF_INET6 && length >= offsetof(struct sockaddr_in6, sin6_scope_id)) {
        hash = rt_hash(hash, to, offsetof(struct sockaddr_in6, sin6_flowinfo));
        return rt_hash(hash, &a->ipv6.sin6_addr, sizeof a->ipv6.sin6_addr);
    }
    return rt_hash(hash, to, length);
}

/* Once for every address and result. */
static void contact(rt_net_proto proto, rt_result result, const struct sockaddr *to,
                    size_t length) {
    if (rt_first_time(&contacts, hash_contact(proto, result, to, length))) {
        report(rt_log_now(), RT_NET_CONNECT, proto, result, to, length);
    }
}

/* Whom a datagram is for. The length is 0 if there is no address to speak of. */
typedef struct target {
    rt_address to;
    size_t length;
} target;

/*
 * This has to happen before the datagram is sent: afterwards another thread can hear that it is
 * gone, and free the memory with the address.
 */
static void read_target(target *t, const struct sockaddr *to, int length) {
    t->length = 0;
    if (!to || length < (int)sizeof to->sa_family || length > (int)sizeof t->to ||
        rt_network_is_quiet()) {
        return;
    }
    __try {
        memcpy(&t->to, to, (size_t)length);
        t->length = (size_t)length;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        /* The function will say so. */
    }
}

static void read_target_of(target *t, const WSAMSG *message) {
    const struct sockaddr *to = NULL;
    int length = 0;
    __try {
        if (message) {
            to = message->name;
            length = message->namelen;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        to = NULL;
    }
    read_target(t, to, length);
}

/* Whether it arrives is not known, only that it was sent. */
static void sent_to(SOCKET s, const target *t, bool ok) {
    const DWORD error = GetLastError();
    const struct sockaddr *to = &t->to.any;
    int type;
    if (!t->length || (!ok && (error == WSAEFAULT || error == WSAEWOULDBLOCK))) return;
    const rt_result result = result_of(ok || error == WSA_IO_PENDING ? NO_ERROR : error);
    /* This is the way of nearly every datagram. */
    if (rt_has_seen(&contacts, hash_contact(RT_PROTO_UDP, result, to, t->length))) return;
    /* For a connection the address means nothing. */
    if (type_of(s, &type) && type != SOCK_STREAM) {
        contact(proto_of(to->sa_family, type), result, to, t->length);
    }
    SetLastError(error);
}

static int WSAAPI on_sendto(SOCKET s, const char *data, int size, int flags,
                            const struct sockaddr *to, int length) {
    target t;
    read_target(&t, to, length);
    int result = ws.sendto(s, data, size, flags, to, length);
    sent_to(s, &t, result != SOCKET_ERROR);
    return result;
}

static int WSAAPI on_wsa_sendto(SOCKET s, WSABUF *data, DWORD count, DWORD *sent, DWORD flags,
                                const struct sockaddr *to, int length, WSAOVERLAPPED *o,
                                completion_routine done) {
    target t;
    read_target(&t, to, length);
    int result = ws.wsa_sendto(s, data, count, sent, flags, to, length, o, done);
    sent_to(s, &t, result == 0);
    return result;
}

static int WSAAPI on_sendmsg(SOCKET s, WSAMSG *message, DWORD flags, DWORD *sent, WSAOVERLAPPED *o,
                             completion_routine done) {
    target t;
    read_target_of(&t, message);
    int result = ws.sendmsg(s, message, flags, sent, o, done);
    sent_to(s, &t, result == 0);
    return result;
}

static int PASCAL on_sendmsg_ex(SOCKET s, WSAMSG *message, DWORD flags, DWORD *sent,
                                WSAOVERLAPPED *o, completion_routine done) {
    target t;
    read_target_of(&t, message);
    int result = sendmsg_ex(s, message, flags, sent, o, done);
    sent_to(s, &t, result == 0);
    return result;
}

/* ---- Connecting ---- */

typedef struct attempt {
    bool ignored;
    bool stream;
    bool added; /* to the list of those that take a while */
    bool again; /* one was under way already */
    void *place; /* of the event that says that it takes a while */
    waiting about;
} attempt;

/*
 * Another thread can learn the outcome before the function returns, so the connection has to
 * be in the list by then. And if the program is ended while it waits in here, that is what
 * people want to know.
 */
static void begin(attempt *a, SOCKET s, const struct sockaddr *to, int length, OVERLAPPED *o) {
    const DWORD error = GetLastError();
    waiting *about = &a->about, old;
    int type = 0;
    memset(a, 0, sizeof *a);
    a->ignored = true;
    if (rt_network_is_quiet() || !to || length < (int)sizeof to->sa_family ||
        length > (int)sizeof about->to) {
        return;
    }
    __try {
        memcpy(&about->to, to, (size_t)length);
        /* Without a family the socket forgets the address it had. */
        a->ignored = about->to.any.sa_family == AF_UNSPEC || !type_of(s, &type);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        /* The function will say so. */
    }
    if (!a->ignored) {
        a->stream = type == SOCK_STREAM;
        about->socket = s;
        about->overlapped = o;
        about->length = (size_t)length;
        about->proto = proto_of(about->to.any.sa_family, type);
        about->time = rt_log_now();
        a->again = a->stream && !o && find_waiting(s, NULL);
        if (a->stream && !a->again) {
            take_waiting(s, NULL, &old); /* nobody has told us that this one was closed */
            a->added = add_waiting(about);
            write_event(about->time, RT_NET_CONNECT, about->proto, RT_RESULT_PENDING,
                        &about->to.any, about->length, &a->place);
        }
    }
    SetLastError(error);
}

static void end(attempt *a, bool ok) {
    const DWORD error = GetLastError(), outcome = ok ? NO_ERROR : error;
    const waiting *about = &a->about;
    waiting w, *own;
    if (a->ignored) return;
    if (!a->stream) {
        contact(about->proto, result_of(outcome), &about->to.any, about->length);
    } else if (outcome == WSAEWOULDBLOCK || outcome == WSA_IO_PENDING) {
        /* The one before has failed, nobody has asked why, and this is a new one. */
        if (a->again && take_waiting(about->socket, NULL, &w)) add_waiting(about);
        if (!a->place) {
            report(about->time, RT_NET_CONNECT, about->proto, RT_RESULT_PENDING, &about->to.any,
                   about->length);
        }
        a->place = NULL; /* it stays */
        if ((own = find_waiting(about->socket, about->overlapped)) != NULL) own->pending = true;
    } else if (outcome == WSAEISCONN) {
        if (take_waiting(about->socket, NULL, &w) && a->again) settle(&w, RT_RESULT_OK);
    } else if (!a->again || (outcome != WSAEALREADY && outcome != WSAEINVAL)) {
        /* If it is not in the list any more, another thread was faster. */
        bool taken = take_waiting(about->socket, about->overlapped, &w);
        if (taken || !(a->added || a->again)) settle(taken ? &w : about, result_of(outcome));
    }
    if (a->place) rt_segment_switch_off(a->place);
    SetLastError(error);
}

static int WSAAPI on_connect(SOCKET s, const struct sockaddr *to, int length) {
    attempt a;
    begin(&a, s, to, length, NULL);
    int result = ws.connect(s, to, length);
    end(&a, result == 0);
    return result;
}

static int WSAAPI on_wsa_connect(SOCKET s, const struct sockaddr *to, int length, WSABUF *sent,
                                 WSABUF *received, QOS *sending, QOS *receiving) {
    attempt a;
    begin(&a, s, to, length, NULL);
    int result = ws.wsa_connect(s, to, length, sent, received, sending, receiving);
    end(&a, result == 0);
    return result;
}

static BOOL PASCAL on_connect_ex(SOCKET s, const struct sockaddr *to, int length, void *data,
                                 DWORD size, DWORD *sent, OVERLAPPED *o) {
    attempt a;
    begin(&a, s, to, length, o);
    BOOL ok = connect_ex(s, to, length, data, size, sent, o);
    end(&a, ok);
    return ok;
}

/* ---- Connecting by name ---- */

#define MOST_NAME 255 /* a host name cannot be longer */

/* The lookup and all attempts happen inside, so there is one event for all of it. */
static void report_named(const wchar_t *host, const wchar_t *service, bool ok,
                         const rt_address *remote, DWORD length) {
    const DWORD error = GetLastError();
    char name[RT_UTF8_SIZE(MOST_NAME)], text[RT_IP_TEXT];
    if (rt_network_is_quiet() || !host) return;
    rt_event e = new_event(rt_log_now(), RT_NET_CONNECT, RT_PROTO_TCP,
                           result_of(ok ? NO_ERROR : error));
    rt_utf8(name, host, wcsnlen(host, MOST_NAME));
    e.u.net.host = name;
    if (ok && rt_ip_text(text, &remote->any, length)) {
        e.u.net.addr = text;
        e.u.net.port = rt_ip_port(&remote->any);
    } else if (service) {
        unsigned long port = wcstoul(service, NULL, 10);
        e.u.net.port = port <= 65535 ? (int)port : 0;
    }
    rt_log_event(&e);
    SetLastError(error);
}

static BOOL WSAAPI on_connect_by_name_w(SOCKET s, wchar_t *host, wchar_t *service,
                                        DWORD *local_length, struct sockaddr *local,
                                        DWORD *remote_length, struct sockaddr *remote,
                                        const struct timeval *timeout, WSAOVERLAPPED *reserved) {
    rt_address own;
    DWORD own_length = sizeof own;
    if (!remote || !remote_length) {
        remote = &own.any;
        remote_length = &own_length;
    }
    void *old = rt_thread_enter(RT_NETWORK);
    BOOL ok = ws.connect_by_name_w(s, host, service, local_length, local, remote_length, remote,
                                   timeout, reserved);
    rt_thread_leave(old);
    report_named(host, service, ok, (const void *)remote, *remote_length);
    return ok;
}

static const wchar_t *widen(wchar_t *out, const char *text) {
    if (!text) return NULL;
    int n = MultiByteToWideChar(CP_ACP, 0, text, (int)strnlen(text, MOST_NAME), out, MOST_NAME);
    out[n] = L'\0';
    return out;
}

static BOOL WSAAPI on_connect_by_name_a(SOCKET s, const char *host, const char *service,
                                        DWORD *local_length, struct sockaddr *local,
                                        DWORD *remote_length, struct sockaddr *remote,
                                        const struct timeval *timeout, WSAOVERLAPPED *reserved) {
    rt_address own;
    DWORD own_length = sizeof own;
    wchar_t wide_host[MOST_NAME + 1], wide_service[MOST_NAME + 1];
    if (!remote || !remote_length) {
        remote = &own.any;
        remote_length = &own_length;
    }
    void *old = rt_thread_enter(RT_NETWORK);
    BOOL ok = ws.connect_by_name_a(s, host, service, local_length, local, remote_length, remote,
                                   timeout, reserved);
    rt_thread_leave(old);
    DWORD error = GetLastError();
    const wchar_t *given_host = widen(wide_host, host), *given = widen(wide_service, service);
    SetLastError(error);
    report_named(given_host, given, ok, (const void *)remote, *remote_length);
    return ok;
}

/* It tries one address after the other. If none answers, all of them were tried. */
static BOOL WSAAPI on_connect_by_list(SOCKET s, SOCKET_ADDRESS_LIST *list, DWORD *local_length,
                                      struct sockaddr *local, DWORD *remote_length,
                                      struct sockaddr *remote, const struct timeval *timeout,
                                      WSAOVERLAPPED *reserved) {
    rt_address own;
    DWORD own_length = sizeof own;
    if (!remote || !remote_length) {
        remote = &own.any;
        remote_length = &own_length;
    }
    void *old = rt_thread_enter(RT_NETWORK);
    BOOL ok = ws.connect_by_list(s, list, local_length, local, remote_length, remote, timeout,
                                 reserved);
    rt_thread_leave(old);
    const DWORD error = GetLastError();
    if (rt_network_is_quiet() || (!ok && (!list || error == WSAEFAULT))) return ok;
    if (ok) {
        report(rt_log_now(), RT_NET_CONNECT, RT_PROTO_TCP, RT_RESULT_OK, remote, *remote_length);
    }
    for (INT i = 0; !ok && i < list->iAddressCount; i++) {
        report(rt_log_now(), RT_NET_CONNECT, RT_PROTO_TCP, result_of(error),
               list->Address[i].lpSockaddr, (size_t)list->Address[i].iSockaddrLength);
    }
    SetLastError(error);
    return ok;
}

/* ---- Learning the outcome ---- */

static int WSAAPI on_getsockopt(SOCKET s, int level, int name, char *value, int *size) {
    int result = ws.getsockopt(s, level, name, value, size);
    DWORD answer;
    if (waiting_count && result == 0 && level == SOL_SOCKET && *size >= (int)sizeof answer) {
        memcpy(&answer, value, sizeof answer);
        if (name == SO_ERROR) on_answer(s, answer);
        if (name == SO_CONNECT_TIME && answer != MAXDWORD) on_answer(s, NO_ERROR);
    }
    return result;
}

static int WSAAPI on_setsockopt(SOCKET s, int level, int name, const char *value, int size) {
    int result = ws.setsockopt(s, level, name, value, size);
    /* This is how a program tells a socket that ConnectEx was successful. */
    if (result == 0 && level == SOL_SOCKET && name == SO_UPDATE_CONNECT_CONTEXT) {
        on_answer(s, NO_ERROR);
    }
    return result;
}

static int WSAAPI on_enum_events(SOCKET s, WSAEVENT event, WSANETWORKEVENTS *events) {
    int result = ws.enum_events(s, event, events);
    if (waiting_count && result == 0 && events->lNetworkEvents & FD_CONNECT) {
        on_answer(s, (DWORD)events->iErrorCode[FD_CONNECT_BIT]);
    }
    return result;
}

static BOOL WSAAPI on_overlapped_result(SOCKET s, WSAOVERLAPPED *o, DWORD *size, BOOL wait,
                                        DWORD *flags) {
    BOOL ok = ws.overlapped_result(s, o, size, wait, flags);
    if (waiting_count && o) on_completed(o, (NTSTATUS)o->Internal);
    return ok;
}

/* The program may have used the connection without ever asking. */
static int WSAAPI on_closesocket(SOCKET s) {
    const waiting *own = find_waiting(s, NULL);
    waiting w;
    if (own && own->pending) {
        DWORD error = GetLastError();
        bool ok = is_connected(s);
        if (take_waiting(s, NULL, &w) && ok) settle(&w, RT_RESULT_OK);
        SetLastError(error);
    }
    return ws.closesocket(s);
}

/*
 * These four are hooked in every program, not only in those with ws2_32.dll: later, other threads
 * could be inside of them. They cost nothing as long as no connection is under way.
 */
typedef struct completion {
    void *key;
    void *overlapped;
    IO_STATUS_BLOCK io;
} completion;

static NTSTATUS(NTAPI *remove_one)(HANDLE port, void **key, void **overlapped, IO_STATUS_BLOCK *io,
                                   LARGE_INTEGER *timeout);
static NTSTATUS(NTAPI *remove_many)(HANDLE port, completion *list, ULONG count, ULONG *removed,
                                    LARGE_INTEGER *timeout, BOOLEAN alertable);
static BOOL(WINAPI *get_result)(HANDLE file, OVERLAPPED *o, DWORD *size, BOOL wait);
static BOOL(WINAPI *get_result_ex)(HANDLE file, OVERLAPPED *o, DWORD *size, DWORD ms,
                                   BOOL alertable);

static NTSTATUS NTAPI on_remove_one(HANDLE port, void **key, void **overlapped,
                                    IO_STATUS_BLOCK *io, LARGE_INTEGER *timeout) {
    NTSTATUS status = remove_one(port, key, overlapped, io, timeout);
    if (waiting_count && status == STATUS_SUCCESS) on_completed(*overlapped, io->Status);
    return status;
}

static NTSTATUS NTAPI on_remove_many(HANDLE port, completion *list, ULONG count, ULONG *removed,
                                     LARGE_INTEGER *timeout, BOOLEAN alertable) {
    NTSTATUS status = remove_many(port, list, count, removed, timeout, alertable);
    for (ULONG i = 0; waiting_count && status == STATUS_SUCCESS && i < *removed; i++) {
        on_completed(list[i].overlapped, list[i].io.Status);
    }
    return status;
}

static BOOL WINAPI on_get_result(HANDLE file, OVERLAPPED *o, DWORD *size, BOOL wait) {
    BOOL ok = get_result(file, o, size, wait);
    if (waiting_count && o) on_completed(o, (NTSTATUS)o->Internal);
    return ok;
}

static BOOL WINAPI on_get_result_ex(HANDLE file, OVERLAPPED *o, DWORD *size, DWORD ms,
                                    BOOL alertable) {
    BOOL ok = get_result_ex(file, o, size, ms, alertable);
    if (waiting_count && o) on_completed(o, (NTSTATUS)o->Internal);
    return ok;
}

/* ---- Waiting for others ---- */

/* The system makes the file of a unix socket itself, so no other hook sees it. */
static void report_socket_file(const struct sockaddr *at, size_t length) {
    rt_paths *p = rt_paths_take();
    if (!p) return;
    if (path_of_socket(p, at, length)) {
        rt_file_event(rt_log_now(), RT_FILE_WRITE, RT_RESULT_OK, p->first, NULL, RT_EXISTED_NO);
    }
    rt_paths_give(p);
}

/* An event only if it failed, or if this is all it takes to get datagrams at a known port. */
static int WSAAPI on_bind(SOCKET s, const struct sockaddr *at, int length) {
    int result = ws.bind(s, at, length), type;
    const DWORD error = GetLastError();
    if (rt_network_is_quiet() || !at || length < (int)sizeof at->sa_family ||
        length > (int)sizeof(rt_address) || (result && error == WSAEFAULT) || !type_of(s, &type)) {
        SetLastError(error);
        return result;
    }
    const bool ip = at->sa_family == AF_INET || at->sa_family == AF_INET6;
    if (!result && at->sa_family == AF_UNIX) report_socket_file(at, (size_t)length);
    if (result || (type != SOCK_STREAM && (ip ? rt_ip_port(at) != 0 : at->sa_family == AF_UNIX))) {
        report(rt_log_now(), RT_NET_LISTEN, proto_of(at->sa_family, type),
               result_of(result ? error : NO_ERROR), at, (size_t)length);
    }
    SetLastError(error);
    return result;
}

static int WSAAPI on_listen(SOCKET s, int backlog) {
    int result = ws.listen(s, backlog), type;
    const DWORD error = GetLastError();
    if (!rt_network_is_quiet() && type_of(s, &type)) {
        WSAPROTOCOL_INFOW info;
        rt_address at;
        int length = sizeof at, size = sizeof info;
        bool known = ws.getsockname(s, &at.any, &length) == 0;
        int family = known ? at.any.sa_family : AF_UNSPEC;
        if (!known && ws.getsockopt(s, SOL_SOCKET, SO_PROTOCOL_INFOW, (char *)&info, &size) == 0) {
            family = info.iAddressFamily;
        }
        report(rt_log_now(), RT_NET_LISTEN, proto_of(family, type),
               result_of(result ? error : NO_ERROR), known ? &at.any : NULL, (size_t)length);
    }
    SetLastError(error);
    return result;
}

/* ---- Functions that are not exported ---- */

/* All sockets of Windows itself have the same one. If this is another, leave it alone. */
static void offer(void **out, void **original, void *hook) {
    if (*out == hook) return;
    void *before = InterlockedCompareExchangePointer(original, *out, NULL);
    if (!before || before == *out) *out = hook;
    else rt_log_gap(RT_GAP_INJECT, RT_LOST_NET);
}

static int WSAAPI on_ioctl(SOCKET s, DWORD code, void *in, DWORD in_size, void *out, DWORD out_size,
                           DWORD *returned, WSAOVERLAPPED *o, completion_routine done) {
    static const GUID connect_id = WSAID_CONNECTEX, sendmsg_id = WSAID_WSASENDMSG;
    GUID wanted = {0, 0, 0, {0}};
    if (code == SIO_GET_EXTENSION_FUNCTION_POINTER && in && in_size >= sizeof wanted) {
        __try {
            memcpy(&wanted, in, sizeof wanted); /* now: `out` may be the same memory */
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            /* The function will say so. */
        }
    }
    int result = ws.ioctl(s, code, in, in_size, out, out_size, returned, o, done);
    if (wanted.Data1 && result == 0 && out && out_size >= sizeof(void *)) {
        if (memcmp(&wanted, &connect_id, sizeof wanted) == 0) {
            offer(out, (void **)&connect_ex, on_connect_ex);
        } else if (memcmp(&wanted, &sendmsg_id, sizeof wanted) == 0) {
            offer(out, (void **)&sendmsg_ex, on_sendmsg_ex);
        }
    }
    return result;
}

/* ---- */

static LONG attach(const wchar_t *module, const char *name, void *original, void *hook) {
    HMODULE base = GetModuleHandleW(module);
    FARPROC found = base ? GetProcAddress(base, name) : NULL;
    CopyMemory(original, &found, sizeof found);
    return found ? DetourAttach((void **)original, hook) : NO_ERROR;
}

LONG rt_network_attach(void) {
    static const wchar_t ntdll[] = L"ntdll.dll", base[] = L"kernelbase.dll";
    LONG error = attach(ntdll, "NtRemoveIoCompletion", &remove_one, on_remove_one);
    if (!error) error = attach(ntdll, "NtRemoveIoCompletionEx", &remove_many, on_remove_many);
    if (!error) error = attach(base, "GetOverlappedResult", &get_result, on_get_result);
    if (!error) error = attach(base, "GetOverlappedResultEx", &get_result_ex, on_get_result_ex);
    return error;
}

static const rt_late_hook sockets[] = {
    {"connect", (void **)&ws.connect, on_connect},
    {"WSAConnect", (void **)&ws.wsa_connect, on_wsa_connect},
    {"WSAConnectByNameW", (void **)&ws.connect_by_name_w, on_connect_by_name_w},
    {"WSAConnectByNameA", (void **)&ws.connect_by_name_a, on_connect_by_name_a},
    {"WSAConnectByList", (void **)&ws.connect_by_list, on_connect_by_list},
    {"bind", (void **)&ws.bind, on_bind},
    {"listen", (void **)&ws.listen, on_listen},
    {"sendto", (void **)&ws.sendto, on_sendto},
    {"WSASendTo", (void **)&ws.wsa_sendto, on_wsa_sendto},
    {"WSASendMsg", (void **)&ws.sendmsg, on_sendmsg},
    {"getsockopt", (void **)&ws.getsockopt, on_getsockopt},
    {"setsockopt", (void **)&ws.setsockopt, on_setsockopt},
    {"closesocket", (void **)&ws.closesocket, on_closesocket},
    {"WSAIoctl", (void **)&ws.ioctl, on_ioctl},
    {"WSAEnumNetworkEvents", (void **)&ws.enum_events, on_enum_events},
    {"WSAGetOverlappedResult", (void **)&ws.overlapped_result, on_overlapped_result},
    {"getsockname", (void **)&ws.getsockname, NULL},
    {"getpeername", (void **)&ws.getpeername, NULL},
};
rt_late_library rt_sockets = {L"ws2_32.dll", sockets, sizeof sockets / sizeof *sockets, RT_LOST_NET,
                              NULL};
