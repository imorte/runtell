/* Listens at a port the system chooses, and connects to it. */
#include "net.h"
#include "probe.h"

int main(void) {
    start_network();
    rt_socket server = open_socket(SOCK_STREAM), client = open_socket(SOCK_STREAM);
    if (bind_socket(server, 0) != NET_DONE || listen_socket(server) != NET_DONE) {
        broken("cannot listen");
    }
    if (connect_socket(client, port_of(server)) != NET_DONE) broken("cannot connect");
    close_socket(client);
    close_socket(server);
    return 0;
}
