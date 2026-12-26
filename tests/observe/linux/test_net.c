/*
 * The network: runs the scenes of net_actor.c under the observer. usage: test_net <observe>
 * <directory with the actors> <test>
 */
#include "harness.h"

#include <errno.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <stddef.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>

#ifndef SYS_pidfd_getfd
#define SYS_pidfd_getfd 438
#endif

/* Some tests are made with two C libraries. */
static const char *program = "net_actor";

/* Runs a scene and expects these events between start and end. */
static void expect_scene(preparation prepare, const char *name, const char *more,
                         const char *expected) {
    static char all[1 << 16];
    use_actor(program);
    int code = run(prepare, COMMAND(actor, name, scene, more));
    if (code != 0) fail("observe returned %d", code);
    show();
    if (record.code == 77) skip("this system does not have it");
    expect_code(0, 0);
    snprintf(all, sizeof all, "1 start net_actor by 0: net_actor %s @%s%s\n%s1 exit 0\n", name,
             more ? " " : "", more ? more : "", expected);
    if (strcmp(out, all) != 0) fail("expected:\n%s\ngot:\n%s", all, out);
}

/* As before Linux 5.6, or in a container that forbids it. */
static void forbid_borrowing(void) {
    struct sock_filter code[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_pidfd_getfd, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    struct sock_fprog filter = {sizeof code / sizeof *code, code};
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) || prctl(PR_SET_SECCOMP, 2, &filter)) _exit(124);
}

static void expect_tcp(preparation prepare) {
    expect_scene(prepare, "tcp", "127.0.0.1",
                 "1 listen ok tcp 127.0.0.1:a\n"
                 "1 connect ok tcp 127.0.0.1:a\n"
                 "1 connect refused tcp 127.0.0.1:b\n"
                 "1 listen in-use tcp 127.0.0.1:a\n"
                 "1 listen ok tcp 0.0.0.0:c\n"
                 "1 listen unreachable tcp 192.0.2.1:80\n");
}

static void test_tcp(void) {
    expect_tcp(NULL);
}

static bool has_ipv6(void) {
    FILE *f = fopen("/proc/net/if_inet6", "r");
    int first = f ? fgetc(f) : EOF;
    if (f) fclose(f);
    return first != EOF;
}

static void expect_ipv6(preparation prepare) {
    if (!has_ipv6()) skip("no IPv6");
    expect_scene(prepare, "tcp", "::1",
                 "1 listen ok tcp ::1:a\n"
                 "1 connect ok tcp ::1:a\n"
                 "1 connect refused tcp ::1:b\n"
                 "1 listen in-use tcp ::1:a\n"
                 "1 listen ok tcp 0.0.0.0:c\n"
                 "1 listen unreachable tcp 192.0.2.1:80\n");
}

static void test_ipv6(void) {
    expect_ipv6(NULL);
    expect_scene(NULL, "mapped", NULL,
                 "1 listen ok tcp 127.0.0.1:a\n"
                 "1 connect ok tcp 127.0.0.1:a\n");
}

static void expect_pending(preparation prepare) {
    expect_scene(prepare, "pending", NULL,
                 "1 listen ok tcp 127.0.0.1:a\n"
                 "1 listen ok tcp 127.0.0.1:b\n"
                 "1 connect ok tcp 127.0.0.1:b\n"
                 "1 connect pending tcp 127.0.0.1:a\n"
                 "1 connect ok tcp 127.0.0.1:a\n"
                 "1 connect pending tcp 127.0.0.1:c\n"
                 "1 connect refused tcp 127.0.0.1:c\n"
                 "1 connect pending tcp 127.0.0.1:a\n"
                 "1 connect ok tcp 127.0.0.1:a\n"
                 "1 connect pending tcp 127.0.0.1:c\n"
                 "1 connect refused tcp 127.0.0.1:c\n"
                 "1 connect pending tcp 127.0.0.1:b\n");
}

static void test_pending(void) {
    expect_pending(NULL);
}

/* Only a connection that is still there at the end can be seen to have worked. */
static void expect_unasked(preparation prepare) {
    expect_scene(prepare, "unasked", NULL,
                 "1 listen ok tcp 127.0.0.1:a\n"
                 "1 connect pending tcp 127.0.0.1:a\n"
                 "1 connect pending tcp 127.0.0.1:a\n"
                 "1 connect ok tcp 127.0.0.1:a\n");
}

static void test_unasked(void) {
    expect_unasked(NULL);
}

/* In a thread as well, and by both ways to find it out. */
static void test_thread_asks(void) {
    const char *expected = "1 listen ok tcp 127.0.0.1:a\n"
                           "1 connect pending tcp 127.0.0.1:a\n"
                           "1 connect ok tcp 127.0.0.1:a\n"
                           "1 connect pending tcp 127.0.0.1:a\n"
                           "1 connect ok tcp 127.0.0.1:a\n";
    expect_scene(NULL, "thread-asks", NULL, expected);
    expect_scene(forbid_borrowing, "thread-asks", NULL, expected);
}

static void test_thread_leaves(void) {
    expect_scene(NULL, "thread-leaves", NULL,
                 "1 listen ok tcp 127.0.0.1:a\n"
                 "1 connect ok tcp 127.0.0.1:a\n"
                 "1 connect pending tcp 127.0.0.1:a\n"
                 "1 connect ok tcp 127.0.0.1:a\n");
}

static void test_other_network(void) {
    expect_scene(NULL, "other-network", NULL,
                 "1 listen ok tcp 127.0.0.1:a\n"
                 "1 connect pending tcp 127.0.0.1:a\n"
                 "1 connect ok tcp 127.0.0.1:a\n");
}

static void test_own_descriptors(void) {
    expect_scene(NULL, "own-descriptors", NULL,
                 "1 listen ok tcp 127.0.0.1:a\n"
                 "1 connect ok tcp 127.0.0.1:a\n"
                 "1 listen ok tcp 127.0.0.1:b\n"
                 "1 connect ok tcp 127.0.0.1:b\n"
                 "1 connect pending tcp 127.0.0.1:b\n");
}

static void test_gives_up(void) {
    use_actor("net_actor");
    run(NULL, COMMAND(actor, "gives-up", scene));
    show();
    expect_code(0, 0);
    if (count_lines("1 connect pending ") != 6001 || count_lines("1 connect ok ") != 2) {
        fail("%d pending, %d ok", count_lines("1 connect pending "), count_lines("1 connect ok "));
    }
}

static void test_net_interrupted(void) {
    expect_scene(NULL, "interrupted", NULL,
                 "1 listen ok tcp 127.0.0.1:a\n"
                 "1 connect ok tcp 127.0.0.1:a\n"
                 "1 connect pending tcp 127.0.0.1:a\n"
                 "1 connect ok tcp 127.0.0.1:a\n"
                 "1 listen ok tcp 127.0.0.1:b\n"
                 "1 connect ok tcp 127.0.0.1:b\n"
                 "1 connect pending tcp 127.0.0.1:b\n"
                 "2 start net_actor by 1: net_actor interrupted @\n"
                 "2 exit 0\n"
                 "1 connect ok tcp 127.0.0.1:b\n");
}

static void test_hangs(void) {
    expect_scene(NULL, "hangs", NULL,
                 "1 listen ok tcp 127.0.0.1:a\n"
                 "1 connect ok tcp 127.0.0.1:a\n"
                 "2 start net_actor by 1: net_actor hangs @\n"
                 "2 connect pending tcp 127.0.0.1:a\n"
                 "2 exit 0 SIGKILL\n");
}

static void test_fails(void) {
    expect_scene(NULL, "fails", NULL,
                 "1 listen ok tcp 127.0.0.1:a\n"
                 "1 connect ok tcp 127.0.0.1:a\n"
                 "1 connect timeout tcp 127.0.0.1:a\n"
                 "1 connect unreachable tcp 127.0.0.1:80\n");
}

static void test_net_threads(void) {
    use_actor("net_actor");
    run(NULL, COMMAND(actor, "threads", scene));
    show();
    expect_code(0, 0);
    if (count_lines("1 connect ok tcp 127.0.0.1:a\n") != 400 || count_lines("\n") != 403) {
        fail("got:\n%s", out);
    }
}

static void test_fast_open(void) {
    expect_scene(NULL, "fast-open", NULL,
                 "1 listen ok tcp 127.0.0.1:a\n"
                 "1 connect ok tcp 127.0.0.1:a\n");
}

static void test_datagrams(void) {
    expect_scene(NULL, "datagrams", NULL,
                 "1 connect ok udp 127.0.0.1:a\n"
                 "1 connect ok udp 127.0.0.1:b\n"
                 "1 connect error udp 127.0.0.1:a\n"
                 "1 connect ok udp 127.0.0.1:c\n"
                 "1 listen ok udp 127.0.0.1:a\n"
                 "1 listen in-use udp 127.0.0.1:a\n");
}

static void expect_unix(preparation prepare) {
    expect_scene(prepare, "unix", NULL,
                 "1 mkdir ok @/d\n"
                 "1 write ok @/s new\n"
                 "1 listen ok unix @/s\n"
                 "1 connect ok unix @/d/../s\n"
                 "1 connect missing unix @/d/s\n"
                 "1 connect refused unix @/d/../s\n"
                 "1 listen ok unix @runtell-test-\n"
                 "1 connect ok unix @runtell-test-\n"
                 "1 write ok @/d/log new\n"
                 "1 listen ok unix @/d/log\n"
                 "1 connect ok unix @/d/log\n");
}

static void test_unix(void) {
    expect_unix(NULL);
}

static void test_not_borrowed(void) {
    expect_tcp(forbid_borrowing);
    expect_unasked(forbid_borrowing);
    expect_ipv6(forbid_borrowing);
}

static void test_not_borrowed_more(void) {
    expect_pending(forbid_borrowing);
    expect_unix(forbid_borrowing);
}

static void test_silent(void) {
    expect_scene(NULL, "silent", NULL, "");
}

static void test_other(void) {
    use_actor("net_actor");
    run(NULL, COMMAND(actor, "other", scene));
    show();
    if (record.code == 77) skip("no vsock");
    if (count_lines("1 connect ") != 1 || count_lines(" other ?\n") != 1) fail("got:\n%s", out);
}

/* ---- Names ---- */

static size_t count_addresses(const rt_event *e) {
    size_t n = 0;
    while (e->u.net.addrs && e->u.net.addrs[n]) n++;
    return n;
}

static bool has_address(const rt_event *e, const char *address) {
    for (size_t i = 0; i < count_addresses(e); i++) {
        if (strcmp(e->u.net.addrs[i], address) == 0) return true;
    }
    return false;
}

/* What happens inside a lookup is not a contact. */
static void test_names(void) {
    expect_scene(NULL, "names", NULL,
                 "1 resolve ok one.test\n"
                 "1 resolve ok many.test\n"
                 "1 resolve missing missing.test\n"
                 "1 resolve missing no-address.test\n"
                 "1 resolve unreachable again.test\n"
                 "1 resolve error broken.test\n"
                 "1 resolve ok nested.test\n");
    for (size_t i = 0; i < record.count; i++) {
        const rt_event *e = &record.events[i];
        if (e->type != RT_EVENT_NET) continue;
        size_t count = count_addresses(e);
        size_t expected = strcmp(e->u.net.host, "many.test") == 0 ? 40 : 1;
        if (e->u.net.result != RT_RESULT_OK) expected = 0;
        if (count != expected) fail("%s has %zu addresses", e->u.net.host, count);
        if (count == 40 && (!has_address(e, "127.0.0.39") || !has_address(e, "fd00::27"))) {
            fail("wrong addresses");
        }
    }
}

static void test_impatient(void) {
    char expected[4096] = "1 listen ok tcp 127.0.0.1:a\n";
    for (int i = 0; i < 16; i++) {
        strcat(expected, "1 resolve error slow.test\n1 connect ok tcp 127.0.0.1:a\n");
    }
    strcat(expected, "1 resolve ok one.test\n"
                     "2 start net_actor by 1: net_actor impatient @\n"
                     "2 resolve error slow.test\n"
                     "2 exit 0 SIGALRM\n");
    expect_scene(NULL, "impatient", NULL, expected);
}

/* The library must be quiet, and still it is known how the lookups have ended. */
static void test_net_filtered(void) {
    expect_scene(NULL, "filtered", NULL,
                 "1 listen ok tcp 127.0.0.1:a\n"
                 "1 resolve error waits-too.test\n"
                 "1 connect ok tcp 127.0.0.1:a\n"
                 "1 resolve ok waits.test\n"
                 "1 connect ok tcp 127.0.0.1:a\n");
}

static void test_net_forks(void) {
    expect_scene(NULL, "forks", NULL,
                 "2 start net_actor by 1: net_actor forks @\n"
                 "2 resolve ok one.test\n"
                 "2 exit 0\n");
}

/* The functions of the C library itself, in a program without another resolver. */
static void expect_real_names(const char *name) {
    use_actor(name);
    if (access(actor, X_OK) != 0) skip("no musl-gcc");
    run(NULL, COMMAND(actor, "real-names", scene));
    show();
    expect_code(0, 0);
    if (count_lines("1 resolve ok localhost\n") != 5 || count_lines("\n") != 7) {
        fail("got:\n%s", out);
    }
    for (size_t i = 0; i < record.count; i++) {
        const rt_event *e = &record.events[i];
        if (e->type == RT_EVENT_NET && !has_address(e, "127.0.0.1") && !has_address(e, "::1")) {
            fail("localhost has no address");
        }
    }
}

static void test_real_names(void) {
    expect_real_names("net_actor_plain");
}

static void test_musl(void) {
    expect_real_names("net_actor_musl");
    program = "musl/net_actor";
    test_names();
    test_impatient();
    test_net_filtered();
    test_net_forks();
}

static const test tests[] = {
    {"tcp", test_tcp},
    {"ipv6", test_ipv6},
    {"pending", test_pending},
    {"unasked", test_unasked},
    {"thread-asks", test_thread_asks},
    {"thread-leaves", test_thread_leaves},
    {"other-network", test_other_network},
    {"own-descriptors", test_own_descriptors},
    {"gives-up", test_gives_up},
    {"interrupted", test_net_interrupted},
    {"hangs", test_hangs},
    {"fails", test_fails},
    {"threads", test_net_threads},
    {"fast-open", test_fast_open},
    {"datagrams", test_datagrams},
    {"unix", test_unix},
    {"not-borrowed", test_not_borrowed},
    {"not-borrowed-more", test_not_borrowed_more},
    {"silent", test_silent},
    {"other", test_other},
    {"names", test_names},
    {"impatient", test_impatient},
    {"filtered", test_net_filtered},
    {"forks", test_net_forks},
    {"real-names", test_real_names},
    {"musl", test_musl},
    {NULL, NULL},
};

int main(int argc, char **argv) {
    return run_test(argc, argv, tests);
}
