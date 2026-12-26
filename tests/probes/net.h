/* Sockets for the probes. Everything stays on this computer. */
#ifndef PROBE_NET_H
#define PROBE_NET_H

#include <stdbool.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET rt_socket;
#define NO_SOCKET INVALID_SOCKET
#else
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/un.h>
typedef int rt_socket;
#define NO_SOCKET (-1)
#endif

/* The outcome of a call on a socket. */
typedef enum net_outcome { NET_DONE, NET_LATER, NET_REFUSED, NET_IN_USE, NET_OTHER } net_outcome;

/* Call first. */
void start_network(void);

rt_socket open_socket(int type);
void close_socket(rt_socket s);
void do_not_wait(rt_socket s);

/* The loopback address with this port. */
struct sockaddr_in local(int port);
net_outcome bind_socket(rt_socket s, int port);
net_outcome listen_socket(rt_socket s);
net_outcome connect_socket(rt_socket s, int port);
int port_of(rt_socket s);

/* A port at which nobody listens: it was free a moment ago. */
int silent_port(void);

/* Waits until a connection has succeeded or failed and asks for the outcome, as programs do. */
net_outcome outcome_of(rt_socket s);

#endif
