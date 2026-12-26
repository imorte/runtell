/*
 * Looks up names that do not exist, so that no test depends on a network. net_actor is linked
 * with this library, which comes before the C library.
 */
#include <arpa/inet.h>
#include <netdb.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* For tests that do something in the middle of a lookup. */
volatile int first_waits, second_waits, lookups_may_end;

/* As the C library does to sort addresses, and to talk to the name server. */
static void use_sockets(void) {
    struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(53)};
    struct sockaddr_storage nowhere = {.ss_family = AF_UNSPEC};
    inet_pton(AF_INET, "127.0.0.53", &to.sin_addr);
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    connect(fd, (struct sockaddr *)&to, sizeof to);
    connect(fd, (struct sockaddr *)&nowhere, sizeof nowhere);
    sendto(fd, "x", 1, 0, (struct sockaddr *)&to, sizeof to);
    close(fd);
}

/* Every address is there twice, as for two types of sockets. */
static struct addrinfo *new_entry(int number, struct addrinfo *next) {
    struct {
        struct addrinfo info;
        struct sockaddr_storage address;
    } *entry = calloc(1, sizeof *entry);
    entry->info.ai_next = next;
    entry->info.ai_addr = (struct sockaddr *)&entry->address;
    entry->info.ai_family = entry->address.ss_family = number % 2 ? AF_INET6 : AF_INET;
    if (number % 2) {
        struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)&entry->address;
        in6->sin6_addr.s6_addr[0] = 0xfd;
        in6->sin6_addr.s6_addr[15] = (unsigned char)number;
    } else {
        ((struct sockaddr_in *)&entry->address)->sin_addr.s_addr = htonl(0x7f000001u + number);
    }
    return &entry->info;
}

static struct addrinfo *new_list(int count) {
    struct addrinfo *list = NULL;
    while (count-- > 0) list = new_entry(count, new_entry(count, list));
    return list;
}

int getaddrinfo(const char *node, const char *service, const struct addrinfo *hints,
                struct addrinfo **result) {
    (void)service;
    (void)hints;
    use_sockets();
    if (node && strcmp(node, "missing.test") == 0) return EAI_NONAME;
    if (node && strcmp(node, "no-address.test") == 0) return EAI_NODATA;
    if (node && strcmp(node, "again.test") == 0) return EAI_AGAIN;
    if (node && strcmp(node, "broken.test") == 0) return EAI_FAIL;
    if (node && strcmp(node, "slow.test") == 0) sleep(10);
    if (node && strncmp(node, "waits", 5) == 0) {
        *(strcmp(node, "waits.test") == 0 ? &first_waits : &second_waits) = 1;
        while (!lookups_may_end) usleep(1000);
    }
    if (node && strcmp(node, "nested.test") == 0) gethostbyname("localhost");
    *result = new_list(node && strcmp(node, "many.test") == 0 ? 40 : 1);
    return 0;
}

void freeaddrinfo(struct addrinfo *list) {
    while (list) {
        struct addrinfo *next = list->ai_next;
        free(list);
        list = next;
    }
}
