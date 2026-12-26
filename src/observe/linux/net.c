/* Turns calls about sockets into events. */
#include "follow.h"
#include "remote.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/un.h>

#ifndef AF_XDP
#define AF_XDP 44
#endif

/* As many as the system takes at once. */
#define MESSAGES 1024

/* More than most programs ever have. */
#define MANY_SOCKETS 1024

static rt_result to_result(int64_t value) {
    if (value >= 0) return RT_RESULT_OK;
    switch (-value) {
    case ECONNREFUSED:
        return RT_RESULT_REFUSED;
    case ETIMEDOUT:
        return RT_RESULT_TIMEOUT;
    case ENETUNREACH:
    case EHOSTUNREACH:
    case ENETDOWN:
    case EHOSTDOWN:
    case EADDRNOTAVAIL:
        return RT_RESULT_UNREACHABLE;
    case EADDRINUSE:
        return RT_RESULT_IN_USE;
    default:
        return rt_follow_result(value);
    }
}

static void send_event(rt_tracer *t, rt_process *process, rt_net_op op, rt_net_proto proto,
                       rt_result result, const char *addr, int port) {
    rt_event e = {.type = RT_EVENT_NET};
    e.u.net.op = op;
    e.u.net.proto = proto;
    e.u.net.result = result;
    e.u.net.addr = addr;
    e.u.net.port = port;
    rt_follow_event(t, process, &e);
}

/* ---- Addresses ---- */

/* `text` belongs to whoever asked for it, and is NULL if there is none. */
typedef struct target {
    int family;
    int port;
    char *text;
} target;

static char *copy_ip(int family, const void *address) {
    char text[INET6_ADDRSTRLEN];
    return inet_ntop(family, address, text, sizeof text) ? strdup(text) : NULL;
}

/* Names that are no file start with a NUL. The system shows it as "@" as well. */
static char *copy_socket_name(rt_task *task, const struct sockaddr_un *un, size_t size) {
    char name[sizeof un->sun_path + 1] = "";
    size_t length = size - offsetof(struct sockaddr_un, sun_path);
    if (size <= offsetof(struct sockaddr_un, sun_path)) return NULL;
    if (length > sizeof un->sun_path) length = sizeof un->sun_path;
    memcpy(name, un->sun_path, length); /* may come without a NUL at the end */
    if (name[0]) return rt_follow_path(task, name);
    while (length > 0 && !name[length - 1]) length--; /* often the rest of the structure */
    if (length == 0) return NULL;
    for (size_t i = 0; i < length; i++) {
        if (!name[i]) name[i] = '@';
    }
    return strdup(name);
}

static bool decode(rt_task *task, const struct sockaddr_storage *from, size_t size, target *to) {
    *to = (target){from->ss_family, 0, NULL};
    switch (from->ss_family) {
    case AF_UNSPEC: /* ends a connection */
    case AF_NETLINK:
    case AF_KEY:
    case AF_ALG:
        return false;
    case AF_INET: {
        const struct sockaddr_in *in = (const struct sockaddr_in *)from;
        if (size < sizeof *in) return false;
        to->port = ntohs(in->sin_port);
        to->text = copy_ip(AF_INET, &in->sin_addr);
        break;
    }
    case AF_INET6: {
        const struct sockaddr_in6 *in6 = (const struct sockaddr_in6 *)from;
        if (size < offsetof(struct sockaddr_in6, sin6_scope_id)) return false;
        to->port = ntohs(in6->sin6_port);
        to->text = IN6_IS_ADDR_V4MAPPED(&in6->sin6_addr)
                       ? copy_ip(AF_INET, &in6->sin6_addr.s6_addr[12])
                       : copy_ip(AF_INET6, &in6->sin6_addr);
        break;
    }
    case AF_UNIX:
        to->text = copy_socket_name(task, (const struct sockaddr_un *)from, size);
        break;
    default:
        break;
    }
    return true;
}

/* False if there is no address to speak of. */
static bool read_target(rt_tracer *t, rt_task *task, uint64_t address, uint64_t size, target *to) {
    struct sockaddr_storage from;
    memset(&from, 0, sizeof from);
    size = (uint32_t)size;
    if (!address || size < sizeof from.ss_family || size > sizeof from) return false;
    if (!rt_remote_read(task->tid, address, &from, size)) {
        rt_follow_hidden(t, task->process, errno, RT_LOST_NET);
        return false;
    }
    return decode(task, &from, size, to);
}

/* ---- Connections ---- */

/* False if there is nothing to report about this descriptor. */
static bool find_proto(rt_tracer *t, rt_task *task, int fd, rt_net_proto *proto) {
    rt_socket_kind kind = rt_socket_kind_of(task->tid, fd, proto);
    if (kind == RT_SOCKET_NONE && (errno == EACCES || errno == EPERM)) {
        rt_follow_hidden(t, task->process, errno, RT_LOST_NET);
    }
    return kind == RT_SOCKET_REAL;
}

static rt_socket *find_socket(rt_tracer *t, const rt_task *task, int fd) {
    uint64_t number = t->sockets.count ? rt_socket_number(task->tid, fd) : 0;
    return number ? rt_sockets_find(&t->sockets, number) : NULL;
}

static void forget(rt_tracer *t, rt_socket *known) {
    rt_process *owner = rt_tasks_process(&t->tasks, known->pid);
    if (owner) owner->sockets--;
    rt_sockets_remove(&t->sockets, known->number);
}

/*
 * Nobody tells us when a program closes a socket. So from time to time, when there are many,
 * we look which ones it still has.
 */
static void forget_closed(rt_tracer *t, rt_task *task) {
    char name[32];
    rt_process *process = task->process;
    size_t limit = process->sockets_limit ? process->sockets_limit : MANY_SOCKETS;
    if (process->sockets < limit) return;
    snprintf(name, sizeof name, "/proc/%d/fd", (int)task->tid);
    DIR *d = opendir(name);
    if (!d) return;
    for (const struct dirent *e; (e = readdir(d));) {
        struct stat st;
        if (fstatat(dirfd(d), e->d_name, &st, 0) != 0 || !S_ISSOCK(st.st_mode)) continue;
        rt_socket *known = rt_sockets_find(&t->sockets, st.st_ino);
        if (known) known->open = true;
    }
    closedir(d);
    for (size_t i = 0; i < RT_SOCKET_BUCKETS; i++) {
        for (rt_socket *known = t->sockets.sockets[i], *next; known; known = next) {
            next = known->next;
            if (!known->open && known->pid == process->pid) forget(t, known);
            else known->open = false;
        }
    }
    process->sockets_limit = process->sockets * 2 > MANY_SOCKETS ? process->sockets * 2
                                                                 : MANY_SOCKETS;
}

/* Finds what we know of the socket, or begins to remember it. */
static rt_socket *remember(rt_tracer *t, rt_task *task, int fd) {
    rt_socket *known = find_socket(t, task, fd);
    uint64_t number = known ? 0 : rt_socket_number(task->tid, fd);
    if (!number) return known;
    forget_closed(t, task);
    known = rt_sockets_add(&t->sockets, number);
    if (!known) {
        t->queue.dropped = true;
        return NULL;
    }
    known->pid = task->process->pid;
    known->tid = task->tid;
    known->fd = fd;
    task->process->sockets++;
    return known;
}

/* The program now knows how a connection went that was pending. */
static void finish(rt_tracer *t, rt_process *process, rt_socket *known, rt_result result) {
    send_event(t, process, RT_NET_CONNECT, known->proto, result, known->addr, known->port);
    forget(t, known);
}

/* Datagrams are reported once for each address and result. */
static bool is_news(rt_process *process, rt_result result, const char *addr, int port) {
    char rest[32];
    snprintf(rest, sizeof rest, " %d %d", port, (int)result);
    uint64_t hash = rt_reported_hash(rt_reported_hash(RT_REPORTED_NOTHING, addr ? addr : ""), rest);
    return rt_reported_add(&process->reported, hash);
}

static void connected(rt_tracer *t, rt_task *task, int fd, int64_t value) {
    rt_process *process = task->process;
    rt_socket *known = find_socket(t, task, fd);
    rt_net_proto proto;
    if (known && !known->pending) known = NULL;
    if (value == -EALREADY) return;
    if (value == -EISCONN) { /* a connection from before */
        if (known) finish(t, process, known, RT_RESULT_OK);
        return;
    }
    /* A signal can end the call, but not the attempt. */
    if (value == -EINPROGRESS || value == -EINTR) {
        if (known || !find_proto(t, task, fd, &proto)) return;
        send_event(t, process, RT_NET_CONNECT, proto, RT_RESULT_PENDING, task->path, task->port);
        known = remember(t, task, fd);
        if (!known) return;
        known->pending = true;
        task->connects = true;
        known->proto = proto;
        known->port = task->port;
        free(known->addr);
        known->addr = task->path;
        task->path = NULL;
        return;
    }
    if (known) {
        finish(t, process, known, to_result(value));
        return;
    }
    if (value == -EFAULT || !find_proto(t, task, fd, &proto)) return;
    rt_result result = to_result(value);
    if (proto == RT_PROTO_UDP && !is_news(process, result, task->path, task->port)) return;
    send_event(t, process, RT_NET_CONNECT, proto, result, task->path, task->port);
}

/* The program has asked for the outcome, and the answer is at `address`. */
static void asked(rt_tracer *t, rt_task *task, int fd, uint64_t address) {
    rt_socket *known = find_socket(t, task, fd);
    int error;
    if (!known || !known->pending) return;
    if (!rt_remote_read(task->tid, address, &error, sizeof error)) return;
    /* No error can also mean that it is not over yet. */
    pid_t pid = task->process->pid;
    if (error == 0 && rt_socket_connected(pid, task->tid, fd) == RT_CONNECTED_NO) return;
    finish(t, task->process, known, to_result(-(int64_t)error));
}

void rt_net_settle(rt_tracer *t, rt_task *task) {
    rt_process *process = task->process;
    bool last = process->threads == 0;
    if (!process->sockets || !(last || task->connects)) return;
    for (size_t i = 0; i < RT_SOCKET_BUCKETS; i++) {
        for (rt_socket *known = t->sockets.sockets[i], *next; known; known = next) {
            next = known->next;
            if (known->pid != process->pid || !known->pending) continue;
            if (!last && known->tid != task->tid) continue; /* others can still ask */
            /* The number of the descriptor may belong to another socket by now. */
            if (rt_socket_number(task->tid, known->fd) == known->number &&
                rt_socket_connected(process->pid, task->tid, known->fd) == RT_CONNECTED_YES) {
                finish(t, process, known, RT_RESULT_OK);
            }
        }
    }
}

void rt_net_forget(rt_tracer *t, const rt_process *process) {
    for (size_t i = 0; process->sockets && i < RT_SOCKET_BUCKETS; i++) {
        for (rt_socket *known = t->sockets.sockets[i], *next; known; known = next) {
            next = known->next;
            if (known->pid == process->pid) forget(t, known);
        }
    }
}

/* ---- Datagrams ---- */

static void sent_to(rt_tracer *t, rt_task *task, uint64_t address, uint64_t size, int flags,
                    int64_t value) {
    int fd = (int)task->args[0];
    rt_net_proto proto;
    target to;
    if (!read_target(t, task, address, size, &to)) return;
    if (find_proto(t, task, fd, &proto)) {
        rt_result result = to_result(value);
        if (proto == RT_PROTO_TCP) {
            if (flags & MSG_FASTOPEN) { /* connects and sends at once */
                free(task->path);
                task->path = to.text;
                task->port = to.port;
                connected(t, task, fd, value);
                return;
            } /* else the address is ignored */
        } else if (is_news(task->process, result, to.text, to.port)) {
            send_event(t, task->process, RT_NET_CONNECT, proto, result, to.text, to.port);
        }
    }
    free(to.text);
}

static bool read_message(rt_task *task, size_t i, struct msghdr *message) {
    size_t size = task->call->kind == RT_CALL_SEND_MANY ? sizeof(struct mmsghdr) : 0;
    return rt_remote_read(task->tid, task->args[1] + i * size, message, sizeof *message);
}

static size_t count_messages(const rt_task *task) {
    unsigned count = (unsigned)task->args[2];
    if (task->call->kind != RT_CALL_SEND_MANY) return 1;
    return count < MESSAGES ? count : MESSAGES;
}

/* Nearly always the socket is connected, and then there is no address. */
static bool has_address(rt_tracer *t, rt_task *task) {
    struct msghdr message;
    for (size_t i = 0; i < count_messages(task); i++) {
        if (!read_message(task, i, &message)) {
            rt_follow_hidden(t, task->process, errno, RT_LOST_NET);
            return false;
        }
        if (message.msg_name) return true;
    }
    return false;
}

static void sent(rt_tracer *t, rt_task *task, int64_t value) {
    const uint64_t *args = task->args;
    struct msghdr message;
    if (value == -EAGAIN || value == -EINTR || value == -EFAULT) return; /* nothing was sent */
    if (task->call->kind == RT_CALL_SEND) {
        sent_to(t, task, args[4], args[5], (int)args[3], value);
        return;
    }
    bool many = task->call->kind == RT_CALL_SEND_MANY;
    size_t count = many && value > 0 ? (size_t)value : 1;
    for (size_t i = 0; i < count && read_message(task, i, &message); i++) {
        sent_to(t, task, (uint64_t)(uintptr_t)message.msg_name, message.msg_namelen,
                (int)args[many ? 3 : 2], value);
    }
}

/* ---- Servers ---- */

static void bound(rt_tracer *t, rt_task *task, int fd, int64_t value) {
    rt_process *process = task->process;
    rt_net_proto proto;
    if (value == -EFAULT || !find_proto(t, task, fd, &proto)) return;
    bool waits = proto == RT_PROTO_UDP && task->port;
    if (value == 0 && proto == RT_PROTO_UNIX && task->path) {
        waits = rt_socket_is_datagram(process->pid, task->tid, fd);
        rt_socket *known = waits ? NULL : remember(t, task, fd);
        /* The socket itself only knows the path as it was given. */
        if (known && !known->addr) known->addr = strdup(task->path);
    }
    if (value == 0 && !waits) return;
    send_event(t, process, RT_NET_LISTEN, proto, to_result(value), task->path, task->port);
}

static void listens(rt_tracer *t, rt_task *task, int fd, int64_t value) {
    struct sockaddr_storage address;
    socklen_t size;
    rt_net_proto proto;
    target own = {0, 0, NULL};
    if (!find_proto(t, task, fd, &proto)) return;
    rt_socket *known = value == 0 ? remember(t, task, fd) : find_socket(t, task, fd);
    if (value == 0 && known && known->listening) return; /* only a new limit */
    const char *path = proto == RT_PROTO_UNIX && known ? known->addr : NULL;
    if (!path && rt_socket_address(task->process->pid, task->tid, fd, &address, &size)) {
        decode(task, &address, size, &own);
    }
    send_event(t, task->process, RT_NET_LISTEN, proto, to_result(value), path ? path : own.text,
               own.port);
    if (value == 0 && known) known->listening = true;
    free(own.text);
}

/* ---- Calls ---- */

bool rt_net_enter(rt_tracer *t, rt_task *task, const rt_call *call) {
    const uint64_t *args = task->args;
    target to;
    task->call = call;
    if (rt_report_is_lookup(t, task)) return false;
    switch (call->kind) {
    case RT_CALL_CONNECT:
    case RT_CALL_BIND:
        if (!read_target(t, task, args[1], args[2], &to)) return false;
        task->path = to.text;
        task->port = to.port;
        rt_follow_hidden(t, task->process, task->hidden,
                         call->kind == RT_CALL_BIND ? RT_LOST_FILES | RT_LOST_NET : RT_LOST_NET);
        return true;
    case RT_CALL_LISTEN:
    case RT_CALL_SEND:
        return true;
    case RT_CALL_SEND_MESSAGE:
    case RT_CALL_SEND_MANY:
        return has_address(t, task);
    case RT_CALL_ASK_ERROR: {
        const rt_socket *known = find_socket(t, task, (int)args[0]);
        return known && known->pending;
    }
    default:
        return false;
    }
}

void rt_net_leave(rt_tracer *t, rt_task *task, int64_t value) {
    int fd = (int)task->args[0];
    switch (task->call->kind) {
    case RT_CALL_CONNECT:
        connected(t, task, fd, value);
        break;
    case RT_CALL_BIND:
        bound(t, task, fd, value);
        break;
    case RT_CALL_LISTEN:
        listens(t, task, fd, value);
        break;
    case RT_CALL_SEND:
    case RT_CALL_SEND_MESSAGE:
    case RT_CALL_SEND_MANY:
        sent(t, task, value);
        break;
    case RT_CALL_ASK_ERROR:
        if (value == 0) asked(t, task, fd, task->args[3]);
        break;
    default:
        break;
    }
}
