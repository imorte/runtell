/* Tests of the network and the environment. See harness.h for how they work. */
#include "harness.h"

#include <ftw.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static char talker[PATH_MAX];

static void set_up(void) {
    snprintf(talker, sizeof talker, "%s/talker", programs);
}

/* ---- Connections ---- */

/* The text says PORT for all ports that the system has chosen. Are they the same one? */
static void expect_same_port(void) {
    int port = 0;
    for (size_t i = 0; i < record.count; i++) {
        const rt_event *e = &record.events[i];
        if (e->type != RT_EVENT_NET || e->u.net.port < 1024) continue;
        if (port && e->u.net.port != port) fail("ports %d and %d", port, e->u.net.port);
        port = e->u.net.port;
    }
}

static void test_tcp(void) {
    set_up();
    RUN(talker, "tcp");
    expect(NET | GAPS, "1 listen ok tcp 127.0.0.1 PORT\n"
                       "1 listen ok tcp ::1 PORT\n"
                       "1 connect ok tcp 127.0.0.1 PORT\n"
                       "1 connect ok tcp ::1 PORT\n"
                       "1 connect ok tcp 127.0.0.1 PORT\n"
                       "1 connect refused tcp 127.0.0.1 1\n"
                       "1 connect refused tcp ::1 1\n");
}

static void test_connectx(void) {
    set_up();
    RUN(talker, "connectx");
    expect(NET | GAPS, "1 listen ok tcp 127.0.0.1 PORT\n"
                       "1 connect pending tcp 127.0.0.1 PORT\n"
                       "1 connect ok tcp 127.0.0.1 PORT\n"
                       "1 connect refused tcp 127.0.0.1 1\n");
    expect_same_port();
}

static void test_syscall(void) {
    set_up();
    RUN(talker, "syscall");
    expect(NET | GAPS, "1 listen ok tcp 127.0.0.1 PORT\n"
                       "1 connect pending tcp 127.0.0.1 PORT\n"
                       "1 connect ok tcp 127.0.0.1 PORT\n"
                       "1 connect pending tcp 127.0.0.1 PORT\n"
                       "1 connect ok tcp 127.0.0.1 PORT\n"
                       "1 connect refused tcp 127.0.0.1 1\n"
                       "1 connect ok udp 127.0.0.1 2\n");
    expect_same_port();
}

static void test_later(void) {
    set_up();
    RUN(talker, "later");
    expect(NET | GAPS, "1 listen ok tcp 127.0.0.1 PORT\n"
                       "1 connect pending tcp 127.0.0.1 PORT\n"
                       "1 connect ok tcp 127.0.0.1 PORT\n"
                       "1 connect pending tcp 127.0.0.1 1\n"
                       "1 connect refused tcp 127.0.0.1 1\n"
                       "1 connect pending tcp ::1 2\n"
                       "1 connect refused tcp ::1 2\n");
    expect_same_port();
    RUN(talker, "later-again");
    expect(NET | GAPS, "1 listen ok tcp 127.0.0.1 PORT\n"
                       "1 connect pending tcp 127.0.0.1 PORT\n"
                       "1 connect ok tcp 127.0.0.1 PORT\n");
    expect_same_port();
}

/* Nobody asks how it went. What we find out without disturbing the program is in the record. */
static void test_never_asked(void) {
    static const char *const ways[] = {"close", "shutdown", "hung-up", "exit"};
    set_up();
    for (size_t i = 0; i < sizeof ways / sizeof *ways; i++) {
        RUN(talker, "never-asked", ways[i]);
        expect(NET | GAPS, "1 listen ok tcp 127.0.0.1 PORT\n"
                           "1 connect pending tcp 127.0.0.1 PORT\n"
                           "1 connect ok tcp 127.0.0.1 PORT\n");
        expect_same_port();
    }
    RUN(talker, "never-asked", "refused");
    expect(NET | GAPS, "1 listen ok tcp 127.0.0.1 PORT\n"
                       "1 connect pending tcp 127.0.0.1 PORT\n"
                       "1 connect ok tcp 127.0.0.1 PORT\n"
                       "1 connect pending tcp 127.0.0.1 1\n");
    RUN(talker, "never-asked", "reused");
    expect(NET | GAPS, "1 listen ok tcp 127.0.0.1 PORT\n"
                       "1 connect pending tcp 127.0.0.1 PORT\n"
                       "1 connect pending tcp 127.0.0.1 1\n"
                       "1 connect ok tcp 127.0.0.1 PORT\n");
    /* It is the parent's connection, whatever the child does with its copy. */
    RUN(talker, "never-asked", "fork");
    expect(NET | GAPS, "1 listen ok tcp 127.0.0.1 PORT\n"
                       "1 connect pending tcp 127.0.0.1 PORT\n"
                       "1 connect ok tcp 127.0.0.1 PORT\n");
}

/* The server does not answer, so nobody can know. Or it did, for the first few. */
static void test_undecided(void) {
    set_up();
    RUN(talker, "undecided");
    size_t begun = count_events("1 connect pending tcp 127.0.0.1 PORT");
    size_t made = count_events("1 connect ok tcp 127.0.0.1 PORT");
    /* One hung while the server was filled, and then the one that the test is about. */
    if (begun < 3 || made + 2 != begun) fail("%zu begun, %zu made", begun, made);
    /* Killed while it waits, as with Ctrl+C: that is when people want to know what for. */
    RUN(talker, "hang");
    begun = count_events("1 connect pending tcp 127.0.0.1 PORT");
    made = count_events("1 connect ok tcp 127.0.0.1 PORT");
    if (begun < 3 || made + 2 != begun) fail("%zu begun, %zu made", begun, made);
    expect_count(1, "1 killed SIGALRM");
}

static void test_threads(void) {
    set_up();
    RUN(talker, "threads");
    expect_count(800, "1 connect pending tcp 127.0.0.1 PORT");
    expect_count(800, "1 connect refused tcp 127.0.0.1 PORT");
    expect_same_port();
    expect(GAPS, "");
}

/* ---- Waiting for others, datagrams, unix sockets ---- */

static void test_listen(void) {
    set_up();
    if (getuid() == 0) skip("root may use every port");
    RUN(talker, "listen");
    expect(NET | GAPS, "1 listen ok tcp 127.0.0.1 PORT\n"
                       "1 listen in-use tcp 127.0.0.1 PORT\n"
                       "1 listen ok tcp ::1 PORT\n"
                       "1 listen denied tcp 127.0.0.1 80\n"
                       "1 listen unreachable tcp 192.0.2.1\n"
                       "1 listen error udp 0.0.0.0\n"
                       "1 listen in-use udp 127.0.0.1 PORT\n"
                       "1 listen ok udp 127.0.0.1 PORT\n");
}

static void test_datagrams(void) {
    set_up();
    RUN(talker, "datagrams");
    expect(NET | GAPS, "1 connect ok udp 127.0.0.1 9\n"
                       "1 connect ok udp 127.0.0.1 11\n"
                       "1 connect ok udp ::1 9\n"
                       "1 connect ok udp 127.0.0.1 13\n"
                       "1 connect unreachable udp 127.0.0.1\n"
                       "1 connect ok other 127.0.0.1\n");
}

static void test_unix(void) {
    set_up();
    RUN(talker, "unix");
    expect(NET | FILES | GAPS, "1 write ok stream\n"
                               "1 connect refused unix stream\n"
                               "1 listen ok unix stream\n"
                               "1 connect ok unix stream\n"
                               "1 connect ok unix stream\n"
                               "1 connect missing unix missing\n"
                               "1 connect missing unix nodir/missing\n"
                               "1 connect error unix input.txt\n"
                               "1 write error stream\n"
                               "1 listen in-use unix stream\n"
                               "1 write missing nodir/x\n"
                               "1 listen missing unix nodir/x\n"
                               "1 write ok datagram\n"
                               "1 listen ok unix datagram\n"
                               "1 connect ok unix datagram\n");
}

/* ---- Names ---- */

/* Which addresses localhost has is up to /etc/hosts. */
static void test_resolve(void) {
    set_up();
    RUN(talker, "resolve");
    size_t missing = count_events("1 resolve missing no-such-host.invalid"), all = 0;
    for (size_t i = 0; i < record.count; i++) {
        const rt_event *e = &record.events[i];
        if (e->type != RT_EVENT_NET) continue;
        all++;
        /* What the lookup does itself, like asking mDNSResponder, belongs to it. */
        if (e->u.net.op != RT_NET_RESOLVE) fail("an unexpected connection");
        if (e->u.net.result != RT_RESULT_OK) continue;
        if (strcmp(e->u.net.host, "localhost") != 0) fail("unexpected: %s", e->u.net.host);
        const char *const *a = e->u.net.addrs;
        if (!a || !a[0]) fail("no addresses");
        for (; a && *a; a++) {
            if (strcmp(*a, "127.0.0.1") != 0 && strcmp(*a, "::1") != 0) fail("found %s", *a);
            for (const char *const *b = e->u.net.addrs; b < a; b++) {
                if (strcmp(*a, *b) == 0) fail("%s is there twice", *a);
            }
        }
    }
    char *printed = read_file(work, "plain.out");
    size_t found = 5 - (strstr(printed, "gethostbyname2 0") != NULL);
    if (missing != 3 || all != missing + found) fail("%zu lookups, %zu missing", all, missing);
    free(printed);
    expect(GAPS, "");
}

static void test_give_up(void) {
    set_up();
    RUN(talker, "give-up");
    expect_count(1, "1 connect refused tcp 127.0.0.1 1");
    if (!count_events("1 gap dropped net BIN/talker")) {
        printf("all lookups were faster than the alarm\n");
    }
}

/* Apple's own way to use the network. */
static void test_framework(void) {
    char program[PATH_MAX];
    snprintf(program, sizeof program, "%s/framework", programs);
    RUN(program, "127.0.0.1");
    expect(NET | GAPS, "1 listen ok tcp 127.0.0.1 PORT\n"
                       "1 connect pending tcp 127.0.0.1 PORT\n"
                       "1 connect ok tcp 127.0.0.1 PORT\n");
    RUN(program, "no-such-host.invalid"); /* it looks up names without libc */
    expect(GAPS, "1 gap dropped net BIN/framework\n");
    set_up();
    RUN(talker, "channel"); /* the way around sockets */
    expect(NET | GAPS, "1 gap dropped net BIN/talker\n");
}

/* The other architectures pass arguments in their own way. */
static void test_architectures(void) {
    static const char *const names[] = {"talker-x86_64", "talker-arm64e"};
    int tried = 0;
    for (size_t i = 0; i < 2; i++) {
        char path[PATH_MAX];
        snprintf(path, sizeof path, "%s/%s", programs, names[i]);
        if (access(path, X_OK) != 0) continue;
        prepare_directory();
        const char *command[] = {path, "nothing", NULL};
        if (finish(start(command, "plain.out", "plain.err")) != 0) continue;
        tried++;
        RUN(path, "syscall");
        expect_count(2, "1 connect ok tcp 127.0.0.1 PORT");
        expect_count(1, "1 connect ok udp 127.0.0.1 2");
        RUN(path, "connectx");
        expect_count(1, "1 connect refused tcp 127.0.0.1 1");
        RUN(path, "later");
        expect_count(1, "1 connect refused tcp ::1 2");
        RUN(path, "resolve");
        expect_count(3, "1 resolve missing no-such-host.invalid");
        RUN(path, "give-up");
        expect_count(1, "1 connect refused tcp 127.0.0.1 1");
        RUN(path, "getenv");
        expect_count(1, "1 env NODE_ENV=production");
    }
    if (!tried) skip("no other architectures here");
}

/* ---- Environment ---- */

/* The variables of a start, counted from 0, as text: "A,B=c". "same" if it says so. */
static void expect_names(size_t number, const char *want) {
    char got[4000] = "unknown";
    for (size_t i = 0; i < record.count; i++) {
        const rt_event *e = &record.events[i];
        if (e->type != RT_EVENT_PROCESS || number-- != 0) continue;
        if (e->u.process.env) *got = '\0';
        else if (e->u.process.same_env) strcpy(got, "same");
        for (const char *const *v = e->u.process.env; v && *v; v++) {
            if (*got) strlcat(got, ",", sizeof got);
            strlcat(got, *v, sizeof got);
        }
        break;
    }
    if (strcmp(got, want) != 0) fail("--- expected\n%s\n--- got\n%s", want, got);
}

static void test_getenv(void) {
    set_up();
    setenv("NODE_ENV", "test", 1);
    RUN(talker, "getenv");
    expect_count(1, "1 env ASKED_OFTEN");
    expect_count(1, "1 env ASKED_OFTEN missing");
    expect_count(1, "1 env NEVER_SET missing");
    expect_count(1, "1 env AFTER_ERRNO missing");
    expect_count(1, "1 env NODE_ENV=test");
    expect_count(1, "1 env NODE_ENV=production");
    expect_count(1, "1 env NODE_ENV_NOT missing");
    expect_count(0, "1 env NODE_ENV=hidden-value");
    expect_count(1, "1 env IN_HANDLER missing");
    /* The first child does nothing else. The second becomes another program. */
    expect_count(0, "2 env NEVER_SET missing");
    expect_count(1, "2 env ONLY_IN_FORK missing");
    expect_count(1, "1 env BEFORE_EXEC missing");
    expect_count(1, "3 start 1 /usr/bin/true | true");
    expect_names(1, "same");
    unsetenv("NODE_ENV");
}

/* Through several programs, some of which cannot be observed. */
static void test_names(void) {
    set_up();
    setenv("LANG", "C", 1);
    setenv("TOKEN", "abc", 1);
    RUN(talker, "nothing");
    expect_names(0, "PATH,HOME,ACTOR,LANG=C,TOKEN");

    RUN("/bin/sh", "-c", "FIRST=1 /usr/bin/env -u TOKEN CI=true \"$0\" nothing; exit 0", talker);
    expect_names(0, "PATH,HOME,ACTOR,LANG=C,TOKEN");
    for (size_t i = 0; i < 2; i++) {
        const char *want = i ? "CI=true" : "TOKEN", *not = i ? "TOKEN" : "CI=true";
        bool found = false;
        for (size_t k = 0, starts = 0; k < record.count; k++) {
            const rt_event *e = &record.events[k];
            if (e->type != RT_EVENT_PROCESS || starts++ != i + 1) continue;
            for (const char *const *v = e->u.process.env; v && *v; v++) {
                if (strcmp(*v, want) == 0) found = true;
                if (strcmp(*v, not) == 0 || strstr(*v, "DYLD")) fail("start %zu has %s", i + 1, *v);
            }
        }
        if (!found) fail("start %zu does not have %s", i + 1, want);
    }

    /* The parent speaks for a program that we cannot look into. */
    RUN(talker, "start-with", "A=1", "NODE_ENV=x", "B=2", "--", "/bin/echo", "x");
    expect(GAPS, "2 gap protected files,net,children /bin/echo\n");
    expect_names(1, "A,NODE_ENV=x,B");
    RUN(talker, "start-with", "--", "/bin/echo", "x");
    expect_names(1, "");
    /* What has no name is not a variable. */
    RUN(talker, "start-with", "nothing", "=x", "C=", "D", "--", talker, "nothing");
    expect_names(1, "C");
    unsetenv("LANG");
    unsetenv("TOKEN");
}

/* If the user has set the variable that we use, it stays his. */
static void test_own_insert(void) {
    char variable[PATH_MAX + 60];
    set_up();
    snprintf(variable, sizeof variable, "DYLD_INSERT_LIBRARIES=%s/inserted.dylib", programs);
    RUN(talker, "start-with", "A=1", variable, "--", talker, "nothing");
    expect_names(1, "A,DYLD_INSERT_LIBRARIES");
    /* Programs of macOS never see it. */
    RUN(talker, "start-with", "A=1", variable, "--", "/bin/echo", "x");
    expect_names(1, "A");
    RUN(talker, "start-with", "A=1", variable, "--", "/bin/sh", "-c", "exit 0");
    expect_names(1, "A");
}

#define SECRET "made-up-9c41f7e2d8"

static int search_file(const char *path, const struct stat *st, int kind, struct FTW *where) {
    (void)where;
    if (kind != FTW_F || st->st_size == 0) return 0;
    FILE *f = fopen(path, "rb");
    char *data = malloc((size_t)st->st_size);
    if (!f || !data) die(path);
    size_t n = fread(data, 1, (size_t)st->st_size, f);
    if (memmem(data, n, SECRET, strlen(SECRET))) fail("the secret is in %s", path);
    free(data);
    fclose(f);
    return 0;
}

static void search_session(void) {
    if (nftw(session_dir, search_file, 20, FTW_PHYS) != 0) die(session_dir);
    struct stat st;
    if (stat(record_path, &st) != 0) die(record_path);
    search_file(record_path, &st, FTW_F, NULL);
}

/*
 * A made-up secret in a variable, for all kinds of programs and ways to start them. It must
 * not be in the record, and in no file of the session either.
 */
static void test_secret(void) {
    set_up();
    setenv("API_TOKEN", SECRET, 1);
    setenv("NODE_ENV_TOKEN", SECRET, 1);
    RUN("/bin/sh", "-c",
        "\"$0\" getenv >/dev/null; \"$ACTOR\" spawn >/dev/null; \"$ACTOR\" exec >/dev/null; "
        "\"$ACTOR\" fork >/dev/null; /usr/bin/env A=1 \"$0\" nothing; /bin/echo x; "
        "/usr/bin/make -v >/dev/null 2>&1; dir/inner.sh x; ./noshebang; ls >/dev/null; "
        "\"$ACTOR-library-validation\" exit 0; \"$ACTOR-runtime\" exit 0; exit 0",
        talker);
    search_session();
    /* An entry without a name could be anything. `@` becomes the token. */
    RUN(talker, "start-with", "@", "=@", "A=@", "--", "/bin/sh", "-c", "/bin/ls");
    search_session();
    size_t starts = 0;
    for (size_t i = 0; i < record.count; i++) starts += record.events[i].type == RT_EVENT_PROCESS;
    if (starts < 3) fail("only %zu starts", starts);
    unsetenv("API_TOKEN");
    unsetenv("NODE_ENV_TOKEN");
}

/* ---- Real programs, never further than this computer ---- */

/* Either it is there or the record admits that the program could not be observed. */
static void expect_or_gap(const char *line) {
    char *gaps = all_events(GAPS);
    if (!count_events(line) && !strstr(gaps, "protected files,net")) {
        char *net = all_events(NET | GAPS);
        fail("%s is missing:\n%s", line, net);
        free(net);
    }
    free(gaps);
}

static void test_real_node(void) {
    if (!installed("node")) skip("node is not installed");
    script("server.js",
           "const http = require('http'), dns = require('dns');\n"
           "const s = http.createServer((q, r) => r.end('hello'));\n"
           "s.listen(0, '127.0.0.1', () => {\n"
           "  http.get({port: s.address().port, host: 'localhost', agent: false}, r => {\n"
           "    r.on('data', d => console.log('' + d));\n"
           "    r.on('end', () => s.close(() => {\n"
           "      http.get('http://127.0.0.1:1/').on('error', e => {\n"
           "        console.log(e.code);\n"
           "        dns.lookup('no-such-host.invalid', e => console.log(e.code));\n"
           "      });\n"
           "    }));\n"
           "  });\n"
           "});\n");
    RUN("node", "server.js");
    expect_or_gap("1 listen ok tcp 127.0.0.1 PORT");
    expect_or_gap("1 connect pending tcp 127.0.0.1 PORT");
    expect_or_gap("1 connect ok tcp 127.0.0.1 PORT");
    expect_or_gap("1 connect refused tcp 127.0.0.1 1");
    expect_or_gap("1 resolve missing no-such-host.invalid");
    expect_or_gap("1 env NODE_OPTIONS missing");
    extra_name[0] = '\0';
}

static void test_real_python(void) {
    if (!installed("python3")) skip("python3 is not installed");
    script("server.py",
           "import asyncio, socket\n"
           "async def main():\n"
           "    s = await asyncio.start_server(lambda r, w: w.close(), '127.0.0.1', 0)\n"
           "    port = s.sockets[0].getsockname()[1]\n"
           "    r, w = await asyncio.open_connection('127.0.0.1', port)\n"
           "    print(await r.read())\n"
           "    w.close()\n"
           "    for p in 1, port:\n"
           "        try:\n"
           "            socket.create_server(('127.0.0.1', p)) if p > 1 else \\\n"
           "                await asyncio.open_connection('127.0.0.1', p)\n"
           "        except OSError as e: print(type(e).__name__)\n"
           "asyncio.run(main())\n"
           "try: socket.create_connection(('no-such-host.invalid', 80), 5)\n"
           "except OSError as e: print(type(e).__name__)\n");
    RUN("python3", "server.py");
    expect_or_gap("1 listen ok tcp 127.0.0.1 PORT");
    expect_or_gap("1 connect ok tcp 127.0.0.1 PORT");
    expect_or_gap("1 connect refused tcp 127.0.0.1 1");
    expect_or_gap("1 listen in-use tcp 127.0.0.1 PORT");
    expect_or_gap("1 resolve missing no-such-host.invalid");
    extra_name[0] = '\0';
}

static void test_real_git(void) {
    if (!installed("git")) skip("git is not installed");
    setenv("GIT_CONFIG_GLOBAL", "/dev/null", 1);
    RUN("git", "ls-remote", "git://127.0.0.1:1/x");
    expect_or_gap("1 connect refused tcp 127.0.0.1 1");
    unsetenv("GIT_CONFIG_GLOBAL");
}

const test tests[] = {
    {"tcp", test_tcp},
    {"connectx", test_connectx},
    {"net-syscall", test_syscall},
    {"later", test_later},
    {"never-asked", test_never_asked},
    {"undecided", test_undecided},
    {"net-threads", test_threads},
    {"listen", test_listen},
    {"datagrams", test_datagrams},
    {"unix", test_unix},
    {"resolve", test_resolve},
    {"give-up", test_give_up},
    {"framework", test_framework},
    {"net-architectures", test_architectures},
    {"getenv", test_getenv},
    {"names", test_names},
    {"own-insert", test_own_insert},
    {"secret", test_secret},
    {"real-node", test_real_node},
    {"real-python", test_real_python},
    {"real-git", test_real_git},
    {NULL, NULL},
};
