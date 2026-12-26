#include "address.h"

#include <netinet/in.h>
#include <string.h>

bool rt_address_set(int family, const void *bytes, uint16_t port, rt_address *out) {
    static const uint8_t mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
    if (family != AF_INET && family != AF_INET6) return false;
    memset(out, 0, sizeof *out);
    out->port = port;
    if (family == AF_INET) {
        memcpy(out->bytes, bytes, 4);
    } else if (memcmp(bytes, mapped, sizeof mapped) == 0) {
        memcpy(out->bytes, (const uint8_t *)bytes + sizeof mapped, 4);
    } else {
        out->wide = true;
        memcpy(out->bytes, bytes, 16);
    }
    return true;
}

bool rt_address_read(const struct sockaddr *from, socklen_t length, rt_address *out) {
    struct sockaddr_in in;
    struct sockaddr_in6 in6;
    /* Programs also pass addresses that are not aligned. */
    if (length >= sizeof in && from->sa_family == AF_INET) {
        memcpy(&in, from, sizeof in);
        return rt_address_set(AF_INET, &in.sin_addr, ntohs(in.sin_port), out);
    }
    if (length >= sizeof in6 && from->sa_family == AF_INET6) {
        memcpy(&in6, from, sizeof in6);
        return rt_address_set(AF_INET6, &in6.sin6_addr, ntohs(in6.sin6_port), out);
    }
    return false;
}

static char *put_number(char *to, unsigned value, unsigned base) {
    unsigned place = 1;
    while (value / place >= base) place *= base;
    for (; place; place /= base) *to++ = "0123456789abcdef"[value / place % base];
    return to;
}

static char *put_dotted(char *to, const uint8_t *bytes) {
    for (int i = 0; i < 4; i++) {
        if (i) *to++ = '.';
        to = put_number(to, bytes[i], 10);
    }
    return to;
}

void rt_address_text(const rt_address *address, char out[RT_ADDRESS_TEXT]) {
    const uint8_t *b = address->bytes;
    unsigned words[8];
    int gap = -1, gap_length = 1; /* the longest row of zeros, if it is more than one */
    if (!address->wide) {
        *put_dotted(out, b) = '\0';
        return;
    }
    for (int i = 0; i < 8; i++) words[i] = (unsigned)b[2 * i] << 8 | b[2 * i + 1];
    for (int i = 0, zeros = 0; i < 8; i++) {
        zeros = words[i] ? 0 : zeros + 1;
        if (zeros > gap_length) {
            gap_length = zeros;
            gap = i + 1 - zeros;
        }
    }
    bool dotted = gap == 0 && gap_length == 6; /* ::1.2.3.4, an old way to put IPv4 inside IPv6 */
    for (int i = 0; i < 8; i++) {
        if (i == gap) {
            *out++ = ':';
            if (gap + gap_length == 8) *out++ = ':';
            i += gap_length - 1;
            continue;
        }
        if (i) *out++ = ':';
        if (i == 6 && dotted) {
            out = put_dotted(out, b + 12);
            break;
        }
        out = put_number(out, words[i], 16);
    }
    *out = '\0';
}
