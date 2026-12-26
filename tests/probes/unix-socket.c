/* A socket with a path: a server, a client, and a client that finds nothing. */
#include "net.h"
#include "probe.h"

#include <errno.h>
#include <string.h>
#include <unistd.h>

static struct sockaddr_un named(const char *path) {
    struct sockaddr_un address;
    memset(&address, 0, sizeof address);
    address.sun_family = AF_UNIX;
    strncpy(address.sun_path, path, sizeof address.sun_path - 1);
    return address;
}

int main(void) {
    struct sockaddr_un address = named("s.sock"), nothing = named("nothing.sock");
    int server = socket(AF_UNIX, SOCK_STREAM, 0), client = socket(AF_UNIX, SOCK_STREAM, 0);
    if (bind(server, (struct sockaddr *)&address, sizeof address) != 0 || listen(server, 5) != 0) {
        broken("cannot listen");
    }
    if (connect(client, (struct sockaddr *)&nothing, sizeof nothing) == 0 || errno != ENOENT) {
        broken("there is a socket that should not be there");
    }
    if (connect(client, (struct sockaddr *)&address, sizeof address) != 0) {
        broken("cannot connect");
    }
    close(client);
    close(server);
    WANT(DONE, delete_file("s.sock"));
    return 0;
}
