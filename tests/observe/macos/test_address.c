/* Our library writes addresses itself. They must look as inet_ntop writes them. */
#include "address.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void check(const uint8_t bytes[16]) {
    char want[INET6_ADDRSTRLEN], got[RT_ADDRESS_TEXT];
    rt_address address;
    if (!rt_address_set(AF_INET6, bytes, 0, &address)) abort();
    if (address.wide) inet_ntop(AF_INET6, bytes, want, sizeof want);
    else inet_ntop(AF_INET, bytes + 12, want, sizeof want);
    rt_address_text(&address, got);
    if (strcmp(want, got) == 0) return;
    printf("%s instead of %s\n", got, want);
    failures++;
}

static void check_text(const char *text, const char *want) {
    struct sockaddr_in6 in6 = {.sin6_family = AF_INET6, .sin6_port = htons(80)};
    char got[RT_ADDRESS_TEXT] = "";
    rt_address address;
    inet_pton(AF_INET6, text, &in6.sin6_addr);
    if (!rt_address_read((struct sockaddr *)&in6, sizeof in6, &address)) abort();
    rt_address_text(&address, got);
    if (strcmp(got, want) == 0 && address.port == 80) return;
    printf("%s, port %d instead of %s\n", got, address.port, want);
    failures++;
}

int main(void) {
    uint8_t bytes[16];
    struct sockaddr_in in = {.sin_family = AF_INET};
    rt_address address;
    /* Every pattern of zero and other words: which row of zeros becomes "::"? */
    for (unsigned pattern = 0; pattern < 256; pattern++) {
        for (unsigned value = 1; value < 0x10000; value = value * 7 + 3) {
            for (int i = 0; i < 8; i++) {
                unsigned word = pattern >> i & 1 ? value : 0;
                bytes[2 * i] = (uint8_t)(word >> 8);
                bytes[2 * i + 1] = (uint8_t)word;
            }
            check(bytes);
        }
    }
    for (int i = 0; i < 100000; i++) {
        for (int k = 0; k < 16; k++) bytes[k] = (uint8_t)(rand() % 3 ? rand() : 0);
        if (i % 4 == 0) memset(bytes, 0, 12);
        if (i % 8 == 0) bytes[10] = bytes[11] = 0xff;
        check(bytes);
    }
    check_text("::1", "::1");
    check_text("::", "::");
    check_text("::ffff:10.0.0.255", "10.0.0.255");
    check_text("fe80::1:0:0:2", "fe80::1:0:0:2");
    if (rt_address_read((struct sockaddr *)&in, sizeof in - 1, &address)) failures++;
    printf("%d failures\n", failures);
    return failures != 0;
}
