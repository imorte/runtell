/* Two servers want the same port. */
#include "net.h"
#include "probe.h"

int main(void) {
    start_network();
    rt_socket first = open_socket(SOCK_STREAM), second = open_socket(SOCK_STREAM);
    if (bind_socket(first, 0) != NET_DONE || listen_socket(first) != NET_DONE) {
        broken("cannot listen");
    }
    if (bind_socket(second, port_of(first)) != NET_IN_USE) broken("the port was free");
    close_socket(second);
    close_socket(first);
    return 0;
}
