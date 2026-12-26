/*
 * Our own inet_ntop: ws2_32.dll must not be loaded just for that, and it writes some addresses
 * differently than other systems do.
 */
#include "addresses.h"

#include <stddef.h>
#include <string.h>

static char *put_number(char *out, unsigned v, unsigned base) {
    unsigned most = 1;
    while (v / most >= base) most *= base;
    for (; most; most /= base) *out++ = "0123456789abcdef"[v / most % base];
    return out;
}

static char *put_ipv4(char *out, const unsigned char *bytes) {
    for (int i = 0; i < 4; i++) {
        if (i) *out++ = '.';
        out = put_number(out, bytes[i], 10);
    }
    return out;
}

static char *put_ipv6(char *out, const unsigned char *bytes) {
    static const unsigned char mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
    unsigned words[8];
    int start = -1, longest = 1; /* :: stands for at least two of them */
    if (memcmp(bytes, mapped, sizeof mapped) == 0) return put_ipv4(out, bytes + 12);
    for (int i = 0; i < 8; i++) words[i] = (unsigned)bytes[2 * i] << 8 | bytes[2 * i + 1];
    for (int i = 0; i < 8; i++) {
        int n = 0;
        while (i + n < 8 && !words[i + n]) n++;
        if (n > longest) {
            longest = n;
            start = i;
        }
        i += n;
    }
    for (int i = 0; i < 8; i++) {
        if (i == start) {
            *out++ = ':';
            i += longest - 1;
            if (i == 7) *out++ = ':';
            continue;
        }
        if (i) *out++ = ':';
        if (i == 6 && start == 0 && longest == 6) return put_ipv4(out, bytes + 12);
        out = put_number(out, words[i], 16);
    }
    return out;
}

bool rt_ip_text(char *out, const struct sockaddr *address, size_t length) {
    const rt_address *a = (const void *)address;
    if (address->sa_family == AF_INET && length >= sizeof a->ipv4) {
        out = put_ipv4(out, (const void *)&a->ipv4.sin_addr);
    } else if (address->sa_family == AF_INET6 &&
               length >= offsetof(struct sockaddr_in6, sin6_scope_id)) {
        out = put_ipv6(out, (const void *)&a->ipv6.sin6_addr);
    } else {
        return false;
    }
    *out = '\0';
    return true;
}

int rt_ip_port(const struct sockaddr *address) {
    const rt_address *a = (const void *)address;
    const unsigned char *port = (const void *)&a->ipv4.sin_port; /* the same place for IPv6 */
    return port[0] << 8 | port[1];
}
