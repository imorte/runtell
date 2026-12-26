/*
 * Uses the network of this computer in ways that the observer must see. usage: net_actor
 * <scene> <empty directory> [more]. The expected events are in test_net.c.
 */
#include <alloca.h>
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <link.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <setjmp.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* musl comes without the headers of the system. */
struct netlink_address {
    unsigned short family, unused;
    unsigned port, groups;
};
struct vsock_address {
    unsigned short family, unused;
    unsigned port, computer;
    unsigned char rest[4];
};
struct filter_step {
    unsigned short code;
    unsigned char yes, no;
    unsigned value;
};
struct filter {
    unsigned short length;
    struct filter_step *steps;
};
enum { LOAD = 0x20, IF_EQUAL = 0x15, RETURN = 0x06, FOR_ALL_THREADS = 1 };
#define KILL_PROCESS 0x80000000u
#define ALLOW 0x7fff0000u

static char **args;

/* A scene that cannot do what it is supposed to do ends with this code. */
static void check(int ok, const char *what) {
    if (ok) return;
    fprintf(stderr, "net_actor: %s: %s\n", what, strerror(errno));
    _exit(99);
}

static void pause_ms(int ms) {
    struct timespec t = {ms / 1000, ms % 1000 * 1000000L};
    while (nanosleep(&t, &t) != 0 && errno == EINTR) {
    }
}

static int new_socket(int family, int type) {
    int fd = socket(family, type, 0);
    check(fd >= 0, "socket");
    return fd;
}

/* ---- Addresses ---- */

typedef struct address {
    union {
        struct sockaddr any;
        struct sockaddr_in in;
        struct sockaddr_in6 in6;
        struct sockaddr_un un;
    } u;
    socklen_t size;
} address;

static address ip(const char *text, int port) {
    address a = {.size = sizeof a.u.in};
    if (inet_pton(AF_INET, text, &a.u.in.sin_addr) == 1) {
        a.u.in.sin_family = AF_INET;
        a.u.in.sin_port = htons((unsigned short)port);
    } else {
        a.size = sizeof a.u.in6;
        a.u.in6.sin6_family = AF_INET6;
        a.u.in6.sin6_port = htons((unsigned short)port);
        check(inet_pton(AF_INET6, text, &a.u.in6.sin6_addr) == 1, text);
    }
    return a;
}

/* "@name" has no file. */
static address path(const char *name) {
    address a = {.u.un.sun_family = AF_UNIX};
    size_t length = strlen(name);
    memcpy(a.u.un.sun_path, name, length + 1);
    if (name[0] == '@') a.u.un.sun_path[0] = '\0';
    a.size = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + length + (name[0] != '@'));
    return a;
}

static int try_bind(int fd, address a) {
    return bind(fd, &a.u.any, a.size);
}

static int try_connect(int fd, address a) {
    return connect(fd, &a.u.any, a.size);
}

static address own_address(int fd) {
    address a = {.size = sizeof a.u};
    check(getsockname(fd, &a.u.any, &a.size) == 0, "getsockname");
    return a;
}

/* Waits for connections at a port that the system chooses. */
static int server(const char *where, int limit) {
    address a = ip(where, 0);
    int fd = new_socket(a.u.any.sa_family, SOCK_STREAM);
    check(try_bind(fd, a) == 0 && listen(fd, limit) == 0, "listen");
    return fd;
}

/* The port belongs to a socket that does not listen, so every connection is refused. */
static address nobody(void) {
    int fd = new_socket(AF_INET, SOCK_STREAM);
    check(try_bind(fd, ip("127.0.0.1", 0)) == 0, "bind");
    return own_address(fd);
}

/*
 * A server that takes no more connections: the next one gets no answer. Only the system can
 * tell when that is.
 */
static address busy_server(void) {
    int fd = server("127.0.0.1", 0);
    address a = own_address(fd);
    check(try_connect(new_socket(AF_INET, SOCK_STREAM), a) == 0, "connect to a busy server");
    return a;
}

static void wait_until_writable(int fd) {
    struct pollfd p = {fd, POLLOUT, 0};
    check(poll(&p, 1, 5000) == 1, "poll");
}

static int ask(int fd) {
    int error = -1;
    socklen_t size = sizeof error;
    check(getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) == 0, "getsockopt");
    return error;
}

/* ---- Connections ---- */

static int tcp(void) {
    const char *where = args[0];
    int fd = server(where, 5);
    address a = own_address(fd), b;
    check(listen(fd, 7) == 0, "listen again");
    int client = new_socket(a.u.any.sa_family, SOCK_STREAM);
    check(try_connect(client, a) == 0, "connect");
    check(try_connect(client, a) < 0 && errno == EISCONN, "connect again");
    int other = new_socket(a.u.any.sa_family, SOCK_STREAM);
    check(try_bind(other, ip(where, 0)) == 0, "bind");
    b = own_address(other);
    check(try_connect(new_socket(a.u.any.sa_family, SOCK_STREAM), b) < 0 && errno == ECONNREFUSED,
          "connect to nobody");
    check(try_bind(new_socket(a.u.any.sa_family, SOCK_STREAM), a) < 0 && errno == EADDRINUSE,
          "bind the same");
    /* No bind: the system chooses. */
    check(listen(new_socket(AF_INET, SOCK_STREAM), 1) == 0, "listen anywhere");
    /* An address that this computer does not have. */
    check(try_bind(new_socket(AF_INET, SOCK_STREAM), ip("192.0.2.1", 80)) < 0 &&
              errno == EADDRNOTAVAIL, "bind elsewhere");
    return 0;
}

/* IPv4 through a socket for IPv6 is IPv4. */
static int mapped(void) {
    int fd = server("127.0.0.1", 5);
    address a = own_address(fd);
    address b = ip("::ffff:127.0.0.1", ntohs(a.u.in.sin_port));
    check(try_connect(new_socket(AF_INET6, SOCK_STREAM), b) == 0, "connect");
    return 0;
}

static int pending(void) {
    address a = own_address(server("127.0.0.1", 5)), none = nobody(), busy = busy_server();
    const int later = SOCK_STREAM | SOCK_NONBLOCK;
    int fd = new_socket(AF_INET, later);
    check(try_connect(fd, a) < 0 && errno == EINPROGRESS, "connect");
    wait_until_writable(fd);
    check(ask(fd) == 0 && ask(fd) == 0, "ask");

    fd = new_socket(AF_INET, later);
    check(try_connect(fd, none) < 0 && errno == EINPROGRESS, "connect to nobody");
    wait_until_writable(fd);
    check(ask(dup(fd)) == ECONNREFUSED, "ask by another number");

    /* Others call connect again. */
    fd = new_socket(AF_INET, later);
    check(try_connect(fd, a) < 0 && errno == EINPROGRESS, "connect");
    wait_until_writable(fd);
    check(try_connect(fd, a) == 0, "connect once more");
    fd = new_socket(AF_INET, later);
    check(try_connect(fd, none) < 0 && errno == EINPROGRESS, "connect to nobody");
    wait_until_writable(fd);
    check(try_connect(fd, none) < 0 && errno == ECONNREFUSED, "connect once more");

    /* No error does not mean that it works. */
    fd = new_socket(AF_INET, later);
    check(try_connect(fd, busy) < 0 && errno == EINPROGRESS, "connect to somebody busy");
    check(ask(fd) == 0, "ask too early");
    check(try_connect(fd, busy) < 0 && errno == EALREADY, "connect too early");
    return 0;
}

/* Goes on without ever asking whether it worked. */
static int unasked(void) {
    address a = own_address(server("127.0.0.1", 5));
    int closed = new_socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK);
    int used = new_socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK);
    check(try_connect(closed, a) < 0 && errno == EINPROGRESS, "connect");
    wait_until_writable(closed);
    close(closed);
    check(try_connect(used, a) < 0 && errno == EINPROGRESS, "connect");
    wait_until_writable(used);
    check(write(used, "x", 1) == 1, "write");
    return 0;
}

static void nothing(int signal) {
    (void)signal;
}

/* The other side ends the connection at once, but there was one. */
static void *ask_for_closed(void *context) {
    int listening = *(int *)context, fd = new_socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK);
    char byte;
    check(try_connect(fd, own_address(listening)) < 0 && errno == EINPROGRESS, "connect");
    close(accept(listening, NULL, NULL));
    struct pollfd p = {fd, POLLIN, 0};
    check(poll(&p, 1, 5000) == 1 && recv(fd, &byte, 1, MSG_PEEK) == 0, "the end");
    check(ask(fd) == 0, "ask");
    close(fd);
    return NULL;
}

static void in_thread(void *(*function)(void *), void *context) {
    pthread_t thread;
    check(pthread_create(&thread, NULL, function, context) == 0, "pthread_create");
    pthread_join(thread, NULL);
}

static int thread_asks(void) {
    int fd = server("127.0.0.1", 5);
    in_thread(ask_for_closed, &fd);
    ask_for_closed(&fd);
    return 0;
}

static void *connect_and_end(void *context) {
    int *fds = context;
    check(try_connect(fds[0], own_address(fds[1])) < 0 && errno == EINPROGRESS, "connect");
    return NULL;
}

/* The connection is there only after its thread has ended, and nobody asks. */
static int thread_leaves(void) {
    int fds[2] = {new_socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK), server("127.0.0.1", 0)};
    check(try_connect(new_socket(AF_INET, SOCK_STREAM), own_address(fds[1])) == 0, "connect");
    in_thread(connect_and_end, fds);
    close(accept(fds[1], NULL, NULL));
    wait_until_writable(fds[0]);
    return 0;
}

/* The files in /proc only know the sockets of the network that the thread is in now. */
static void *connect_elsewhere(void *context) {
    int fd = ((int *)context)[0];
    check(try_connect(fd, own_address(((int *)context)[1])) < 0 && errno == EINPROGRESS,
          "connect");
    wait_until_writable(fd);
    return NULL;
}

static int other_network(void) {
    int fds[2] = {new_socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK), server("127.0.0.1", 5)};
    if (unshare(CLONE_NEWUSER | CLONE_NEWNET) != 0) return 77;
    in_thread(connect_elsewhere, fds);
    close(fds[0]); /* so only the end of the thread was a time to find out */
    return 0;
}

/* The same number is a connected socket in the first thread, and another one in this one. */
static void *ask_with_own_descriptors(void *context) {
    int fd = *(int *)context;
    address busy = busy_server();
    check(unshare(CLONE_FILES) == 0, "unshare");
    check(dup2(new_socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK), fd) == fd, "dup2");
    check(try_connect(fd, busy) < 0 && errno == EINPROGRESS, "connect to somebody busy");
    check(ask(fd) == 0, "ask too early");
    return NULL;
}

static int own_descriptors(void) {
    int fd = new_socket(AF_INET, SOCK_STREAM);
    check(try_connect(fd, own_address(server("127.0.0.1", 5))) == 0, "connect");
    in_thread(ask_with_own_descriptors, &fd);
    return 0;
}

static void *no_work(void *context) {
    return context;
}

/* The best of several rounds, because other programs are running as well. */
static double time_threads(void) {
    double best = 1e9;
    for (int round = 0; round < 5; round++) {
        struct timespec from, to;
        clock_gettime(CLOCK_MONOTONIC, &from);
        for (int i = 0; i < 200; i++) in_thread(no_work, NULL);
        clock_gettime(CLOCK_MONOTONIC, &to);
        double time = (double)(to.tv_sec - from.tv_sec) + (double)(to.tv_nsec - from.tv_nsec) / 1e9;
        if (time < best) best = time;
    }
    return best;
}

/* Gives up on many connections, which must not make everything else slow. */
static int gives_up(void) {
    address busy = busy_server(), a = own_address(server("127.0.0.1", 5));
    const int later = SOCK_STREAM | SOCK_NONBLOCK;
    int fd = new_socket(AF_INET, later), moved;
    double before = time_threads();
    check(try_connect(fd, a) < 0 && errno == EINPROGRESS, "connect");
    moved = fcntl(fd, F_DUPFD, 50);
    close(fd);
    for (int i = 0; i < 6000; i++) {
        fd = new_socket(AF_INET, later);
        check(try_connect(fd, busy) < 0 && errno == EINPROGRESS, "connect to somebody busy");
        close(fd);
    }
    double after = time_threads();
    if (after > before * 4 + 0.3) {
        fprintf(stderr, "threads take %.2f s instead of %.2f s\n", after, before);
        return 1;
    }
    /* This one is still there, by another number. */
    wait_until_writable(moved);
    check(ask(moved) == 0, "ask");
    return 0;
}

/* A signal ends the call. The attempt goes on, and later it works. */
static int interrupted(void) {
    struct sigaction action = {.sa_handler = nothing};
    int listening = server("127.0.0.1", 0);
    address a = own_address(listening);
    check(try_connect(new_socket(AF_INET, SOCK_STREAM), a) == 0, "connect");
    sigaction(SIGALRM, &action, NULL);
    ualarm(100000, 0);
    int fd = new_socket(AF_INET, SOCK_STREAM);
    check(try_connect(fd, a) < 0 && errno == EINTR, "connect");
    close(accept(listening, NULL, NULL));
    wait_until_writable(fd);
    check(ask(fd) == 0, "ask");
    /* With SA_RESTART the system makes the same call again. */
    action.sa_flags = SA_RESTART;
    sigaction(SIGALRM, &action, NULL);
    listening = server("127.0.0.1", 0);
    a = own_address(listening);
    check(try_connect(new_socket(AF_INET, SOCK_STREAM), a) == 0, "connect");
    ualarm(100000, 0);
    if (fork() == 0) {
        pause_ms(300);
        close(accept(listening, NULL, NULL));
        _exit(0);
    }
    check(try_connect(new_socket(AF_INET, SOCK_STREAM), a) == 0, "connect with a signal");
    wait(NULL);
    return 0;
}

/* Is killed while it waits for an answer. */
static int hangs(void) {
    address a = busy_server();
    pid_t child = fork();
    if (child == 0) {
        try_connect(new_socket(AF_INET, SOCK_STREAM), a);
        _exit(1);
    }
    pause_ms(300);
    kill(child, SIGKILL);
    waitpid(child, NULL, 0);
    return 0;
}

static int fails(void) {
    int fd = new_socket(AF_INET, SOCK_STREAM), once = 1, ms = 100;
    address a = busy_server();
    setsockopt(fd, IPPROTO_TCP, TCP_SYNCNT, &once, sizeof once);
    setsockopt(fd, IPPROTO_TCP, TCP_USER_TIMEOUT, &ms, sizeof ms);
    check(try_connect(fd, a) < 0 && errno == ETIMEDOUT, "connect without an answer");
    /* Without a network there is not even a way to ourselves. */
    if (unshare(CLONE_NEWUSER | CLONE_NEWNET) != 0) return 77;
    check(try_connect(new_socket(AF_INET, SOCK_STREAM), ip("127.0.0.1", 80)) < 0 &&
              errno == ENETUNREACH, "connect without a network");
    return 0;
}

static void *connect_often(void *context) {
    for (int i = 0; i < 50; i++) {
        int fd = new_socket(AF_INET, SOCK_STREAM);
        check(try_connect(fd, *(address *)context) == 0, "connect");
        close(fd);
    }
    return NULL;
}

static int threads(void) {
    address a = own_address(server("127.0.0.1", 1000));
    pthread_t thread[8];
    for (int i = 0; i < 8; i++) pthread_create(&thread[i], NULL, connect_often, &a);
    for (int i = 0; i < 8; i++) pthread_join(thread[i], NULL);
    return 0;
}

/* Connects and sends at once, without a call of connect. */
static int fast_open(void) {
    address a = own_address(server("127.0.0.1", 5));
    int fd = new_socket(AF_INET, SOCK_STREAM);
    if (sendto(fd, "x", 1, MSG_FASTOPEN, &a.u.any, a.size) != 1) return 77;
    return 0;
}

/* ---- Datagrams ---- */

static int datagrams(void) {
    int receiver = new_socket(AF_INET, SOCK_DGRAM), other = new_socket(AF_INET, SOCK_DGRAM);
    check(try_bind(receiver, ip("127.0.0.1", 0)) == 0, "bind");
    check(try_bind(other, ip("127.0.0.1", 0)) == 0, "bind");
    address a = own_address(receiver), b = own_address(other), none = nobody();
    int fd = new_socket(AF_INET, SOCK_DGRAM);
    struct iovec part = {"x", 1};
    struct msghdr to_b = {.msg_name = &b.u, .msg_namelen = b.size, .msg_iov = &part,
                          .msg_iovlen = 1};
    for (int i = 0; i < 100; i++) {
        check(sendto(fd, "x", 1, 0, &a.u.any, a.size) == 1, "sendto");
        check(sendmsg(fd, &to_b, 0) == 1, "sendmsg");
    }
    /* Another result is news. */
    check(sendto(fd, "x", 1, MSG_OOB, &a.u.any, a.size) < 0, "sendto with a wrong flag");
    /* Several at once, the first one is known already. */
    struct mmsghdr many[2] = {{to_b, 0}, {to_b, 0}};
    many[1].msg_hdr.msg_name = &none.u;
    check(sendmmsg(fd, many, 2, 0) == 2, "sendmmsg");

    int bound = new_socket(AF_INET, SOCK_DGRAM);
    check(try_connect(bound, a) == 0, "connect");
    struct sockaddr nowhere = {.sa_family = AF_UNSPEC};
    check(connect(bound, &nowhere, sizeof nowhere) == 0, "disconnect");
    check(try_connect(bound, b) == 0, "connect");
    /* To the address it is connected to. */
    check(send(bound, "x", 1, 0) == 1, "send");

    /* A port that the program asks for makes it a server. */
    close(receiver);
    check(try_bind(new_socket(AF_INET, SOCK_DGRAM), a) == 0, "bind to a port");
    check(try_bind(new_socket(AF_INET, SOCK_DGRAM), a) < 0 && errno == EADDRINUSE, "bind again");
    return 0;
}

/* ---- Sockets with a path ---- */

static int unix_sockets(void) {
    int fd = new_socket(AF_UNIX, SOCK_STREAM);
    check(mkdir("d", 0755) == 0 && try_bind(fd, path("s")) == 0 && chdir("d") == 0, "bind");
    check(listen(fd, 5) == 0, "listen");
    check(try_connect(new_socket(AF_UNIX, SOCK_STREAM), path("../s")) == 0, "connect");
    check(try_connect(new_socket(AF_UNIX, SOCK_STREAM), path("s")) < 0 && errno == ENOENT,
          "connect to nothing");
    close(fd);
    check(try_connect(new_socket(AF_UNIX, SOCK_STREAM), path("../s")) < 0 &&
              errno == ECONNREFUSED, "connect to nobody");

    char name[40];
    snprintf(name, sizeof name, "@runtell-test-%d", (int)getpid());
    fd = new_socket(AF_UNIX, SOCK_SEQPACKET);
    check(try_bind(fd, path(name)) == 0 && listen(fd, 5) == 0, "listen without a file");
    check(try_connect(new_socket(AF_UNIX, SOCK_SEQPACKET), path(name)) == 0, "connect");

    fd = new_socket(AF_UNIX, SOCK_DGRAM);
    check(try_bind(fd, path("log")) == 0, "bind");
    address log = path("log");
    int sender = new_socket(AF_UNIX, SOCK_DGRAM);
    for (int i = 0; i < 3; i++) {
        check(sendto(sender, "x", 1, 0, &log.u.any, log.size) == 1, "sendto");
    }
    return 0;
}

/* ---- What nobody wants to see ---- */

static int silent(void) {
    struct netlink_address system = {.family = AF_NETLINK};
    int fd = socket(AF_NETLINK, SOCK_RAW, 0), s[2], value;
    socklen_t size = sizeof value;
    check(bind(fd, (struct sockaddr *)&system, sizeof system) == 0, "bind netlink");
    check(connect(fd, (struct sockaddr *)&system, sizeof system) == 0, "connect netlink");
    sendto(fd, "x", 1, 0, (struct sockaddr *)&system, sizeof system);
    check(socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0 && write(s[0], "x", 1) == 1, "socketpair");
    check(getsockopt(s[0], SOL_SOCKET, SO_ERROR, &value, &size) == 0, "getsockopt");
    /* A port for the answers is not a server. */
    check(try_bind(new_socket(AF_INET, SOCK_DGRAM), ip("127.0.0.1", 0)) == 0, "bind");
    /* No sockets at all. */
    address a = ip("127.0.0.1", 9);
    check(try_connect(999, a) < 0 && try_connect(0, a) < 0 && try_bind(999, a) < 0, "no socket");
    check(listen(999, 1) < 0 && listen(0, 1) < 0, "listen without a socket");
    check(connect(new_socket(AF_INET, SOCK_STREAM), (void *)8, 16) < 0, "connect nowhere");
    return 0;
}

/* It has no address that others could read. */
static int other(void) {
    struct vsock_address self = {.family = AF_VSOCK, .port = 9, .computer = 1 /* this one */};
    int fd = socket(AF_VSOCK, SOCK_STREAM, 0);
    if (fd < 0) return 77;
    check(connect(fd, (struct sockaddr *)&self, sizeof self) < 0, "connect");
    return 0;
}

/* ---- Names, with the help of resolver.c ---- */

static void look_up(const char *name, int expected) {
    struct addrinfo *found = NULL;
    int code = getaddrinfo(name, "80", NULL, &found);
    if (code == 0) freeaddrinfo(found);
    if (code != expected) {
        fprintf(stderr, "%s: %d instead of %d\n", name, code, expected);
        _exit(99);
    }
}

static int names(void) {
    look_up("one.test", 0);
    look_up("many.test", 0);
    look_up("missing.test", EAI_NONAME);
    look_up("no-address.test", EAI_NODATA);
    look_up("again.test", EAI_AGAIN);
    look_up("broken.test", EAI_FAIL);
    look_up("nested.test", 0);
    /* No names. */
    look_up("127.0.0.1", 0);
    look_up("::1", 0);
    look_up(NULL, 0);
    return 0;
}

static sigjmp_buf back;
static volatile int way, step;

#ifdef __GLIBC__
/* What longjmp is in programs that are built with checks. */
extern void __longjmp_chk(struct __jmp_buf_tag *to, int value) __attribute__((noreturn));
#else
#define __longjmp_chk siglongjmp
#endif

static void leave(int signal) {
    (void)signal;
    if (way == 0) siglongjmp(back, 1);
    if (way == 1) longjmp(back, 1);
    if (way == 2) _longjmp(back, 1);
    __longjmp_chk(back, 1);
}

/* Most of what a lookup that was left has had on the stack is still there. */
__attribute__((noinline)) static void connect_below(size_t size, address a) {
    volatile char *space = alloca(size + 1);
    space[0] = 0;
    check(try_connect(new_socket(AF_INET, SOCK_STREAM), a) == 0, "connect");
}

/* Programs that lose patience, and what they do then is not a part of the lookup. */
static int impatient(void) {
    static const size_t sizes[] = {0, 400, 1000, 5000};
    address a = own_address(server("127.0.0.1", 50));
    signal(SIGALRM, leave);
    for (way = 0; way < 4; way++) {
        for (step = 0; step < 4; step++) {
            if (sigsetjmp(back, 1) == 0) {
                ualarm(20000, 0);
                look_up("slow.test", 0);
            }
            connect_below(sizes[step], a);
        }
    }
    look_up("one.test", 0);
    if (fork() == 0) {
        signal(SIGALRM, SIG_DFL);
        ualarm(100000, 0);
        look_up("slow.test", 0);
    }
    wait(NULL);
    return 0;
}

/* In resolver.c. One program is without it. */
extern volatile int first_waits __attribute__((weak));
extern volatile int second_waits __attribute__((weak));
extern volatile int lookups_may_end __attribute__((weak));

static void *look_up_and_connect(void *context) {
    look_up("waits.test", 0);
    connect_below(1000, *(address *)context);
    return NULL;
}

static void *leave_and_connect(void *context) {
    if (sigsetjmp(back, 1) == 0) look_up("waits-too.test", 0);
    connect_below(1000, *(address *)context);
    return NULL;
}

/* All threads get a filter while they look up something, and must not call prctl any more. */
static int filtered(void) {
    struct filter_step steps[] = {
        {LOAD, 0, 0, 0 /* the number of the call */},
        {IF_EQUAL, 0, 1, SYS_prctl},
        {RETURN, 0, 0, KILL_PROCESS},
        {RETURN, 0, 0, ALLOW},
    };
    struct filter filter = {4, steps};
    address a = own_address(server("127.0.0.1", 5));
    pthread_t waits, leaves;
    signal(SIGALRM, leave);
    pthread_create(&leaves, NULL, leave_and_connect, &a);
    pthread_create(&waits, NULL, look_up_and_connect, &a);
    while (!first_waits || !second_waits) pause_ms(1);
    check(prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0, "prctl");
    check(syscall(SYS_seccomp, 1, FOR_ALL_THREADS, &filter) == 0, "seccomp");
    pthread_kill(leaves, SIGALRM);
    pthread_join(leaves, NULL);
    lookups_may_end = 1;
    pthread_join(waits, NULL);
    return 0;
}

static volatile int loader_busy, loader_may_go_on;

static int keep_loader_busy(struct dl_phdr_info *info, size_t size, void *context) {
    (void)info, (void)size, (void)context;
    loader_busy = 1;
    while (!loader_may_go_on) pause_ms(1);
    return 1;
}

static void *use_loader(void *context) {
    dl_iterate_phdr(keep_loader_busy, NULL);
    return context;
}

/* Another thread has the lock of the loader, and in the child nobody will give it back. */
static int forks(void) {
    pthread_t thread;
    int status;
    pthread_create(&thread, NULL, use_loader, NULL);
    while (!loader_busy) pause_ms(1);
    pid_t child = fork();
    if (child == 0) {
        alarm(5);
        look_up("one.test", 0);
        _exit(0);
    }
    check(waitpid(child, &status, 0) == child && status == 0, "a lookup in the child");
    loader_may_go_on = 1;
    pthread_join(thread, NULL);
    return 0;
}

/* The real functions of the C library. */
static int real_names(void) {
    struct hostent host, *found;
    char small[8], large[4096];
    int error;
    look_up("localhost", 0);
    check(gethostbyname("localhost") != NULL, "gethostbyname");
    check(gethostbyname2("localhost", AF_INET) != NULL, "gethostbyname2");
    check(gethostbyname_r("localhost", &host, small, sizeof small, &found, &error) == ERANGE,
          "gethostbyname_r without room");
    check(gethostbyname_r("localhost", &host, large, sizeof large, &found, &error) == 0 && found,
          "gethostbyname_r");
    check(gethostbyname2_r("localhost", AF_INET, &host, large, sizeof large, &found, &error) == 0 &&
              found, "gethostbyname2_r");
    /* Works without a place for the error, with glibc only for an address. */
    check(gethostbyname_r("127.0.0.1", &host, large, sizeof large, &found, NULL) == 0 && found,
          "gethostbyname_r without an error");
    check(gethostbyname2_r("127.0.0.1", AF_INET, &host, large, sizeof large, &found, NULL) == 0 &&
              found, "gethostbyname2_r without an error");
    struct addrinfo numeric = {.ai_flags = AI_NUMERICHOST}, *list;
    check(getaddrinfo("localhost", NULL, &numeric, &list) == EAI_NONAME, "numeric");
    return 0;
}

static const struct {
    const char *name;
    int (*play)(void);
} scenes[] = {
    {"tcp", tcp},
    {"mapped", mapped},
    {"pending", pending},
    {"unasked", unasked},
    {"thread-asks", thread_asks},
    {"thread-leaves", thread_leaves},
    {"other-network", other_network},
    {"own-descriptors", own_descriptors},
    {"gives-up", gives_up},
    {"interrupted", interrupted},
    {"hangs", hangs},
    {"fails", fails},
    {"threads", threads},
    {"fast-open", fast_open},
    {"datagrams", datagrams},
    {"unix", unix_sockets},
    {"silent", silent},
    {"other", other},
    {"names", names},
    {"impatient", impatient},
    {"filtered", filtered},
    {"forks", forks},
    {"real-names", real_names},
};

int main(int argc, char **argv) {
    if (argc < 3 || chdir(argv[2]) != 0) return 98;
    args = argv + 3;
    for (size_t i = 0; i < sizeof scenes / sizeof *scenes; i++) {
        if (strcmp(argv[1], scenes[i].name) == 0) return scenes[i].play();
    }
    return 98;
}
