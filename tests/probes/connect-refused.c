/* Connects to a port that nobody listens at. */
#include "net.h"
#include "probe.h"

int main(void) {
    start_network();
    rt_socket client = open_socket(SOCK_STREAM);
    if (connect_socket(client, silent_port()) != NET_REFUSED) broken("it was not refused");
    close_socket(client);
    return 0;
}
