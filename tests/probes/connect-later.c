/* Connects without waiting, once to a server and once to nobody, and asks later. */
#include "net.h"
#include "probe.h"

int main(void) {
    start_network();
    rt_socket server = open_socket(SOCK_STREAM);
    rt_socket first = open_socket(SOCK_STREAM), second = open_socket(SOCK_STREAM);
    if (bind_socket(server, 0) != NET_DONE || listen_socket(server) != NET_DONE) {
        broken("cannot listen");
    }
    do_not_wait(first);
    do_not_wait(second);
    if (connect_socket(first, port_of(server)) != NET_LATER) broken("it did not take a while");
    if (outcome_of(first) != NET_DONE) broken("cannot connect");
    /* Some systems know at once that there is nobody. */
    net_outcome result = connect_socket(second, silent_port());
    if (result == NET_LATER) result = outcome_of(second);
    if (result != NET_REFUSED) broken("it was not refused");
    close_socket(first);
    close_socket(second);
    close_socket(server);
    return 0;
}
