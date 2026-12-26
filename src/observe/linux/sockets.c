#include "sockets.h"
#include "remote.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <unistd.h>

#ifndef SYS_pidfd_open
#define SYS_pidfd_open 434
#endif
#ifndef SYS_pidfd_getfd
#define SYS_pidfd_getfd 438
#endif

/* ---- What it is ---- */

rt_socket_kind rt_socket_kind_of(pid_t pid, int fd, rt_net_proto *proto) {
    static const char *const of_system[] = {"NETLINK", "KEY", "ALG", "AF_ALG", "XDP"};
    char name[24], text[64] = "";
    snprintf(name, sizeof name, "fd/%d", fd);
    /* The system tells the name of the protocol, "TCPv6" for example. */
    if (!rt_remote_attribute(pid, name, "system.sockprotoname", text, sizeof text)) {
        return RT_SOCKET_NONE;
    }
    for (size_t i = 0; i < sizeof of_system / sizeof *of_system; i++) {
        if (strcmp(text, of_system[i]) == 0) return RT_SOCKET_OF_SYSTEM;
    }
    size_t length = strlen(text);
    if (length > 2 && strcmp(text + length - 2, "v6") == 0) text[length - 2] = '\0';
    *proto = RT_PROTO_OTHER;
    if (strcmp(text, "TCP") == 0 || strcmp(text, "MPTCP") == 0) *proto = RT_PROTO_TCP;
    if (strcmp(text, "UDP") == 0) *proto = RT_PROTO_UDP;
    if (strncmp(text, "UNIX", 4) == 0) *proto = RT_PROTO_UNIX;
    return RT_SOCKET_REAL;
}

uint64_t rt_socket_number(pid_t pid, int fd) {
    char name[24];
    struct stat st;
    snprintf(name, sizeof name, "fd/%d", fd);
    return rt_remote_stat(pid, name, &st) && S_ISSOCK(st.st_mode) ? st.st_ino : 0;
}

/* ---- Asking the socket itself ---- */

/*
 * The same socket, for us. -1 before Linux 5.6, and where it is forbidden. The system takes it
 * from the first thread, and so it can be another one than that of this thread.
 */
static int borrow(pid_t pid, pid_t tid, int fd) {
    struct stat st;
    int process = (int)syscall(SYS_pidfd_open, pid, 0);
    if (process < 0) return -1;
    int ours = (int)syscall(SYS_pidfd_getfd, process, fd, 0);
    close(process);
    if (ours >= 0 && (fstat(ours, &st) != 0 || st.st_ino != rt_socket_number(tid, fd))) {
        close(ours);
        return -1;
    }
    return ours;
}

/* ---- Asking /proc ---- */

/* All others mean that there is a connection, or was one until the other side closed it. */
enum { TCP_IS_CONNECTING = 2, TCP_IS_CLOSED = 7, UNIX_CONNECTED = 3 };

typedef struct entry {
    struct sockaddr_storage address;
    socklen_t size;
    unsigned state;
    unsigned type;
} entry;

/* "0100007F:1F90", or four such words for IPv6. Each word is as it is in memory. */
static bool read_hex(const char *text, unsigned port, entry *e) {
    uint32_t words[4];
    size_t n = 0;
    for (; n < 4 && sscanf(text + n * 8, "%8x", &words[n]) == 1; n++) {
    }
    if (n == 1) {
        struct sockaddr_in *in = (struct sockaddr_in *)&e->address;
        in->sin_family = AF_INET;
        in->sin_port = htons((uint16_t)port);
        memcpy(&in->sin_addr, words, 4);
        e->size = sizeof *in;
    } else if (n == 4) {
        struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)&e->address;
        in6->sin6_family = AF_INET6;
        in6->sin6_port = htons((uint16_t)port);
        memcpy(&in6->sin6_addr, words, 16);
        e->size = sizeof *in6;
    }
    return n == 1 || n == 4;
}

static bool read_unix(const char *line, uint64_t number, entry *e) {
    unsigned long long found;
    int path = 0;
    if (sscanf(line, "%*s %*s %*s %*s %x %x %llu %n", &e->type, &e->state, &found, &path) != 3 ||
        found != number) {
        return false;
    }
    struct sockaddr_un *un = (struct sockaddr_un *)&e->address;
    un->sun_family = AF_UNIX;
    size_t length = path ? strcspn(line + path, "\n") : 0;
    if (length > sizeof un->sun_path) length = sizeof un->sun_path;
    if (length) memcpy(un->sun_path, line + path, length);
    if (length && un->sun_path[0] == '@') un->sun_path[0] = '\0';
    e->size = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + length);
    return true;
}

static bool find_entry(pid_t tid, int fd, entry *e) {
    static const char *const tables[] = {"tcp", "tcp6", "udp", "udp6", "unix"};
    uint64_t number = rt_socket_number(tid, fd);
    bool found = false;
    for (size_t i = 0; number && !found && i < sizeof tables / sizeof *tables; i++) {
        char name[48], line[512], address[40];
        snprintf(name, sizeof name, "/proc/%d/net/%s", (int)tid, tables[i]);
        FILE *f = fopen(name, "re");
        while (f && !found && fgets(line, sizeof line, f)) {
            unsigned long long other;
            unsigned port;
            memset(e, 0, sizeof *e);
            if (strcmp(tables[i], "unix") == 0) {
                found = read_unix(line, number, e);
            } else {
                found = sscanf(line, " %*[^:]: %39[0-9A-F]:%x %*s %x %*s %*s %*s %*s %*s %llu",
                               address, &port, &e->state, &other) == 4 &&
                        other == number && read_hex(address, port, e);
            }
        }
        if (f) fclose(f);
    }
    return found;
}

/* ---- Both ---- */

bool rt_socket_address(pid_t pid, pid_t tid, int fd, struct sockaddr_storage *address,
                       socklen_t *size) {
    entry e;
    int ours = borrow(pid, tid, fd);
    if (ours >= 0) {
        *size = sizeof *address;
        bool ok = getsockname(ours, (struct sockaddr *)address, size) == 0;
        close(ours);
        return ok;
    }
    if (!find_entry(tid, fd, &e)) return false;
    *address = e.address;
    *size = e.size;
    return true;
}

rt_connected rt_socket_connected(pid_t pid, pid_t tid, int fd) {
    entry e;
    int ours = borrow(pid, tid, fd);
    if (ours >= 0) {
        struct sockaddr_storage address;
        socklen_t size = sizeof address;
        int result = getpeername(ours, (struct sockaddr *)&address, &size);
        bool no = result != 0 && errno == ENOTCONN;
        close(ours);
        return result == 0 ? RT_CONNECTED_YES : no ? RT_CONNECTED_NO : RT_CONNECTED_UNKNOWN;
    }
    if (!find_entry(tid, fd, &e)) return RT_CONNECTED_UNKNOWN;
    bool no = e.address.ss_family == AF_UNIX
                  ? e.state != UNIX_CONNECTED
                  : e.state == TCP_IS_CONNECTING || e.state == TCP_IS_CLOSED;
    return no ? RT_CONNECTED_NO : RT_CONNECTED_YES;
}

bool rt_socket_is_datagram(pid_t pid, pid_t tid, int fd) {
    entry e;
    int ours = borrow(pid, tid, fd);
    if (ours >= 0) {
        int type = 0;
        socklen_t size = sizeof type;
        bool ok = getsockopt(ours, SOL_SOCKET, SO_TYPE, &type, &size) == 0;
        close(ours);
        return ok && type == SOCK_DGRAM;
    }
    return find_entry(tid, fd, &e) && e.type == SOCK_DGRAM;
}

/* ---- What we remember ---- */

static rt_socket **bucket(rt_sockets *s, uint64_t number) {
    return &s->sockets[number % RT_SOCKET_BUCKETS];
}

rt_socket *rt_sockets_find(rt_sockets *s, uint64_t number) {
    rt_socket *socket = *bucket(s, number);
    while (socket && socket->number != number) socket = socket->next;
    return socket;
}

rt_socket *rt_sockets_add(rt_sockets *s, uint64_t number) {
    rt_socket *socket = calloc(1, sizeof *socket);
    if (!socket) return NULL;
    socket->number = number;
    socket->next = *bucket(s, number);
    *bucket(s, number) = socket;
    s->count++;
    return socket;
}

void rt_sockets_remove(rt_sockets *s, uint64_t number) {
    rt_socket **p = bucket(s, number);
    while (*p && (*p)->number != number) p = &(*p)->next;
    rt_socket *socket = *p;
    if (!socket) return;
    *p = socket->next;
    s->count--;
    free(socket->addr);
    free(socket);
}
