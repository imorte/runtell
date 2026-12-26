/* Hooks for sockets: who is contacted, and where the program waits for others. */
#include "address.h"
#include "library.h"
#include "seen.h"

#include <errno.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <netinet/in.h>
#include <netinet/udp.h>
#include <stdatomic.h>
#include <stddef.h>
#include <string.h>
#include <sys/un.h>
#include <unistd.h>

#define PRIVATE __attribute__((weak_import))
int connect_nocancel(int fd, const struct sockaddr *to, socklen_t length)
    __asm("_connect$NOCANCEL");
ssize_t sendto_nocancel(int fd, const void *data, size_t size, int flags,
                        const struct sockaddr *to, socklen_t length) __asm("_sendto$NOCANCEL");
ssize_t sendmsg_nocancel(int fd, const struct msghdr *message, int flags)
    __asm("_sendmsg$NOCANCEL");
PRIVATE int guarded_close_np(int fd, const uint64_t *guard);

/* Several messages at once. Not in public headers, but libraries for QUIC use it. */
struct msghdr_x {
    struct msghdr message;
    size_t size;
};
PRIVATE ssize_t sendmsg_x(int fd, const struct msghdr_x *messages, unsigned count, int flags);

/* ---- Reporting ---- */

static rt_result result_of(int error) {
    switch (error) {
    case 0: return RT_RESULT_OK;
    case ECONNREFUSED: return RT_RESULT_REFUSED;
    case ETIMEDOUT: return RT_RESULT_TIMEOUT;
    case ENETUNREACH:
    case EHOSTUNREACH:
    case ENETDOWN:
    case EHOSTDOWN:
    case EADDRNOTAVAIL: return RT_RESULT_UNREACHABLE;
    case EACCES:
    case EPERM: return RT_RESULT_DENIED;
    case ENOENT:
    case ENOTDIR: return RT_RESULT_MISSING;
    case EADDRINUSE: return RT_RESULT_IN_USE;
    case EINPROGRESS:
    case EINTR: return RT_RESULT_PENDING; /* interrupted, it goes on by itself */
    default: return RT_RESULT_ERROR;
    }
}

static void fill(rt_event *e, rt_net_op op, rt_net_proto proto, rt_result result) {
    memset(e, 0, sizeof *e);
    e->type = RT_EVENT_NET;
    e->u.net.op = op;
    e->u.net.proto = proto;
    e->u.net.result = result;
}

static void emit_address(rt_net_op op, rt_net_proto proto, rt_result result,
                         const rt_address *address) {
    char text[RT_ADDRESS_TEXT];
    rt_event e;
    fill(&e, op, proto, result);
    rt_address_text(address, text);
    e.u.net.addr = text;
    e.u.net.port = address->port;
    rt_emit(&e);
}

/* The path does not have to end with a zero. NULL if there is none; give back the buffer. */
static char *unix_path(const struct sockaddr *address, socklen_t length) {
    const size_t at = offsetof(struct sockaddr_un, sun_path);
    char *path = length > at && address->sa_family == AF_UNIX ? rt_buffer_take() : NULL;
    if (!path) return NULL;
    memcpy(path, (const char *)address + at, length - at);
    path[length - at] = '\0';
    return path;
}

static void emit_unix(rt_net_op op, rt_result result, const struct sockaddr *address,
                      socklen_t length) {
    char *path = unix_path(address, length), *buffer = NULL;
    rt_event e;
    fill(&e, op, RT_PROTO_UNIX, result);
    if (path && *path) e.u.net.addr = rt_locate(AT_FDCWD, path, &buffer);
    rt_emit(&e);
    rt_buffer_give(buffer);
    rt_buffer_give(path);
}

/* Sockets that only talk to the kernel, or no address at all. */
static bool is_internal(int family) {
    return family == AF_UNSPEC || family == AF_SYSTEM || family == AF_ROUTE || family == PF_KEY;
}

/* 0 if this is not a socket. */
static int type_of(int fd) {
    int type = 0;
    socklen_t size = sizeof type;
    return getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &size) == 0 ? type : 0;
}

/* For internet addresses. ping uses datagrams that are not udp. */
static rt_net_proto proto_of(int fd, int type) {
    int value;
    socklen_t size = sizeof value;
    if (type == SOCK_STREAM) return RT_PROTO_TCP;
    if (type != SOCK_DGRAM) return RT_PROTO_OTHER;
    return getsockopt(fd, IPPROTO_UDP, UDP_NOCKSUM, &value, &size) == 0 ? RT_PROTO_UDP
                                                                      : RT_PROTO_OTHER;
}

/* Any kind of address. `type` is that of the socket, `error` 0 or errno. */
static void report(rt_net_op op, int fd, int type, const struct sockaddr *address,
                   socklen_t length, int error) {
    rt_address internet;
    if (address->sa_family == AF_UNIX) {
        emit_unix(op, result_of(error), address, length);
    } else if (rt_address_read(address, length, &internet)) {
        emit_address(op, proto_of(fd, type), result_of(error), &internet);
    } else {
        rt_event e;
        fill(&e, op, RT_PROTO_OTHER, result_of(error));
        rt_emit(&e);
    }
}

/*
 * Whether the kernel has read the address, so that we can. ENOTSOCK is about the descriptor,
 * but also what it says of a unix address that leads to another kind of file.
 */
static bool was_read(int fd, const struct sockaddr *address, socklen_t length, int error) {
    if (!address || length < offsetof(struct sockaddr, sa_data) || length > SOCK_MAXADDRLEN) {
        return false;
    }
    return error != EBADF && error != EFAULT && (error != ENOTSOCK || type_of(fd));
}

/* ---- Connections that take a while ---- */

/*
 * By descriptor: where it leads. The generation tells the connections of this process from
 * those that its parent had, 0 is none. Only pages that are used cost anything.
 */
#define TRACKED_DESCRIPTORS 65536

typedef struct pending {
    _Atomic(uint32_t) generation;
    rt_address address;
} pending;

static pending connections[TRACKED_DESCRIPTORS];
static _Atomic(uint32_t) generation = 1;
static _Atomic(int) connections_end; /* above the highest descriptor that is in use here */

static bool is_pending(int fd) {
    if (fd < 0 || fd >= atomic_load_explicit(&connections_end, memory_order_relaxed)) return false;
    return atomic_load(&connections[fd].generation) == atomic_load(&generation);
}

static void remember(int fd, const rt_address *address) {
    if (fd < 0 || fd >= TRACKED_DESCRIPTORS) return;
    atomic_store(&connections[fd].generation, 0);
    connections[fd].address = *address;
    atomic_store(&connections[fd].generation, atomic_load(&generation));
    int end = atomic_load(&connections_end);
    while (end <= fd && !atomic_compare_exchange_weak(&connections_end, &end, fd + 1)) continue;
}

/* False if another thread was faster, so that there is one outcome. */
static bool forget(int fd) {
    uint32_t now = atomic_load(&generation);
    return atomic_compare_exchange_strong(&connections[fd].generation, &now, 0);
}

static void settle(int fd, int error) {
    rt_address address = connections[fd].address;
    if (forget(fd)) emit_address(RT_NET_CONNECT, RT_PROTO_TCP, result_of(error), &address);
}

/*
 * Reports success if the connection is there now. The error of one that has failed can only
 * be read once, and that is up to the program. The address is compared because a descriptor
 * can lead to another socket without our noticing.
 */
static void settle_connected(int fd) {
    struct sockaddr_in6 peer; /* the bigger one of the two */
    socklen_t length = sizeof peer;
    rt_address address;
    int saved = errno;
    if (getpeername(fd, (struct sockaddr *)&peer, &length) == 0 &&
        rt_address_read((struct sockaddr *)&peer, length, &address) &&
        memcmp(&address, &connections[fd].address, sizeof address) == 0) {
        settle(fd, 0);
    }
    errno = saved;
}

/* The last moment to look at a connection. */
static void look_before_closing(int fd) {
    if (!is_pending(fd) || !rt_observing_network()) return;
    settle_connected(fd);
    forget(fd);
}

void rt_network_forked(void) {
    atomic_fetch_add(&generation, 1);
    atomic_store(&connections_end, 0);
}

void rt_network_settle(void) {
    int end = atomic_load(&connections_end);
    for (int fd = 0; fd < end; fd++) look_before_closing(fd);
}

/* ---- Datagrams ---- */

/* Addresses that this process has sent to, with the result. */
#define CONTACTS 4096
static _Atomic(uint64_t) contacts[CONTACTS];

/* True if this is the first time. */
static bool is_new(const struct sockaddr *to, socklen_t length, int error) {
    const socklen_t at = offsetof(struct sockaddr_un, sun_path);
    rt_result result = result_of(error);
    pid_t self = getpid();
    rt_address internet;
    uint64_t key;
    /* Not simply all bytes: programs leave some that mean nothing as they are. */
    if (rt_address_read(to, length, &internet)) {
        key = rt_seen_mix(RT_SEEN_START, &internet, sizeof internet);
    } else if (to->sa_family == AF_UNIX && length > at) {
        const char *path = (const char *)to + at;
        key = rt_seen_mix(RT_SEEN_START, path, strnlen(path, length - at));
    } else {
        key = rt_seen_mix(RT_SEEN_START, to, length);
    }
    key = rt_seen_mix(key, &self, sizeof self);
    key = rt_seen_mix(key, &result, sizeof result);
    rt_seen answer = rt_seen_add(contacts, CONTACTS, key);
    if (answer == RT_SEEN_FULL) rt_report_lost(RT_LOST_NET);
    return answer == RT_SEEN_NEW;
}

/* Something that was sent, or tried. `error` is 0 or errno. */
static void report_datagram(int fd, const struct sockaddr *to, socklen_t length, int error) {
    /* These say nothing about the address, only that nothing was sent this time. */
    if (error == EAGAIN || error == EINTR || error == ENOBUFS || error == EISCONN) return;
    if (!was_read(fd, to, length, error) || is_internal(to->sa_family)) return;
    if (!is_new(to, length, error)) return;
    int type = type_of(fd);
    if (type == SOCK_STREAM) return; /* it is connected already, the address changes nothing */
    report(RT_NET_CONNECT, fd, type, to, length, error);
}

static ssize_t sent(int fd, const struct sockaddr *to, socklen_t length, ssize_t n) {
    if (to && rt_observing_network()) {
        int saved = errno;
        report_datagram(fd, to, length, n < 0 ? saved : 0);
        errno = saved;
    }
    return n;
}

ssize_t rt_hook_sendto(int fd, const void *data, size_t size, int flags,
                       const struct sockaddr *to, socklen_t length) {
    return sent(fd, to, length, sendto(fd, data, size, flags, to, length));
}
RT_INTERPOSE(rt_hook_sendto, sendto);

static ssize_t hook_sendto_nocancel(int fd, const void *data, size_t size, int flags,
                                    const struct sockaddr *to, socklen_t length) {
    return sent(fd, to, length, sendto_nocancel(fd, data, size, flags, to, length));
}
RT_INTERPOSE(hook_sendto_nocancel, sendto_nocancel);

static ssize_t sent_message(int fd, const struct msghdr *message, ssize_t n) {
    if (n < 0 && errno == EFAULT) return n;
    return sent(fd, message->msg_name, message->msg_namelen, n);
}

ssize_t rt_hook_sendmsg(int fd, const struct msghdr *message, int flags) {
    return sent_message(fd, message, sendmsg(fd, message, flags));
}
RT_INTERPOSE(rt_hook_sendmsg, sendmsg);

static ssize_t hook_sendmsg_nocancel(int fd, const struct msghdr *message, int flags) {
    return sent_message(fd, message, sendmsg_nocancel(fd, message, flags));
}
RT_INTERPOSE(hook_sendmsg_nocancel, sendmsg_nocancel);

/* Returns how many were sent. If it fails, that is about the first one. */
static ssize_t hook_sendmsg_x(int fd, const struct msghdr_x *messages, unsigned count,
                              int flags) {
    ssize_t n = sendmsg_x(fd, messages, count, flags);
    if (n < 0 && count) return sent_message(fd, &messages[0].message, n);
    for (ssize_t i = 0; i < n; i++) sent_message(fd, &messages[i].message, n);
    return n;
}
RT_INTERPOSE(hook_sendmsg_x, sendmsg_x);

/* ---- Connecting ---- */

/*
 * A blocking call can take minutes, and people press Ctrl+C. So the record has to know
 * already what the program is waiting for. The kernel has not looked at the address yet, so
 * reading it directly could end the program.
 */
static void *begin_connect(int fd, const struct sockaddr *to, socklen_t length) {
    struct sockaddr_in6 copy;
    char text[RT_ADDRESS_TEXT];
    mach_vm_size_t size = 0;
    rt_address address;
    rt_event e;
    if (!to || length > sizeof copy || !rt_observing_network()) return NULL;
    int saved = errno, flags = rt_fcntl(fd, F_GETFL);
    void *mark = NULL;
    if (flags != -1 && !(flags & O_NONBLOCK) && type_of(fd) == SOCK_STREAM &&
        mach_vm_read_overwrite(mach_task_self(), (mach_vm_address_t)to, length,
                               (mach_vm_address_t)&copy, &size) == KERN_SUCCESS &&
        rt_address_read((struct sockaddr *)&copy, length, &address)) {
        fill(&e, RT_NET_CONNECT, RT_PROTO_TCP, RT_RESULT_PENDING);
        rt_address_text(&address, text);
        e.u.net.addr = text;
        e.u.net.port = address.port;
        mark = rt_unless_finished(&e);
    }
    errno = saved;
    return mark;
}

static void report_connect(int fd, const struct sockaddr *to, socklen_t length, int error) {
    rt_address address;
    if (error == EALREADY) return;
    if (error == EISCONN) {
        /* macOS says so too if the connection was refused. */
        if (is_pending(fd)) settle_connected(fd);
        return;
    }
    if (!was_read(fd, to, length, error) || is_internal(to->sa_family)) return;
    int type = type_of(fd);
    if (type != SOCK_STREAM) {
        report_datagram(fd, to, length, error);
        return;
    }
    if (is_pending(fd)) forget(fd); /* this is its outcome, or a new connection */
    report(RT_NET_CONNECT, fd, type, to, length, error);
    if (result_of(error) == RT_RESULT_PENDING && rt_address_read(to, length, &address)) {
        remember(fd, &address);
    }
}

static int connected(int fd, const struct sockaddr *to, socklen_t length, int rc, void *mark) {
    if (rt_observing_network()) {
        int saved = errno;
        report_connect(fd, to, length, rc == 0 ? 0 : saved);
        errno = saved;
    }
    rt_finished(mark);
    return rc;
}

int rt_hook_connect(int fd, const struct sockaddr *to, socklen_t length) {
    void *mark = begin_connect(fd, to, length);
    return connected(fd, to, length, connect(fd, to, length), mark);
}
RT_INTERPOSE(rt_hook_connect, connect);

static int hook_connect_nocancel(int fd, const struct sockaddr *to, socklen_t length) {
    void *mark = begin_connect(fd, to, length);
    return connected(fd, to, length, connect_nocancel(fd, to, length), mark);
}
RT_INTERPOSE(hook_connect_nocancel, connect_nocancel);

/* Those who use this one do not wait in it, so there is nothing to say before. */
int rt_hook_connectx(int fd, const sa_endpoints_t *endpoints, sae_associd_t association,
                     unsigned flags, const struct iovec *data, unsigned count, size_t *size,
                     sae_connid_t *connection) {
    int rc = connectx(fd, endpoints, association, flags, data, count, size, connection);
    if (rc != 0 && (errno == EFAULT || errno == EBADF)) return rc;
    return connected(fd, endpoints->sae_dstaddr, endpoints->sae_dstaddrlen, rc, NULL);
}
RT_INTERPOSE(rt_hook_connectx, connectx);

/* No error can also mean that it is not decided yet. */
int rt_hook_getsockopt(int fd, int level, int name, void *value, socklen_t *size) {
    int rc = getsockopt(fd, level, name, value, size), error;
    if (rc != 0 || level != SOL_SOCKET || name != SO_ERROR || !is_pending(fd)) return rc;
    if (*size < sizeof error || !rt_observing_network()) return rc;
    memcpy(&error, value, sizeof error);
    if (error) settle(fd, error);
    else settle_connected(fd);
    return rc;
}
RT_INTERPOSE(rt_hook_getsockopt, getsockopt);

int rt_hook_shutdown(int fd, int how) {
    look_before_closing(fd); /* afterwards the system does not tell any more */
    return shutdown(fd, how);
}
RT_INTERPOSE(rt_hook_shutdown, shutdown);

int rt_hook_close(int fd) {
    look_before_closing(fd);
    return close(fd);
}
RT_INTERPOSE(rt_hook_close, close);

static int hook_close_nocancel(int fd) {
    look_before_closing(fd);
    return rt_close(fd);
}
RT_INTERPOSE(hook_close_nocancel, rt_close);

static int hook_guarded_close(int fd, const uint64_t *guard) {
    look_before_closing(fd);
    return guarded_close_np(fd, guard);
}
RT_INTERPOSE(hook_guarded_close, guarded_close_np);

/* ---- Waiting for others ---- */

/*
 * A tcp socket with an address does not wait for anybody yet, listen comes later. Datagrams
 * can arrive from now on. If the program did not ask for a certain port, it only wants to
 * send something.
 */
static void report_bind(int fd, const struct sockaddr *at, socklen_t length, int error) {
    rt_address address;
    if (!was_read(fd, at, length, error) || is_internal(at->sa_family)) return;
    int type = type_of(fd);
    bool named = at->sa_family == AF_UNIX ||
                 (rt_address_read(at, length, &address) && address.port != 0);
    if (error || (type == SOCK_DGRAM && named)) report(RT_NET_LISTEN, fd, type, at, length, error);
}

/* A socket with a name is a file, too. */
int rt_hook_bind(int fd, const struct sockaddr *address, socklen_t length) {
    rt_change change = rt_before_change(RT_EXISTED_NO);
    int rc = bind(fd, address, length), saved = errno, error = rc == -1 ? errno : 0;
    /* Other errors can come before the kernel has looked at the address. */
    bool looked = error == 0 || error == EADDRINUSE || error == EACCES || error == ENOENT ||
                  error == ENOTDIR;
    char *path = rt_observing() && looked ? unix_path(address, length) : NULL;
    rt_report_file(change, RT_FILE_WRITE, AT_FDCWD, path, error);
    rt_buffer_give(path);
    if (rt_observing_network()) report_bind(fd, address, length, error);
    errno = saved;
    return rc;
}
RT_INTERPOSE(rt_hook_bind, bind);

int rt_hook_listen(int fd, int backlog) {
    struct sockaddr_storage at;
    socklen_t length = sizeof at;
    int rc = listen(fd, backlog), saved = errno;
    if (rt_observing_network() && getsockname(fd, (struct sockaddr *)&at, &length) == 0 &&
        !is_internal(at.ss_family)) {
        report(RT_NET_LISTEN, fd, type_of(fd), (struct sockaddr *)&at, length, rc ? saved : 0);
    }
    errno = saved;
    return rc;
}
RT_INTERPOSE(rt_hook_listen, listen);
