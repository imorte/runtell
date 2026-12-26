/*
 * Uses the network in every way that Runtell must see, and never leaves this computer. The
 * argument says what to do. The last line of the output has the ports, which are different
 * every time; everything else must be the same with and without Runtell.
 */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>

#include <afunix.h>
#include <mswsock.h>
#include <process.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef union address {
    struct sockaddr any;
    struct sockaddr_in ipv4;
    struct sockaddr_in6 ipv6;
    SOCKADDR_UN path;
    SOCKADDR_STORAGE space;
} address;

static int ports[26], port_count;

/* Prints the result of a call that returns 0 if all went well, and its error. */
#define SHOW(call)                                                                                 \
    do {                                                                                           \
        WSASetLastError(4242);                                                                     \
        int result_ = (int)(call), error_ = WSAGetLastError();                                     \
        printf("%s: %d, error %d\n", #call, result_, result_ ? error_ : 0);                        \
    } while (0)

/* The same for a call that returns TRUE. */
#define SHOW_TRUE(call) SHOW((call) ? 0 : -1)

static void stop(const char *what) {
    printf("%s: error %d\n", what, WSAGetLastError());
    exit(1);
}

static int remember(int port) {
    ports[port_count++] = port;
    return port;
}

static address loopback(int family, int port) {
    address a;
    memset(&a, 0, sizeof a);
    a.any.sa_family = (ADDRESS_FAMILY)family;
    a.ipv4.sin_port = htons((u_short)port); /* in the same place for both */
    if (family == AF_INET) a.ipv4.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    else a.ipv6.sin6_addr = in6addr_loopback;
    return a;
}

static int length_of(const address *a) {
    return a->any.sa_family == AF_INET    ? (int)sizeof a->ipv4
           : a->any.sa_family == AF_INET6 ? (int)sizeof a->ipv6
                                          : (int)sizeof a->path;
}

static SOCKET new_socket(int family, int type) {
    SOCKET s = socket(family, type, 0);
    if (s == INVALID_SOCKET) stop("socket");
    return s;
}

/* A socket at a port that the system chooses. The address goes to `at`. */
static SOCKET bound(int family, int type, address *at) {
    SOCKET s = new_socket(family, type);
    int length = sizeof *at;
    *at = loopback(family, 0);
    if (bind(s, &at->any, length_of(at)) != 0) stop("bind");
    if (getsockname(s, &at->any, &length) != 0) stop("getsockname");
    remember(ntohs(at->ipv4.sin_port));
    return s;
}

static SOCKET server(int family, address *at) {
    SOCKET s = bound(family, SOCK_STREAM, at);
    if (listen(s, SOMAXCONN) != 0) stop("listen");
    return s;
}

/* An address where nobody listens. */
static address nobody(int family, int type) {
    address at;
    closesocket(bound(family, type, &at));
    return at;
}

static int connect_to(SOCKET s, const address *a) {
    return connect(s, &a->any, length_of(a));
}

/* ---- The usual way ---- */

static void connections(void) {
    address at, none = nobody(AF_INET, SOCK_STREAM);
    SOCKET s = server(AF_INET, &at), c[4];
    for (int i = 0; i < 4; i++) c[i] = new_socket(AF_INET, SOCK_STREAM);
    SHOW(connect_to(c[0], &at));
    SHOW(connect_to(c[0], &at)); /* is connected already, so nothing happens */
    SHOW(WSAConnect(c[1], &at.any, length_of(&at), NULL, NULL, NULL, NULL));
    SHOW(connect_to(c[2], &none));
    SHOW(connect(c[3], NULL, 0));
    SHOW(connect_to(12345677, &at));
    for (int i = 0; i < 4; i++) closesocket(c[i]);
    closesocket(s);
}

/* Windows tries three times before it gives up, which takes two seconds. */
static void blocked(void) {
    address none = nobody(AF_INET, SOCK_STREAM);
    connect_to(new_socket(AF_INET, SOCK_STREAM), &none);
}

static void connections6(void) {
    address at, at4, any = {{0}}, mapped;
    DWORD off = 0;
    int length = sizeof any;
    SOCKET s = server(AF_INET6, &at), s4 = server(AF_INET, &at4);
    SOCKET c = new_socket(AF_INET6, SOCK_STREAM), both = new_socket(AF_INET6, SOCK_STREAM);
    SOCKET all = new_socket(AF_INET6, SOCK_STREAM);
    SHOW(connect_to(c, &at));
    mapped = loopback(AF_INET6, ntohs(at4.ipv4.sin_port));
    memset(&mapped.ipv6.sin6_addr, 0, 10);
    memset((char *)&mapped.ipv6.sin6_addr + 10, 0xff, 2);
    memcpy((char *)&mapped.ipv6.sin6_addr + 12, &at4.ipv4.sin_addr, 4);
    setsockopt(both, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&off, sizeof off);
    SHOW(connect_to(both, &mapped));
    any.ipv6.sin6_family = AF_INET6;
    SHOW(bind(all, &any.any, sizeof any.ipv6));
    SHOW(listen(all, 1));
    getsockname(all, &any.any, &length);
    remember(ntohs(any.ipv6.sin6_port));
    closesocket(c);
    closesocket(both);
    closesocket(all);
    closesocket(s);
    closesocket(s4);
}

static void listening(void) {
    address at, free_port = nobody(AF_INET, SOCK_DGRAM), other;
    BOOL alone = TRUE;
    SOCKET s = server(AF_INET, &at), second = new_socket(AF_INET, SOCK_STREAM);
    SOCKET unbound = new_socket(AF_INET, SOCK_STREAM);
    SOCKET u = new_socket(AF_INET, SOCK_DGRAM), v = new_socket(AF_INET, SOCK_DGRAM);
    setsockopt(second, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&alone, sizeof alone);
    SHOW(bind(second, &at.any, length_of(&at)));
    SHOW(listen(unbound, 1));
    SHOW(bind(u, &free_port.any, length_of(&free_port)));
    SHOW(bind(v, &free_port.any, length_of(&free_port)));
    other = loopback(AF_INET, 0);
    other.ipv4.sin_addr.s_addr = htonl(0xc0000201); /* 192.0.2.1 is not an address of ours */
    SHOW(bind(v, &other.any, length_of(&other)));
    closesocket(s);
    closesocket(second);
    closesocket(unbound);
    closesocket(u);
    closesocket(v);
}

/* ---- Without waiting ---- */

static SOCKET start(const address *to) {
    SOCKET s = new_socket(AF_INET, SOCK_STREAM);
    u_long yes = 1;
    ioctlsocket(s, FIONBIO, &yes);
    int result = connect_to(s, to), error = WSAGetLastError();
    printf("connect: %d, error %d\n", result, error);
    return s;
}

static void wait_for(SOCKET s) {
    fd_set writable, failed;
    struct timeval most = {20, 0};
    FD_ZERO(&writable);
    FD_ZERO(&failed);
    FD_SET(s, &writable);
    FD_SET(s, &failed);
    int n = select(0, NULL, &writable, &failed, &most);
    printf("select: %d, connected %d, failed %d\n", n, FD_ISSET(s, &writable) != 0,
           FD_ISSET(s, &failed) != 0);
}

static void ask(SOCKET s) {
    int error = -1, size = sizeof error;
    int result = getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&error, &size);
    printf("SO_ERROR: %d %d\n", result, error);
}

static void later(const wchar_t *how) {
    bool fails = wcschr(how, L'-') != NULL;
    address at;
    SOCKET s = INVALID_SOCKET;
    if (fails) at = nobody(AF_INET, SOCK_STREAM);
    else s = server(AF_INET, &at);
    if (wcsncmp(how, L"events", 6) == 0) {
        WSANETWORKEVENTS events;
        SOCKET c = new_socket(AF_INET, SOCK_STREAM);
        WSAEVENT event = WSACreateEvent();
        WSAEventSelect(c, event, FD_CONNECT);
        SHOW(connect_to(c, &at));
        printf("wait: %lu\n", WSAWaitForMultipleEvents(1, &event, TRUE, 20000, FALSE));
        SHOW(WSAEnumNetworkEvents(c, event, &events));
        printf("%ld %d\n", events.lNetworkEvents, events.iErrorCode[FD_CONNECT_BIT]);
        closesocket(c);
    } else {
        SOCKET c = start(&at);
        if (wcsncmp(how, L"early", 5) == 0) ask(c);
        else wait_for(c);
        if (wcsncmp(how, L"ask", 3) == 0) ask(c);
        if (wcsncmp(how, L"ask", 3) == 0) ask(c); /* the error is gone, and nothing is new */
        if (wcsncmp(how, L"again", 5) == 0) SHOW(connect_to(c, &at));
        SHOW(closesocket(c));
    }
    closesocket(s);
}

/* ---- Overlapped ---- */

static LPFN_CONNECTEX connect_ex(SOCKET s) {
    static const GUID id = WSAID_CONNECTEX;
    LPFN_CONNECTEX f = NULL;
    DWORD n;
    if (WSAIoctl(s, SIO_GET_EXTENSION_FUNCTION_POINTER, (void *)&id, sizeof id, &f, sizeof f, &n,
                 NULL, NULL) != 0) {
        stop("ConnectEx");
    }
    return f;
}

static void overlapped(const wchar_t *how) {
    bool fails = wcschr(how, L'-') != NULL;
    address at, own = loopback(AF_INET, 0);
    SOCKET s = INVALID_SOCKET, c = new_socket(AF_INET, SOCK_STREAM);
    OVERLAPPED o;
    HANDLE port = NULL;
    DWORD n = 0, flags = 0;
    BOOL ok = FALSE;
    if (fails) at = nobody(AF_INET, SOCK_STREAM);
    else s = server(AF_INET, &at);
    memset(&o, 0, sizeof o);
    if (wcsncmp(how, L"port", 4) == 0 || wcsncmp(how, L"many", 4) == 0) {
        port = CreateIoCompletionPort((HANDLE)c, NULL, 7, 0);
    } else {
        o.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    }
    if (bind(c, &own.any, length_of(&own)) != 0) stop("bind");
    ok = connect_ex(c)(c, &at.any, length_of(&at), NULL, 0, NULL, &o);
    printf("ConnectEx: %d, error %d\n", ok, ok ? 0 : WSAGetLastError());
    if (wcsncmp(how, L"port", 4) == 0) {
        ULONG_PTR key = 0;
        OVERLAPPED *done = NULL;
        ok = GetQueuedCompletionStatus(port, &n, &key, &done, 20000);
        printf("completed: %d, error %lu, key %d\n", ok, ok ? 0 : GetLastError(), (int)key);
    } else if (wcsncmp(how, L"many", 4) == 0) {
        OVERLAPPED_ENTRY entries[4];
        ULONG count = 0;
        ok = GetQueuedCompletionStatusEx(port, entries, 4, &count, 20000, FALSE);
        printf("completed: %d, %lu, status %lx\n", ok, count, (unsigned long)o.Internal);
    } else if (wcsncmp(how, L"socket", 6) == 0) {
        ok = WSAGetOverlappedResult(c, &o, &n, TRUE, &flags);
        printf("completed: %d, error %d\n", ok, ok ? 0 : WSAGetLastError());
    } else if (wcsncmp(how, L"file", 4) == 0) {
        ok = GetOverlappedResult((HANDLE)c, &o, &n, TRUE);
        printf("completed: %d, error %lu\n", ok, ok ? 0 : GetLastError());
    } else if (wcsncmp(how, L"cancel", 6) == 0) {
        CancelIoEx((HANDLE)c, &o);
        ok = GetOverlappedResult((HANDLE)c, &o, &n, TRUE);
        printf("completed: %d, error %lu\n", ok, ok ? 0 : GetLastError());
    } else {
        WaitForSingleObject(o.hEvent, 20000); /* and nothing else */
    }
    if (!fails) SHOW(setsockopt(c, SOL_SOCKET, SO_UPDATE_CONNECT_CONTEXT, NULL, 0));
    closesocket(c);
    closesocket(s);
}

/* ---- Datagrams ---- */

static SOCKET sender;
static address target;

static unsigned __stdcall keep_sending(void *unused) {
    (void)unused;
    for (int i = 0; i < 250; i++) {
        if (sendto(sender, "x", 1, 0, &target.any, length_of(&target)) != 1) return 1;
    }
    return 0;
}

static void datagrams(void) {
    static const GUID id = WSAID_WSASENDMSG;
    LPFN_WSASENDMSG send_ex = NULL;
    address at[6];
    SOCKET each[6], connected = new_socket(AF_INET, SOCK_DGRAM);
    SOCKET v6 = new_socket(AF_INET6, SOCK_DGRAM);
    HANDLE threads[4];
    char data[] = "x";
    WSABUF buffer = {1, data};
    DWORD n;
    sender = new_socket(AF_INET, SOCK_DGRAM);
    for (int i = 0; i < 6; i++) each[i] = bound(i == 4 ? AF_INET6 : AF_INET, SOCK_DGRAM, &at[i]);
    for (int i = 0; i < 3; i++) {
        memset(at[0].ipv4.sin_zero, i, 8); /* means nothing */
        if (sendto(sender, "x", 1, 0, &at[0].any, length_of(&at[0])) != 1) stop("sendto");
    }
    SHOW(WSASendTo(sender, &buffer, 1, &n, 0, &at[1].any, length_of(&at[1]), NULL, NULL));
    WSAMSG message = {&at[2].any, 0, &buffer, 1, {0, NULL}, 0};
    message.namelen = length_of(&at[2]);
    SHOW(WSASendMsg(sender, &message, 0, &n, NULL, NULL));
    message.name = &at[1].any;
    WSAIoctl(sender, SIO_GET_EXTENSION_FUNCTION_POINTER, (void *)&id, sizeof id, &send_ex,
             sizeof send_ex, &n, NULL, NULL);
    SHOW(send_ex(sender, &message, 0, &n, NULL, NULL));
    SHOW(connect_to(connected, &at[3]));
    SHOW(connect_to(connected, &at[3]));
    SHOW(send(connected, "x", 1, 0) == 1 ? 0 : -1);
    SHOW(sendto(v6, "x", 1, 0, &at[4].any, length_of(&at[4])) == 1 ? 0 : -1);
    target = at[5];
    for (int i = 0; i < 4; i++) {
        threads[i] = (HANDLE)_beginthreadex(NULL, 0, keep_sending, NULL, 0, NULL);
    }
    WaitForMultipleObjects(4, threads, TRUE, INFINITE);
    for (int i = 0; i < 6; i++) closesocket(each[i]);
}

/* ---- Unix sockets ---- */

static address unix_address(const char *path) {
    address a;
    memset(&a, 0, sizeof a);
    a.path.sun_family = AF_UNIX;
    strcpy(a.path.sun_path, path);
    return a;
}

static void unix_sockets(void) {
    address at = unix_address("here.sock"), none = unix_address("none.sock");
    address nowhere = unix_address("no-dir\\none.sock");
    SOCKET s = socket(AF_UNIX, SOCK_STREAM, 0), c[5];
    if (s == INVALID_SOCKET) stop("unix sockets");
    for (int i = 0; i < 5; i++) c[i] = new_socket(AF_UNIX, SOCK_STREAM);
    SHOW(bind(s, &at.any, length_of(&at)));
    SHOW(listen(s, 1));
    SHOW(connect_to(c[0], &at));
    SHOW(connect_to(c[1], &none));
    SHOW(connect_to(c[2], &nowhere));
    SHOW(bind(c[3], &at.any, length_of(&at)));
    closesocket(s);
    SHOW(connect_to(c[4], &at));
    for (int i = 0; i < 5; i++) closesocket(c[i]);
    DeleteFileA("here.sock");
}

/* ---- Names ---- */

static int look_up(const char *name, int flags) {
    struct addrinfo hints, *found = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_flags = flags;
    int code = getaddrinfo(name, "80", &hints, &found);
    if (!code) freeaddrinfo(found);
    return code;
}

static int look_up_wide(const wchar_t *name) {
    ADDRINFOW *found = NULL;
    int code = GetAddrInfoW(name, NULL, NULL, &found);
    if (!code) FreeAddrInfoW(found);
    return code;
}

static HANDLE finished;
static DWORD outcome;

static void CALLBACK on_found(DWORD error, DWORD size, WSAOVERLAPPED *o) {
    (void)size;
    (void)o;
    outcome = error;
    SetEvent(finished);
}

/* With `how` 0 it waits, with 1 a function is called, with 2 there is an event. */
static int look_up_ex(const wchar_t *name, int how) {
    ADDRINFOEXW *found = NULL;
    WSAOVERLAPPED o;
    memset(&o, 0, sizeof o);
    finished = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (how == 2) o.hEvent = finished;
    int code = GetAddrInfoExW(name, NULL, NS_DNS, NULL, NULL, &found, NULL, how ? &o : NULL,
                              how == 1 ? on_found : NULL, NULL);
    if (code == WSA_IO_PENDING) {
        WaitForSingleObject(finished, 30000);
        code = how == 1 ? (int)outcome : GetAddrInfoExOverlappedResult(&o);
    }
    if (found) FreeAddrInfoExW(found);
    return code;
}

static void names(void) {
    address at;
    SOCKET s = server(AF_INET, &at), c = new_socket(AF_INET, SOCK_STREAM);
    SOCKET d = new_socket(AF_INET6, SOCK_STREAM), e = new_socket(AF_INET, SOCK_STREAM);
    wchar_t service[10];
    swprintf(service, 10, L"%d", ports[0]);
    SHOW(look_up("localhost", 0));
    SHOW(look_up("no-such-host.invalid", 0));
    SHOW(look_up("127.0.0.1", 0));
    SHOW(look_up("::1", 0));
    SHOW(look_up("localhost", AI_NUMERICHOST));
    SHOW(look_up(NULL, 0));
    SHOW(look_up_wide(L"LocalHost"));
    SHOW(gethostbyname("localhost") ? 0 : -1);
    SHOW(gethostbyname("no-such-host.invalid") ? 0 : -1);
    SHOW(gethostbyname("127.0.0.1") ? 0 : -1);
    for (int how = 0; how < 3; how++) {
        printf("GetAddrInfoEx %d\n", how);
        SHOW(look_up_ex(L"localhost", how));
        SHOW(look_up_ex(L"no-such-host.invalid", how));
    }
    SHOW_TRUE(WSAConnectByNameW(c, L"localhost", service, NULL, NULL, NULL, NULL, NULL, NULL));
    SHOW_TRUE(WSAConnectByNameW(d, L"no-such-host.invalid", L"80", NULL, NULL, NULL, NULL, NULL,
                                NULL));
    struct {
        INT count;
        SOCKET_ADDRESS each[1];
    } list = {1, {{&at.any, sizeof at.ipv4}}};
    SHOW_TRUE(WSAConnectByList(e, (SOCKET_ADDRESS_LIST *)(void *)&list, NULL, NULL, NULL, NULL,
                               NULL, NULL));
    closesocket(c);
    closesocket(d);
    closesocket(e);
    closesocket(s);
}

/* ---- */

int wmain(int argc, wchar_t **argv) {
    WSADATA data;
    const wchar_t *action = argc > 1 ? argv[1] : L"", *how = argc > 2 ? argv[2] : L"";
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) return 1;
    setvbuf(stdout, NULL, _IONBF, 0);
    if (wcscmp(action, L"connections") == 0) connections();
    else if (wcscmp(action, L"connections6") == 0) connections6();
    else if (wcscmp(action, L"blocked") == 0) blocked();
    else if (wcscmp(action, L"listening") == 0) listening();
    else if (wcscmp(action, L"later") == 0) later(how);
    else if (wcscmp(action, L"overlapped") == 0) overlapped(how);
    else if (wcscmp(action, L"datagrams") == 0) datagrams();
    else if (wcscmp(action, L"unix") == 0) unix_sockets();
    else if (wcscmp(action, L"names") == 0) names();
    else return 2;
    printf("ports");
    for (int i = 0; i < port_count; i++) printf(" %d", ports[i]);
    printf("\n");
    return 0;
}
