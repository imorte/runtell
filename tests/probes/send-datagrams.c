/* Sends three datagrams to a socket of its own. */
#include "net.h"
#include "probe.h"

int main(void) {
    start_network();
    rt_socket receiver = open_socket(SOCK_DGRAM), sender = open_socket(SOCK_DGRAM);
    if (bind_socket(receiver, 0) != NET_DONE) broken("no free port");
    struct sockaddr_in address = local(port_of(receiver));
    for (int i = 0; i < 3; i++) {
        if (sendto(sender, "x", 1, 0, (struct sockaddr *)&address, sizeof address) != 1) {
            broken("cannot send");
        }
    }
    close_socket(sender);
    close_socket(receiver);
    return 0;
}
