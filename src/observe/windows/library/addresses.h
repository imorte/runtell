/* The addresses of sockets as text. */
#ifndef RUNTELL_ADDRESSES_H
#define RUNTELL_ADDRESSES_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include <stdbool.h>

/* Any address that a socket can have. */
typedef union rt_address {
    struct sockaddr any;
    struct sockaddr_in ipv4;
    struct sockaddr_in6 ipv6;
    SOCKADDR_STORAGE space; /* also larger than the address of a unix socket */
} rt_address;

/* Room for the longest IP address and its final zero. */
#define RT_IP_TEXT 46

/*
 * Writes an IP address the way inet_ntop does on Unix, without a zone. An IPv4 address inside of
 * IPv6 becomes an ordinary one. Returns false for addresses of any other kind.
 */
bool rt_ip_text(char *out, const struct sockaddr *address, size_t length);

/* Only for IP addresses. */
int rt_ip_port(const struct sockaddr *address);

#endif
