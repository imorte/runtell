/* Internet addresses as events have them. */
#ifndef RUNTELL_MACOS_ADDRESS_H
#define RUNTELL_MACOS_ADDRESS_H

#include <stdbool.h>
#include <stdint.h>
#include <sys/socket.h>

#define RT_ADDRESS_TEXT 46

typedef struct rt_address {
    uint16_t port;
    bool wide; /* IPv6: all bytes count, not only the first four */
    uint8_t bytes[16];
} rt_address;

/* False if it is not an internet address. IPv4 inside IPv6 is read as IPv4. */
bool rt_address_read(const struct sockaddr *from, socklen_t length, rt_address *out);

/* Both take the bytes of an in_addr or in6_addr. False if `family` is another one. */
bool rt_address_set(int family, const void *bytes, uint16_t port, rt_address *out);

/*
 * The same as inet_ntop, which goes through printf and needs more of the stack than a
 * thread may have left.
 */
void rt_address_text(const rt_address *address, char out[RT_ADDRESS_TEXT]);

#endif
