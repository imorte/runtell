/*
 * Uses the network of this computer and its environment in known ways. Like actor.c it
 * prints what every call returned; ports that the system has chosen are not printed.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/ip_icmp.h>
#include <poll.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <spawn.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/kern_control.h>
#include <sys/socket.h>
#include <sys/sys_domain.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#pragma clang diagnostic ignored "-Wdeprecated-declarations"

extern char **environ;

/* Prints success or errno. */
#define TRY(call)                                                            \
    do {                                                                     \
        errno = 0;                                                           \
        long result = (long)(call);                                          \
        printf("%s: %s %d\n", #call, result == -1 ? "-1" : "ok", errno);     \
    } while (0)

typedef struct address {
    union {
        struct sockaddr any;
        struct sockaddr_in in;
        struct sockaddr_in6 in6;
        struct sockaddr_un un;
    } u;
    socklen_t length;
} address;

/* ---- Addresses and sockets ---- */

static address at(const char *text, int port) {
    address a;
    memset(&a, 0, sizeof a);
    if (strchr(text, ':')) {
        a.length = a.u.in6.sin6_len = sizeof a.u.in6;
        a.u.in6.sin6_family = AF_INET6;
        a.u.in6.sin6_port = htons((uint16_t)port);
        inet_pton(AF_INET6, text, &a.u.in6.sin6_addr);
    } else if (*text >= '0' && *text <= '9') {
        a.length = a.u.in.sin_len = sizeof a.u.in;
        a.u.in.sin_family = AF_INET;
        a.u.in.sin_port = htons((uint16_t)port);
        inet_pton(AF_INET, text, &a.u.in.sin_addr);
    } else {
        a.u.un.sun_family = AF_UNIX;
        strlcpy(a.u.un.sun_path, text, sizeof a.u.un.sun_path);
        a.length = a.u.un.sun_len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + strlen(text));
    }
    return a;
}

static address address_of(int fd) {
    address a;
    memset(&a, 0, sizeof a);
    a.length = sizeof a.u;
    getsockname(fd, &a.u.any, &a.length);
    return a;
}

static int stream(int family) {
    return socket(family, SOCK_STREAM, 0);
}

static int datagram(int family) {
    return socket(family, SOCK_DGRAM, 0);
}

static int bound(int fd, const char *text, int port) {
    address a = at(text, port);
    return bind(fd, &a.u.any, a.length);
}

static int connected(int fd, address a) {
    return connect(fd, &a.u.any, a.length);
}

/* A tcp server at a port that the system has chosen. */
static int serve(const char *text, int backlog) {
    int fd = stream(strchr(text, ':') ? AF_INET6 : AF_INET);
    if (bound(fd, text, 0) != 0 || listen(fd, backlog) != 0) perror("serve");
    return fd;
}

/* An address where nobody listens: somebody did until now. */
static address deserted(void) {
    int fd = stream(AF_INET);
    bound(fd, "127.0.0.1", 0);
    address a = address_of(fd);
    close(fd);
    return a;
}

/* Starts connecting. */
static int begin(address a) {
    int fd = stream(a.u.any.sa_family);
    fcntl(fd, F_SETFL, O_NONBLOCK);
    TRY(connected(fd, a));
    return fd;
}

static int is_settled(int fd, int limit) {
    struct pollfd p = {fd, POLLOUT, 0};
    return poll(&p, 1, limit);
}

static int asked(int fd) {
    int error = -1;
    socklen_t size = sizeof error;
    return getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) == 0 ? error : -1;
}

/* ---- Connections ---- */

static int do_tcp(void) {
    int server = serve("127.0.0.1", 5), server6 = serve("::1", 5);
    address mapped = at("::ffff:127.0.0.1", ntohs(address_of(server).u.in.sin_port));
    TRY(connected(stream(AF_INET), address_of(server)));
    TRY(connected(stream(AF_INET6), address_of(server6)));
    TRY(connected(stream(AF_INET6), mapped));
    TRY(connected(stream(AF_INET), at("127.0.0.1", 1)));
    TRY(connected(stream(AF_INET6), at("::1", 1)));
    /* Nothing that can be reported. */
    TRY(connected(-1, at("127.0.0.1", 1)));
    TRY(connected(open("input.txt", O_RDONLY), at("127.0.0.1", 1)));
    TRY(connect(stream(AF_INET), NULL, 16));
    TRY(connect(stream(AF_INET), (const struct sockaddr *)8, 16));
    TRY(connect(stream(AF_INET), &mapped.u.any, 1));
    return 0;
}

static int do_connectx(void) {
    address a = address_of(serve("127.0.0.1", 5)), b = at("127.0.0.1", 1);
    sa_endpoints_t good = {.sae_dstaddr = &a.u.any, .sae_dstaddrlen = a.length};
    sa_endpoints_t bad = {.sae_dstaddr = &b.u.any, .sae_dstaddrlen = b.length};
    int fd = stream(AF_INET);
    fcntl(fd, F_SETFL, O_NONBLOCK);
    TRY(connectx(fd, &good, SAE_ASSOCID_ANY, 0, NULL, 0, NULL, NULL));
    is_settled(fd, 1000);
    printf("asked %d\n", asked(fd));
    TRY(connectx(stream(AF_INET), &bad, SAE_ASSOCID_ANY, 0, NULL, 0, NULL, NULL));
    return 0;
}

/* Around our functions, but not around libc. */
static int do_syscall(void) {
    address a = at("127.0.0.1", 0), b = at("127.0.0.1", 1), c = at("127.0.0.1", 2);
    int fd = stream(AF_INET), error = -1;
    socklen_t size = sizeof error;
    TRY(syscall(SYS_bind, fd, &a.u.any, a.length));
    TRY(syscall(SYS_listen, fd, 5));
    a = address_of(fd);
    fd = stream(AF_INET);
    fcntl(fd, F_SETFL, O_NONBLOCK);
    TRY(syscall(SYS_connect, fd, &a.u.any, a.length));
    is_settled(fd, 1000);
    TRY(syscall(SYS_getsockopt, fd, SOL_SOCKET, SO_ERROR, &error, &size));
    printf("error %d\n", error);
    fd = begin(a);
    is_settled(fd, 1000);
    TRY(syscall(SYS_close, fd));
    TRY(syscall(SYS_connect, stream(AF_INET), &b.u.any, b.length));
    TRY(syscall(SYS_sendto, datagram(AF_INET), "x", (size_t)1, 0, &c.u.any, c.length) == 1 ? 0 : -1);
    return 0;
}

/* The program asks, one way or the other, how it went. */
static int do_later(void) {
    address there = address_of(serve("127.0.0.1", 5));
    int fd = begin(there);
    is_settled(fd, 1000);
    printf("asked %d\n", asked(fd));
    printf("asked again %d\n", asked(fd)); /* one outcome is enough */

    fd = begin(at("127.0.0.1", 1));
    is_settled(fd, 1000);
    printf("asked %d\n", asked(fd));
    printf("asked again %d\n", asked(fd));

    fd = begin(at("::1", 2));
    is_settled(fd, 1000);
    /* macOS says that it is connected, which is not so. Asking still tells the truth. */
    TRY(connected(fd, at("::1", 2)));
    printf("asked %d\n", asked(fd));
    return 0;
}

static int do_later_again(void) {
    address there = address_of(serve("127.0.0.1", 5));
    int fd = begin(there);
    is_settled(fd, 1000);
    TRY(connected(fd, there));
    return 0;
}

/* Never asks. Only what is still connected at the end can be known. */
static int do_never_asked(const char *how) {
    int server = serve("127.0.0.1", 5), fd = begin(address_of(server));
    is_settled(fd, 1000);
    if (strcmp(how, "close") == 0) close(fd);
    if (strcmp(how, "shutdown") == 0) shutdown(fd, SHUT_RDWR);
    if (strcmp(how, "hung-up") == 0) { /* the other side first */
        char text[4];
        close(accept(server, NULL, NULL));
        fcntl(fd, F_SETFL, 0);
        printf("read %zd\n", read(fd, text, sizeof text));
        close(fd);
    }
    if (strcmp(how, "refused") == 0) {
        close(fd);
        fd = begin(at("127.0.0.1", 1));
        is_settled(fd, 1000);
        close(fd);
        printf("closed\n");
    }
    if (strcmp(how, "reused") == 0) { /* the descriptor leads somewhere else now */
        int first = fd;
        fd = begin(at("127.0.0.1", 1));
        dup2(first, fd);
        close(fd);
    }
    if (strcmp(how, "fork") == 0) { /* the child has nothing to do with it */
        fflush(stdout);
        pid_t pid = fork();
        if (pid == 0) {
            asked(fd);
            close(fd);
            _exit(0);
        }
        waitpid(pid, NULL, 0);
    }
    return 0;
}

/* Fills a server until a connection hangs. Returns its address. */
static address busy_server(void) {
    address there = address_of(serve("127.0.0.1", 1));
    for (int i = 0, settled = 1; i < 200 && settled; i++) {
        int fd = stream(AF_INET);
        fcntl(fd, F_SETFL, O_NONBLOCK);
        connected(fd, there);
        settled = is_settled(fd, 100);
        close(fd); /* the server does not notice */
    }
    return there;
}

static int do_undecided(void) {
    address there = busy_server();
    int fd = begin(there);
    printf("asked %d\n", asked(fd));
    TRY(connected(fd, there));
    return 0;
}

/* Ends in the middle of the call, as with Ctrl+C. */
static int do_hang(void) {
    address there = busy_server();
    fflush(stdout);
    alarm(1);
    connected(stream(AF_INET), there);
    return 1;
}

#define THREADS 8
#define ROUNDS 100

static address shared;

static void *connect_a_lot(void *context) {
    (void)context;
    for (int i = 0; i < ROUNDS; i++) {
        int fd = stream(AF_INET);
        fcntl(fd, F_SETFL, O_NONBLOCK);
        if (connected(fd, shared) != -1 || errno != EINPROGRESS) abort();
        is_settled(fd, 1000);
        if (asked(fd) != ECONNREFUSED) abort();
        close(fd);
    }
    return NULL;
}

static int do_threads(void) {
    pthread_t threads[THREADS];
    shared = deserted();
    for (int i = 0; i < THREADS; i++) pthread_create(&threads[i], NULL, connect_a_lot, NULL);
    for (int i = 0; i < THREADS; i++) pthread_join(threads[i], NULL);
    return 0;
}

/* ---- Waiting for others ---- */

static int do_listen(void) {
    int first = stream(AF_INET), second = stream(AF_INET);
    TRY(bound(first, "127.0.0.1", 0)); /* no event yet */
    address taken = address_of(first);
    TRY(listen(first, 5));
    TRY(bind(second, &taken.u.any, taken.length));
    int third = stream(AF_INET6);
    TRY(bound(third, "::1", 0));
    TRY(listen(third, 5));
    TRY(bound(stream(AF_INET), "127.0.0.1", 80));
    TRY(bound(stream(AF_INET), "192.0.2.1", 0)); /* not an address of this computer */
    TRY(bound(-1, "127.0.0.1", 0));
    TRY(listen(-1, 5));
    TRY(listen(datagram(AF_INET), 5));

    int waiting = datagram(AF_INET);
    TRY(bound(waiting, "127.0.0.1", 0)); /* it only wants to send */
    taken = address_of(waiting);
    TRY(bind(datagram(AF_INET), &taken.u.any, taken.length));
    close(waiting);
    TRY(bind(datagram(AF_INET), &taken.u.any, taken.length));
    return 0;
}

/* ---- Datagrams ---- */

static ssize_t send_to(int fd, address a) {
    return sendto(fd, "x", 1, 0, &a.u.any, a.length);
}

static ssize_t send_message(int fd, address a) {
    struct iovec data = {(char[]){'x'}, 1};
    struct msghdr message = {.msg_name = &a.u.any, .msg_namelen = a.length, .msg_iov = &data,
                             .msg_iovlen = 1};
    return sendmsg(fd, &message, 0);
}

/* A socket that programs use to ask the kernel something. */
static int connect_to_kernel(void) {
    int fd = socket(PF_SYSTEM, SOCK_DGRAM, SYSPROTO_CONTROL);
    struct ctl_info info = {0, "com.apple.netsrc"};
    if (ioctl(fd, CTLIOCGINFO, &info) != 0) return -1;
    struct sockaddr_ctl to = {.sc_len = sizeof to, .sc_family = AF_SYSTEM,
                              .ss_sysaddr = AF_SYS_CONTROL, .sc_id = info.ctl_id};
    return connect(fd, (struct sockaddr *)&to, sizeof to);
}

static int do_datagrams(void) {
    int fd = datagram(AF_INET);
    struct sockaddr nowhere = {.sa_len = sizeof nowhere, .sa_family = AF_UNSPEC};
    for (int i = 0; i < 100; i++) {
        address same = at("127.0.0.1", 9);
        memset(same.u.in.sin_zero, i, sizeof same.u.in.sin_zero); /* means nothing */
        send_to(fd, same);
    }
    for (int i = 0; i < 3; i++) send_to(datagram(AF_INET), at("127.0.0.1", 9));
    TRY(send_message(fd, at("127.0.0.1", 11)));
    TRY(send_to(datagram(AF_INET6), at("::1", 9)));
    int fixed = datagram(AF_INET);
    TRY(connected(fixed, at("127.0.0.1", 13)));
    TRY(connect(fixed, &nowhere, sizeof nowhere)); /* gives the address up */
    TRY(connected(fixed, at("127.0.0.1", 13)));
    TRY(send(fixed, "x", 1, 0)); /* already said where to */
    TRY(connected(fixed, at("127.0.0.1", 0)));
    TRY(connect_to_kernel());

    struct icmp ping = {.icmp_type = ICMP_ECHO};
    address self = at("127.0.0.1", 0);
    ping.icmp_cksum = (uint16_t)~htons(ICMP_ECHO << 8);
    fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_ICMP);
    TRY(sendto(fd, &ping, 8, 0, &self.u.any, self.length));
    return 0;
}

/*
 * What the frameworks use to talk to the network card without sockets. There is no such
 * channel, so this fails, but the call is what counts.
 */
void *os_channel_create_extended(const uint8_t nexus[16], unsigned port, unsigned direction,
                                 unsigned ring, const void *attributes);

static int do_channel(void) {
    uint8_t nexus[16] = {0};
    printf("channel %d\n", os_channel_create_extended(nexus, 0, 0, 0, NULL) != NULL);
    return 0;
}

/* ---- Unix sockets ---- */

static int do_unix(void) {
    int server = stream(AF_UNIX);
    TRY(bound(server, "stream", 0));
    TRY(connected(stream(AF_UNIX), at("stream", 0)));
    TRY(listen(server, 5));
    TRY(connected(stream(AF_UNIX), at("stream", 0)));
    TRY(connected(stream(AF_UNIX), at("./stream", 0)));
    TRY(connected(stream(AF_UNIX), at("missing", 0)));
    TRY(connected(stream(AF_UNIX), at("nodir/missing", 0)));
    TRY(connected(stream(AF_UNIX), at("input.txt", 0)));
    TRY(bound(stream(AF_UNIX), "stream", 0));
    TRY(bound(stream(AF_UNIX), "nodir/x", 0));
    TRY(bound(datagram(AF_UNIX), "datagram", 0));
    for (int i = 0; i < 3; i++) send_to(datagram(AF_UNIX), at("datagram", 0));
    return 0;
}

/* ---- Names ---- */

static void look_up(const char *name, int flags) {
    struct addrinfo hints = {.ai_socktype = SOCK_STREAM, .ai_flags = flags}, *found = NULL;
    int error = getaddrinfo(name, "80", &hints, &found);
    printf("getaddrinfo %s: %d", name ? name : "-", error);
    for (struct addrinfo *a = found; a; a = a->ai_next) {
        char text[100];
        getnameinfo(a->ai_addr, a->ai_addrlen, text, sizeof text, NULL, 0, NI_NUMERICHOST);
        printf(" %s", text);
    }
    printf("\n");
    if (found) freeaddrinfo(found);
}

static int do_resolve(void) {
    struct addrinfo *found = NULL;
    int why = 0;
    look_up("localhost", 0);
    /* Without hints every address comes once for each kind of socket. */
    printf("getaddrinfo %d\n", getaddrinfo("localhost", NULL, NULL, &found));
    printf("more than once %d\n", found && found->ai_next && found->ai_next->ai_next);
    look_up("no-such-host.invalid", 0);
    /* Not names. */
    look_up("127.0.0.1", 0);
    look_up("127.1", 0);
    look_up("::1", 0);
    look_up("fe80::1%lo0", 0);
    look_up("localhost", AI_NUMERICHOST);
    look_up(NULL, AI_PASSIVE);
    printf("gethostbyname %d\n", gethostbyname("localhost") != NULL);
    printf("gethostbyname %d\n", gethostbyname("no-such-host.invalid") != NULL);
    printf("gethostbyname %d\n", gethostbyname("127.0.0.1") != NULL);
    printf("gethostbyname2 %d\n", gethostbyname2("localhost", AF_INET6) != NULL);
    printf("getipnodebyname %d\n", getipnodebyname("localhost", AF_INET, 0, &why) != NULL);
    printf("getipnodebyname %d\n",
           getipnodebyname("no-such-host.invalid", AF_INET, 0, &why) != NULL);
    return 0;
}

static sigjmp_buf give_up;

static void on_alarm(int number) {
    (void)number;
    siglongjmp(give_up, 1);
}

/*
 * The old way to limit how long a lookup takes. What comes after it is not part of it. Some
 * lock can be taken for ever then, so no printf and no exit after that.
 */
static int do_give_up(void) {
    struct itimerval soon = {{0, 0}, {0, 1500}}, never = {{0, 0}, {0, 0}};
    signal(SIGALRM, on_alarm);
    if (sigsetjmp(give_up, 1) == 0) {
        setitimer(ITIMER_REAL, &soon, NULL);
        for (int i = 0; i < 1000; i++) gethostbyname("no-such-host.invalid");
    }
    setitimer(ITIMER_REAL, &never, NULL);
    _exit(connected(stream(AF_INET), at("127.0.0.1", 1)) == -1 ? 7 : 1);
}

/* ---- Environment ---- */

static void *look_up_a_lot(void *context) {
    (void)context;
    for (int i = 0; i < 1000; i++) {
        if (!getenv("ASKED_OFTEN") || getenv("NEVER_SET")) abort();
    }
    return NULL;
}

static volatile sig_atomic_t in_handler;

static void on_signal(int number) {
    (void)number;
    in_handler = getenv("IN_HANDLER") != NULL;
}

static int do_getenv(void) {
    pthread_t threads[THREADS];
    setenv("ASKED_OFTEN", "a value", 1);
    for (int i = 0; i < THREADS; i++) pthread_create(&threads[i], NULL, look_up_a_lot, NULL);
    for (int i = 0; i < THREADS; i++) pthread_join(threads[i], NULL);
    errno = 77;
    getenv("ASKED_OFTEN");
    getenv("AFTER_ERRNO");
    printf("errno %d\n", errno);
    setenv("ASKED_OFTEN", "another value", 1);
    getenv("ASKED_OFTEN"); /* the same answer: it is set */
    unsetenv("ASKED_OFTEN");
    getenv("ASKED_OFTEN");
    getenv("NODE_ENV");
    setenv("NODE_ENV", "production", 1);
    getenv("NODE_ENV");
    getenv("NODE_ENV_NOT"); /* no exception for this one */
    if (!getenv("NODE_ENV=hidden-value")) return 1; /* macOS looks for NODE_ENV */
    signal(SIGUSR1, on_signal);
    raise(SIGUSR1);
    fflush(stdout);

    pid_t pid = fork(); /* the same program */
    if (pid == 0) {
        getenv("NEVER_SET");
        getenv("ONLY_IN_FORK");
        _exit(0);
    }
    waitpid(pid, NULL, 0);
    if ((pid = fork()) == 0) {
        getenv("BEFORE_EXEC");
        execlp("true", "true", (char *)NULL);
        _exit(1);
    }
    waitpid(pid, NULL, 0);
    return 0;
}

/* Calls getenv many times, for measuring. */
static int do_getenv_often(const char *count) {
    long found = 0;
    for (long i = atol(count); i > 0; i--) found += getenv("HOME") != NULL;
    printf("%d\n", found > 0);
    return 0;
}

/*
 * Starts something with these entries and nothing else, also such that are no variables. `@`
 * stands for the value of API_TOKEN, which must not be among our own arguments.
 */
static int do_start_with(char **argv) {
    pid_t pid;
    int count = 0;
    for (; argv[count] && strcmp(argv[count], "--") != 0; count++) {
        size_t name = strcspn(argv[count], "@");
        if (!argv[count][name]) continue;
        char *entry = malloc(1000);
        snprintf(entry, 1000, "%.*s%s", (int)name, argv[count], getenv("API_TOKEN"));
        argv[count] = entry;
    }
    if (!argv[count]) return 1;
    argv[count] = NULL;
    fflush(stdout);
    if (posix_spawn(&pid, argv[count + 1], NULL, NULL, argv + count + 1, argv) != 0) return 1;
    waitpid(pid, NULL, 0);
    return 0;
}

int main(int argc, char **argv) {
    const char *what = argc > 1 ? argv[1] : "";
    if (strcmp(what, "tcp") == 0) return do_tcp();
    if (strcmp(what, "connectx") == 0) return do_connectx();
    if (strcmp(what, "syscall") == 0) return do_syscall();
    if (strcmp(what, "later") == 0) return do_later();
    if (strcmp(what, "later-again") == 0) return do_later_again();
    if (strcmp(what, "never-asked") == 0) return do_never_asked(argv[2]);
    if (strcmp(what, "undecided") == 0) return do_undecided();
    if (strcmp(what, "hang") == 0) return do_hang();
    if (strcmp(what, "threads") == 0) return do_threads();
    if (strcmp(what, "listen") == 0) return do_listen();
    if (strcmp(what, "datagrams") == 0) return do_datagrams();
    if (strcmp(what, "channel") == 0) return do_channel();
    if (strcmp(what, "unix") == 0) return do_unix();
    if (strcmp(what, "resolve") == 0) return do_resolve();
    if (strcmp(what, "look-up") == 0) return look_up(argv[2], 0), 0;
    if (strcmp(what, "give-up") == 0) return do_give_up();
    if (strcmp(what, "getenv") == 0) return do_getenv();
    if (strcmp(what, "getenv-often") == 0) return do_getenv_often(argv[2]);
    if (strcmp(what, "start-with") == 0) return do_start_with(argv + 2);
    if (strcmp(what, "nothing") == 0) return 0;
    fprintf(stderr, "talker: what is %s?\n", what);
    return 99;
}
