#include "net.h"
#include "probe.h"

#include <string.h>

#ifdef _WIN32
#define ERROR_NOW WSAGetLastError()
#define ERROR_IS(name) (code == WSA##name)
#else
#include <errno.h>
#include <fcntl.h>
#include <sys/select.h>
#include <unistd.h>
#define ERROR_NOW errno
#define ERROR_IS(name) (code == name)
#endif

static net_outcome from_code(int code) {
    if (code == 0) return NET_DONE;
    if (ERROR_IS(ECONNREFUSED)) return NET_REFUSED;
    if (ERROR_IS(EADDRINUSE)) return NET_IN_USE;
    if (ERROR_IS(EINPROGRESS) || ERROR_IS(EWOULDBLOCK)) return NET_LATER;
    return NET_OTHER;
}

static net_outcome from_result(int result) {
    return from_code(result == 0 ? 0 : ERROR_NOW);
}

void start_network(void) {
#ifdef _WIN32
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) broken("no Winsock");
#endif
}

rt_socket open_socket(int type) {
    rt_socket s = socket(AF_INET, type, 0);
    if (s == NO_SOCKET) broken("no socket");
    return s;
}

void close_socket(rt_socket s) {
#ifdef _WIN32
    closesocket(s);
#else
    close(s);
#endif
}

void do_not_wait(rt_socket s) {
#ifdef _WIN32
    u_long on = 1;
    if (ioctlsocket(s, FIONBIO, &on) != 0) broken("cannot make a socket non-blocking");
#else
    if (fcntl(s, F_SETFL, O_NONBLOCK) != 0) broken("cannot make a socket non-blocking");
#endif
}

struct sockaddr_in local(int port) {
    struct sockaddr_in address;
    memset(&address, 0, sizeof address);
    address.sin_family = AF_INET;
    address.sin_port = htons((unsigned short)port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return address;
}

net_outcome bind_socket(rt_socket s, int port) {
    struct sockaddr_in address = local(port);
    return from_result(bind(s, (struct sockaddr *)&address, sizeof address));
}

net_outcome listen_socket(rt_socket s) {
    return from_result(listen(s, 5));
}

net_outcome connect_socket(rt_socket s, int port) {
    struct sockaddr_in address = local(port);
    return from_result(connect(s, (struct sockaddr *)&address, sizeof address));
}

int port_of(rt_socket s) {
    struct sockaddr_in address;
    socklen_t size = sizeof address;
    if (getsockname(s, (struct sockaddr *)&address, &size) != 0) broken("no port");
    return ntohs(address.sin_port);
}

int silent_port(void) {
    rt_socket s = open_socket(SOCK_STREAM);
    if (bind_socket(s, 0) != NET_DONE) broken("no free port");
    int port = port_of(s);
    close_socket(s);
    return port;
}

net_outcome outcome_of(rt_socket s) {
    int code = 0;
    socklen_t size = sizeof code;
    fd_set writable, failed;
    FD_ZERO(&writable);
    FD_ZERO(&failed);
    FD_SET(s, &writable);
    FD_SET(s, &failed); /* where Windows reports it */
    if (select((int)s + 1, NULL, &writable, &failed, NULL) <= 0) broken("select failed");
    if (getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&code, &size) != 0) broken("no SO_ERROR");
    return from_code(code);
}
