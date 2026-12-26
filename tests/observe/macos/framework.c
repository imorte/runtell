/* Connects to a server of its own with Network.framework, which does not use libc for all. */
#include <Network/Network.h>
#include <arpa/inet.h>
#include <dispatch/dispatch.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

int main(int argc, char **argv) {
    struct sockaddr_in here = {.sin_len = sizeof here, .sin_family = AF_INET,
                               .sin_addr = {htonl(INADDR_LOOPBACK)}};
    socklen_t length = sizeof here;
    int server = socket(AF_INET, SOCK_STREAM, 0);
    char port[10];
    if (argc != 2 || bind(server, (struct sockaddr *)&here, length) != 0 ||
        listen(server, 5) != 0 || getsockname(server, (struct sockaddr *)&here, &length) != 0) {
        return 1;
    }
    snprintf(port, sizeof port, "%d", ntohs(here.sin_port));
    nw_connection_t connection = nw_connection_create(
        nw_endpoint_create_host(argv[1], port),
        nw_parameters_create_secure_tcp(NW_PARAMETERS_DISABLE_PROTOCOL,
                                        NW_PARAMETERS_DEFAULT_CONFIGURATION));
    dispatch_semaphore_t decided = dispatch_semaphore_create(0);
    nw_connection_set_queue(connection, dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0));
    nw_connection_set_state_changed_handler(
        connection, ^(nw_connection_state_t state, nw_error_t error) {
          (void)error;
          if (state != nw_connection_state_ready && state != nw_connection_state_waiting &&
              state != nw_connection_state_failed) {
              return;
          }
          printf("ready %d\n", state == nw_connection_state_ready);
          dispatch_semaphore_signal(decided);
        });
    nw_connection_start(connection);
    dispatch_semaphore_wait(decided, dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_SEC));
    fflush(stdout);
    _exit(0);
}
