#include "harness.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

const char *observe_path;
const char *actors;
const char *libraries = RUNTELL_LIBRARIES;
char work[64];
char scene[80];
char session[80];
char record_path[80];
char actor[4096];
char out[OUT_SIZE];
rt_record record;

/* ---- Helpers ---- */

static void remove_work(void) {
    char command[256];
    if (!work[0]) return;
    snprintf(command, sizeof command, "chmod -R u+rwx %s 2>/dev/null; rm -rf %s", work, work);
    if (system(command) != 0) fprintf(stderr, "cannot delete %s\n", work);
}

_Noreturn void fail(const char *format, ...) {
    va_list list;
    va_start(list, format);
    fprintf(stderr, "FAILED: ");
    vfprintf(stderr, format, list);
    fprintf(stderr, "\n");
    va_end(list);
    exit(1);
}

_Noreturn void skip(const char *why) {
    printf("skipped: %s\n", why);
    exit(SKIPPED);
}

void check(bool ok, const char *what) {
    if (!ok) fail("%s: %s", what, strerror(errno));
}

static void set_up(void) {
    strcpy(work, "/tmp/runtell-test-XXXXXX");
    check(mkdtemp(work) != NULL, "mkdtemp");
    atexit(remove_work);
    snprintf(scene, sizeof scene, "%s/scene", work);
    snprintf(session, sizeof session, "%s/session", work);
    snprintf(record_path, sizeof record_path, "%s/out.rec", work);
    umask(0);
    check(chmod(work, 0777) == 0 && mkdir(scene, 0777) == 0 && mkdir(session, 0777) == 0, "mkdir");
    umask(022);
    use_actor("actor");
}

void in_scene(char *path, size_t size, const char *name) {
    snprintf(path, size, "%s/%s", scene, name);
}

void pause_ms(int ms) {
    struct timespec t = {ms / 1000, ms % 1000 * 1000000L};
    nanosleep(&t, NULL);
}

void await(const char *name) {
    char path[256];
    in_scene(path, sizeof path, name);
    for (int i = 0; i < 1000; i++) {
        if (access(path, F_OK) == 0) return;
        pause_ms(10);
    }
    fail("%s did not appear", name);
}

pid_t start(preparation prepare, const char *const *command) {
    const char *argv[24] = {observe_path, libraries, session, record_path};
    for (size_t i = 0; command[i]; i++) argv[4 + i] = command[i];
    pid_t pid = fork();
    check(pid >= 0, "fork");
    if (pid == 0) {
        if (prepare) prepare();
        execv(argv[0], (char *const *)argv);
        _exit(124);
    }
    return pid;
}

int wait_for(pid_t pid) {
    int status;
    check(waitpid(pid, &status, 0) == pid, "waitpid");
    return status;
}

int run(preparation prepare, const char *const *command) {
    int status = wait_for(start(prepare, command));
    if (!WIFEXITED(status)) fail("the observer was killed by signal %d", WTERMSIG(status));
    return WEXITSTATUS(status);
}

/* ---- Reading what was observed ---- */

static size_t used;
static bool used_ports;

static void print(const char *format, ...) {
    va_list list;
    va_start(list, format);
    used += (size_t)vsnprintf(out + used, sizeof out - used, format, list);
    va_end(list);
    if (used >= sizeof out) fail("too many events");
}

bool in_test(const char *path) {
    size_t n = strlen(scene);
    return strncmp(path, scene, n) == 0 && (path[n] == '/' || path[n] == '\0');
}

static void print_path(const char *path);

/* Ports that the system has chosen are letters, in the order in which they appear. */
static void print_port(int port) {
    static int seen[26];
    static size_t count;
    if (!used_ports) count = 0;
    used_ports = true;
    size_t i = 0;
    while (i < count && seen[i] != port) i++;
    if (port < 1024) {
        print(":%d", port);
        return;
    }
    if (i == 26) fail("too many ports");
    if (i == count) seen[count++] = port;
    print(":%c", 'a' + (int)i);
}

static void print_net(const rt_event *e) {
    print("%s %s", rt_net_op_name(e->u.net.op), rt_result_name(e->u.net.result));
    if (e->u.net.op == RT_NET_RESOLVE) {
        print(" %s\n", e->u.net.host);
        return;
    }
    print(" %s", rt_net_proto_name(e->u.net.proto));
    if (e->u.net.addr && e->u.net.addr[0] == '/') print_path(e->u.net.addr);
    else if (!e->u.net.addr) print(" ?");
    else if (e->u.net.addr[0] != '@') print(" %s", e->u.net.addr);
    else print(" %.*s", (int)strcspn(e->u.net.addr, "0123456789"), e->u.net.addr); /* unique */
    if (e->u.net.port) print_port(e->u.net.port);
    print("\n");
}

/* Only those of our tests, because every system has others. */
static bool is_test_variable(const char *variable) {
    return strncmp(variable, "TEST_", 5) == 0 || strncmp(variable, "NODE_ENV", 8) == 0;
}

static void print_path(const char *path) {
    if (in_test(path)) {
        print(" @%s", path + strlen(scene));
    } else {
        const char *name = strrchr(path, '/');
        print(" %s", name ? name + 1 : path);
    }
}

typedef struct known {
    uint64_t proc;
    bool alive;
} known;

/* Counts from 1 like the core will do. Also checks what must be true of every record. */
static size_t number_of(known *list, size_t *count, const rt_event *e) {
    size_t i = *count;
    /* That something is missing may turn out only after the end. */
    bool late = e->type == RT_EVENT_GAP;
    while (i > 0 && !(list[i - 1].proc == e->proc && (list[i - 1].alive || late))) i--;
    if (i == 0) {
        if (e->type != RT_EVENT_PROCESS) {
            fail("event %d of an unknown process", (int)(e - record.events));
        }
        if (*count >= 2000) fail("too many processes");
        list[*count] = (known){e->proc, true};
        i = ++*count;
    }
    if (e->type == RT_EVENT_EXIT) list[i - 1].alive = false;
    return i;
}

static size_t parent_of(const known *list, size_t count, uint64_t proc) {
    size_t i = count;
    while (i > 0 && list[i - 1].proc != proc) i--;
    if (proc && !i) fail("unknown parent");
    return i;
}

void read_record(void) {
    rt_error err = {RT_OK, 0, ""};
    FILE *f = fopen(record_path, "rb");
    check(f != NULL, record_path);
    rt_record_free(&record);
    if (rt_record_read(f, &record, &err) != RT_OK) fail("line %zu: %s", err.line, err.message);
    fclose(f);
    if (!record.complete) fail("the record is cut short");
}

void show(void) {
    static known list[2000];
    size_t count = 0;
    uint64_t time_us = 0;
    read_record();
    used = 0;
    used_ports = false;
    out[0] = '\0';
    for (size_t i = 0; i < record.count; i++) {
        const rt_event *e = &record.events[i];
        size_t proc = number_of(list, &count, e);
        if (e->time_us < time_us) fail("event %zu is out of order", i);
        time_us = e->time_us;
        switch (e->type) {
        case RT_EVENT_PROCESS:
            if (e->u.process.path[0] != '/') fail("relative program %s", e->u.process.path);
            print("%zu start", proc);
            print_path(e->u.process.path);
            print(" by %zu:", parent_of(list, count, e->u.process.parent));
            for (size_t k = 0; e->u.process.argv && e->u.process.argv[k]; k++) {
                const char *arg = e->u.process.argv[k];
                if (in_test(arg) || arg[0] == '/') {
                    print_path(arg);
                } else {
                    print(" %s", arg[0] && !strchr(arg, ' ') ? arg : "''");
                }
            }
            if (e->u.process.script) {
                print(" script");
                print_path(e->u.process.script);
            }
            for (size_t k = 0; e->u.process.env && e->u.process.env[k]; k++) {
                if (is_test_variable(e->u.process.env[k])) print(" %s", e->u.process.env[k]);
            }
            if (!e->u.process.env && !e->u.process.same_env) print(" without variables");
            print("\n");
            break;
        case RT_EVENT_EXIT:
            print("%zu exit %d", proc, (int)e->u.exit.code);
            print(e->u.exit.signal ? " %s\n" : "\n", e->u.exit.signal);
            break;
        case RT_EVENT_FILE:
            if (e->u.file.path[0] != '/') fail("relative path %s", e->u.file.path);
            if (!in_test(e->u.file.path)) break;
            print("%zu %s %s", proc, rt_file_op_name(e->u.file.op),
                  rt_result_name(e->u.file.result));
            print_path(e->u.file.path);
            if (e->u.file.to) print_path(e->u.file.to);
            if (e->u.file.existed == RT_EXISTED_NO) print(" new");
            if (e->u.file.existed == RT_EXISTED_YES) print(" old");
            print("\n");
            break;
        case RT_EVENT_GAP:
            print("%zu gap %s", proc, rt_gap_reason_name(e->u.gap.reason));
            for (unsigned bit = 1; bit <= RT_LOST_ARGUMENTS; bit <<= 1) {
                if (e->u.gap.lost & bit) print(" %s", rt_lost_name((rt_lost)bit));
            }
            if (e->u.gap.what) print_path(e->u.gap.what);
            print("\n");
            break;
        case RT_EVENT_NET:
            print("%zu ", proc);
            print_net(e);
            break;
        case RT_EVENT_ENV:
            if (!is_test_variable(e->u.env.name)) break;
            print("%zu env %s", proc, e->u.env.name);
            print(e->u.env.is_set ? "=%s\n" : " unset\n", e->u.env.value ? e->u.env.value : "");
            break;
        }
    }
}

int count_lines(const char *with) {
    int n = 0;
    for (const char *p = out; (p = strstr(p, with)); p += strlen(with)) n++;
    return n;
}

void expect(const char *expected) {
    show();
    if (strcmp(out, expected) != 0) fail("expected:\n%s\ngot:\n%s", expected, out);
}

void expect_code(int64_t code, int signal) {
    const char *name = rt_signal_name(signal);
    if (record.code != code || !record.signal != !name ||
        (name && strcmp(record.signal, name) != 0)) {
        fail("the command ended with %d, %s", (int)record.code,
             record.signal ? record.signal : "no signal");
    }
}

void play(const char *name, const char *expected) {
    int code = run(NULL, COMMAND(actor, name, scene));
    if (code != 0) fail("observe returned %d", code);
    expect(expected);
}

void use_actor(const char *name) {
    snprintf(actor, sizeof actor, "%s/%s", actors, name);
}

/* ---- Being somebody else ---- */

void become_nobody(void) {
    if (geteuid() == 0 && (setresgid(65534, 65534, 65534) || setresuid(65534, 65534, 65534))) {
        _exit(124);
    }
}

void need_root(void) {
    if (geteuid() != 0) skip("needs root");
}

void copy_actor(const char *name, mode_t mode) {
    char from[4096], to[256], buffer[65536];
    ssize_t n;
    strcpy(from, actor);
    in_scene(to, sizeof to, name);
    int in = open(from, O_RDONLY), copy = open(to, O_WRONLY | O_CREAT, 0700);
    check(in >= 0 && copy >= 0, "open");
    while ((n = read(in, buffer, sizeof buffer)) > 0) {
        check(write(copy, buffer, (size_t)n) == n, to);
    }
    close(in);
    close(copy);
    check(chmod(to, mode) == 0, "chmod");
    strcpy(actor, to);
}

/* ---- */

int run_test(int argc, char **argv, const test *tests) {
    if (argc != 4) return 2;
    observe_path = argv[1];
    actors = argv[2];
    for (; tests->name; tests++) {
        if (strcmp(argv[3], tests->name) != 0) continue;
        alarm(60); /* nothing here may hang */
        set_up();
        tests->run();
        rt_record_free(&record);
        return 0;
    }
    fprintf(stderr, "no test %s\n", argv[3]);
    return 2;
}
