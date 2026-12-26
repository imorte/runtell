/* Looks up a name that every computer has, and one that none may have. */
#include "net.h"
#include "probe.h"

static int look_up(const char *name) {
    struct addrinfo *found = NULL;
    int result = getaddrinfo(name, NULL, NULL, &found);
    if (result == 0) freeaddrinfo(found);
    return result;
}

int main(void) {
    start_network();
    if (look_up("localhost") != 0) broken("there is no localhost");
    if (look_up("no-such-host.invalid") == 0) broken("a name exists that must not");
    return 0;
}
