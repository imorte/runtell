/*
 * Sockets of observed processes. Everything is found out without any effect on them: SO_ERROR
 * for example must never be asked for, because then the program would not get it.
 */
#ifndef RUNTELL_LINUX_SOCKETS_H
#define RUNTELL_LINUX_SOCKETS_H

#include "runtell/event.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/socket.h>
#include <sys/types.h>

typedef enum rt_socket_kind {
    RT_SOCKET_NONE, /* not a socket; errno is EACCES or EPERM if we may not know */
    RT_SOCKET_OF_SYSTEM, /* only for talking to the system itself */
    RT_SOCKET_REAL
} rt_socket_kind;

/* `proto` is set for real ones. */
rt_socket_kind rt_socket_kind_of(pid_t pid, int fd, rt_net_proto *proto);

/* The number that the system gives a socket, whoever has it open. 0 if it is not known. */
uint64_t rt_socket_number(pid_t pid, int fd);

/*
 * For the next three: `pid` is the process and `tid` the thread, which can have descriptors of
 * its own.
 */

/* Its own address. False if it is not known. */
bool rt_socket_address(pid_t pid, pid_t tid, int fd, struct sockaddr_storage *address,
                       socklen_t *size);

typedef enum rt_connected { RT_CONNECTED_UNKNOWN, RT_CONNECTED_NO, RT_CONNECTED_YES } rt_connected;
rt_connected rt_socket_connected(pid_t pid, pid_t tid, int fd);

/* For unix sockets: whether it works without connections. */
bool rt_socket_is_datagram(pid_t pid, pid_t tid, int fd);

/* ---- What we remember of some of them ---- */

typedef struct rt_socket {
    uint64_t number;
    pid_t pid; /* that has told us about it, and which thread */
    pid_t tid;
    int fd;
    bool pending;   /* connects to the address, and the program has not heard how that went */
    bool listening; /* has been reported */
    bool open;      /* only while we look for closed ones */
    rt_net_proto proto;
    int port;
    char *addr; /* where it connects to, or for unix sockets its own path; or NULL */
    struct rt_socket *next;
} rt_socket;

#define RT_SOCKET_BUCKETS 1024

typedef struct rt_sockets {
    rt_socket *sockets[RT_SOCKET_BUCKETS];
    size_t count;
} rt_sockets;

rt_socket *rt_sockets_find(rt_sockets *s, uint64_t number);

/* NULL when out of memory. */
rt_socket *rt_sockets_add(rt_sockets *s, uint64_t number);
void rt_sockets_remove(rt_sockets *s, uint64_t number);

#endif
