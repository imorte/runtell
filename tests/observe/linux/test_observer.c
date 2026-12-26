/*
 * Runs the scenes of actor.c under the observer and compares the events one by one.
 * usage: test_observer <observe> <directory with the actors> <test>
 */
#include "runtell/record.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/audit.h>
#include <linux/capability.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <time.h>
#include <unistd.h>

#define SKIPPED 77

static const char *observe_path;
static const char *actors;
static char work[64];      /* holds the next three */
static char scene[80];     /* where the actor works, "@" in the expected events */
static char session[80];
static char record_path[80];

static char actor[4096];
static char out[1 << 20];

/* ---- Helpers ---- */

static void remove_work(void) {
    char command[256];
    if (!work[0]) return;
    snprintf(command, sizeof command, "chmod -R u+rwx %s 2>/dev/null; rm -rf %s", work, work);
    if (system(command) != 0) fprintf(stderr, "cannot delete %s\n", work);
}

static _Noreturn void fail(const char *format, ...) {
    va_list list;
    va_start(list, format);
    fprintf(stderr, "FAILED: ");
    vfprintf(stderr, format, list);
    fprintf(stderr, "\n");
    va_end(list);
    exit(1);
}

static _Noreturn void skip(const char *why) {
    printf("skipped: %s\n", why);
    exit(SKIPPED);
}

static void check(bool ok, const char *what) {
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
    snprintf(actor, sizeof actor, "%s/actor", actors);
}

static void in_scene(char *path, size_t size, const char *name) {
    snprintf(path, size, "%s/%s", scene, name);
}

static void pause_ms(int ms) {
    struct timespec t = {ms / 1000, ms % 1000 * 1000000L};
    nanosleep(&t, NULL);
}

/* Waits until the actor has created the file. */
static void await(const char *name) {
    char path[256];
    in_scene(path, sizeof path, name);
    for (int i = 0; i < 1000; i++) {
        if (access(path, F_OK) == 0) return;
        pause_ms(10);
    }
    fail("%s did not appear", name);
}

/* What to do in the new process before it becomes the observer. */
typedef void (*preparation)(void);

static pid_t start(preparation prepare, const char *const *command) {
    const char *argv[24] = {observe_path, "/nonexistent", session, record_path};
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

static int wait_for(pid_t pid) {
    int status;
    check(waitpid(pid, &status, 0) == pid, "waitpid");
    return status;
}

static int run(preparation prepare, const char *const *command) {
    int status = wait_for(start(prepare, command));
    if (!WIFEXITED(status)) fail("the observer was killed by signal %d", WTERMSIG(status));
    return WEXITSTATUS(status);
}

#define COMMAND(...) ((const char *const[]){__VA_ARGS__, NULL})

/* ---- Reading what was observed ---- */

static size_t used;

static void print(const char *format, ...) {
    va_list list;
    va_start(list, format);
    used += (size_t)vsnprintf(out + used, sizeof out - used, format, list);
    va_end(list);
    if (used >= sizeof out) fail("too many events");
}

static bool in_test(const char *path) {
    size_t n = strlen(scene);
    return strncmp(path, scene, n) == 0 && (path[n] == '/' || path[n] == '\0');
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

static rt_record record;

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

static void read_record(void) {
    rt_error err = {RT_OK, 0, ""};
    FILE *f = fopen(record_path, "rb");
    check(f != NULL, record_path);
    rt_record_free(&record);
    if (rt_record_read(f, &record, &err) != RT_OK) fail("line %zu: %s", err.line, err.message);
    fclose(f);
    if (!record.complete) fail("the record is cut short");
}

/* Puts the events into `out`: files of the scene, processes and gaps, one per line. */
static void show(void) {
    static known list[2000];
    size_t count = 0;
    uint64_t time_us = 0;
    read_record();
    used = 0;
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
            print("\n");
            break;
        case RT_EVENT_EXIT:
            print("%zu exit %d", proc, (int)e->u.exit.code);
            print(e->u.exit.signal ? " signal %d\n" : "\n", e->u.exit.signal);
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
            for (unsigned bit = 1; bit <= RT_LOST_CHILDREN; bit <<= 1) {
                if (e->u.gap.lost & bit) print(" %s", rt_lost_name((rt_lost)bit));
            }
            if (e->u.gap.what) print_path(e->u.gap.what);
            print("\n");
            break;
        default:
            fail("event %zu has type %d", i, (int)e->type);
        }
    }
}

static int count_lines(const char *with) {
    int n = 0;
    for (const char *p = out; (p = strstr(p, with)); p += strlen(with)) n++;
    return n;
}

static void expect(const char *expected) {
    show();
    if (strcmp(out, expected) != 0) fail("expected:\n%s\ngot:\n%s", expected, out);
}

static void expect_code(int64_t code, int signal) {
    if (record.code != code || record.signal != signal) {
        fail("the command ended with %d, signal %d", (int)record.code, record.signal);
    }
}

static void play(const char *name, const char *expected) {
    int code = run(NULL, COMMAND(actor, name, scene));
    if (code != 0) fail("observe returned %d", code);
    expect(expected);
}

/* ---- Being somebody else ---- */

static void become_nobody(void) {
    if (geteuid() == 0 && (setresgid(65534, 65534, 65534) || setresuid(65534, 65534, 65534))) {
        _exit(124);
    }
}

static void need_root(void) {
    if (geteuid() != 0) skip("needs root");
}

/* Copies the actor into the scene, so that owner and mode can be changed. */
static void copy_actor(const char *name, mode_t mode) {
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

/* ---- Files ---- */

static const char files_events[] = "1 write ok @/a new\n"
                                   "1 write ok @/a old\n"
                                   "1 read ok @/a\n"
                                   "1 read ok @/a\n"
                                   "1 read missing @/none\n"
                                   "1 read missing @/a/b\n"
                                   "1 write error @/a\n"
                                   "1 write ok @/a old\n"
                                   "1 read ok @/a\n"
                                   "1 write ok @/b new\n"
                                   "1 write ok @/b old\n"
                                   "1 mkdir ok @/d\n"
                                   "1 mkdir error @/d\n"
                                   "1 list ok @/d\n"
                                   "1 list ok @/d\n"
                                   "1 list missing @/nodir\n"
                                   "1 list error @/a\n"
                                   "1 probe ok @/a\n"
                                   "1 probe ok @/a\n"
                                   "1 probe ok @/a\n"
                                   "1 probe missing @/none\n"
                                   "1 probe ok @/a\n"
                                   "1 write ok @/s new\n"
                                   "1 probe ok @/s\n"
                                   "1 write ok @/h new\n"
                                   "1 write missing @/h2\n"
                                   "1 rename ok @/b @/c new\n"
                                   "1 rename missing @/none @/x\n"
                                   "1 write ok @/a old\n"
                                   "1 write ok @/a old\n"
                                   "1 delete ok @/c\n"
                                   "1 delete missing @/none\n"
                                   "1 delete ok @/d\n"
                                   "1 probe missing @/nodir\n"
                                   "1 exit 0\n";

static void expect_files(const char *first) {
    static char expected[4096];
    snprintf(expected, sizeof expected, "%s%s", first, files_events);
    expect(expected);
}

static void test_files(void) {
    run(NULL, COMMAND(actor, "files", scene));
    expect_files("1 start actor by 0: actor files @\n");
}

static void test_static(void) {
    snprintf(actor, sizeof actor, "%s/actor_static", actors);
    if (access(actor, X_OK) != 0) skip("no static C library");
    run(NULL, COMMAND(actor, "files", scene));
    expect_files("1 start actor_static by 0: actor_static files @\n");
    /* Nothing was loaded for it. */
    for (size_t i = 0; i < record.count; i++) {
        const rt_event *e = &record.events[i];
        if (e->type == RT_EVENT_FILE && e->u.file.op == RT_FILE_LOAD) fail("a library was loaded");
    }
}

static void test_descriptors(void) {
    run(NULL, COMMAND(actor, "descriptors", scene));
    show();
    /* Old systems do not know this call. */
    char *newer = strstr(out, "1 probe ok @/d/f\n1 probe ok @/d/f\n");
    if (newer) memmove(newer, newer + 17, strlen(newer + 17) + 1);
    const char *expected = "1 start actor by 0: actor descriptors @\n"
                           "1 mkdir ok @/d\n"
                           "1 mkdir ok @/d (deleted)\n"
                           "1 mkdir ok @/gone\n"
                           "1 list ok @/d\n"
                           "1 probe ok @/d (deleted)\n"
                           "1 probe ok @/gone\n"
                           "1 delete ok @/gone\n"
                           "1 write ok @/d/f new\n"
                           "1 write ok @/d (deleted)/f new\n"
                           "1 read missing @/gone/f\n"
                           "1 probe ok @/d/f\n"
                           "1 read ok @/d/../d/f\n"
                           "1 probe ok @/d/f\n"
                           "1 read ok @/d/f\n"
                           "1 rename ok @/d/f @/g new\n"
                           "1 write ok @/x new\n"
                           "1 write ok @/g old\n" /* exchanged */
                           "1 write ok @/d/../x old\n"
                           "1 mkdir ok @/d/e\n"
                           "1 delete ok @/d/e\n"
                           "1 probe ok @\n" /* where the file without a name is */
                           "1 write ok @/d/named new\n"
                           "1 exit 0\n";
    if (strcmp(out, expected) != 0) fail("expected:\n%s\ngot:\n%s", expected, out);
}

static void test_existed(void) {
    play("existed", "1 start actor by 0: actor existed @\n"
                    "1 mkdir ok @/d\n"
                    "1 mkdir ok @/d/sub\n"
                    "1 list ok @/d\n"
                    "1 write ok @/here new\n"
                    "1 write ok @/d/there new\n"
                    "1 write ok @/d/here new\n"
                    "1 write ok @/d/there old\n"
                    "1 write ok @/d/../here old\n"
                    "1 write ok @/excl new\n"
                    "1 write ok @/excl old\n"
                    "1 write ok @/link new\n"
                    "1 write ok @/dangling new\n"
                    "1 write ok @/link old\n"
                    "1 write ok @/dangling old\n"
                    "1 write ok @/linked new\n"
                    "1 write ok @/linked/there old\n"
                    "1 write ok @/linked/new new\n"
                    "1 write ok @/d/up new\n"
                    "1 write ok @/d/sub/deep new\n"
                    "1 write ok @/d/up/deep old\n"
                    "1 write ok @/d/up/deeper new\n"
                    "1 write ok @/a new\n"
                    "1 write ok @/b new\n"
                    "1 rename ok @/a @/b old\n"
                    "1 rename ok @/b @/c new\n"
                    "1 rename ok @/c @/d/here old\n"
                    "1 rename ok @/d/here @/d/nowhere new\n"
                    "1 rename ok @/dangling @/link old\n"
                    "1 rename ok @/d/nowhere @/d/moved new\n"
                    "1 write ok @/here old\n"
                    "1 rename ok @/d @/e new\n"
                    "1 rename ok @/e/../e @/e/../f new\n"
                    "1 write ok @/f/there old\n"
                    "1 write ok @/f/late new\n"
                    "1 exit 0\n");
    for (size_t i = 0; i < record.count; i++) {
        const rt_event *e = &record.events[i];
        if (e->type != RT_EVENT_FILE || !strstr(e->u.file.path, "/fd/77")) continue;
        if (e->u.file.existed == RT_EXISTED_NO) fail("%s was there", e->u.file.path);
    }
}

/* What the actor says it did is what must be seen, no more and no less. */
static void test_every_call(void) {
    static char expected[1 << 16];
    char path[80], line[256], op[16], existed[16], name[128];
    int error;
    snprintf(path, sizeof path, "%s/calls", work);
    run(NULL, COMMAND(actor, "every-call", scene, path));
    size_t n = (size_t)snprintf(expected, sizeof expected,
                                "1 start actor by 0: actor every-call @ calls\n");
    FILE *f = fopen(path, "r");
    check(f != NULL, path);
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "unknown %127s", name) == 1) {
            printf("cannot be tested here: %s\n", name);
            continue;
        }
        if (sscanf(line, "%d %15s %15s %127[^\n]", &error, op, existed, name) != 4) {
            fail("the actor wrote %s", line);
        }
        bool probe = strcmp(op, "probe") == 0;
        const char *result = "error";
        if (error == 0) result = "ok";
        if (error == ENOENT) result = "missing";
        if (error == EACCES || error == EPERM) result = "denied";
        if (probe && (error == EINVAL || error == ENODATA || error == EOPNOTSUPP)) result = "ok";
        n += (size_t)snprintf(expected + n, sizeof expected - n, "1 %s %s @/%s%s%s\n", op, result,
                              name, error || existed[0] == '-' ? "" : " ",
                              error || existed[0] == '-' ? "" : existed);
        if (n >= sizeof expected) fail("too many calls");
    }
    fclose(f);
    snprintf(expected + n, sizeof expected - n, "1 exit 0\n");
    expect(expected);
}

static void test_no_files(void) {
    play("no-files", "1 start actor by 0: actor no-files @\n"
                     "1 probe ok @\n"
                     "1 write ok @/gone new\n"
                     "1 read ok @/gone\n"
                     "1 delete ok @/gone\n"
                     "1 write ok @/ssssss new\n"
                     "1 write error @/ssssss\n"
                     "1 write ok @/first new\n"
                     "1 read ok @/first\n"
                     "1 write ok @/second new\n"
                     "1 delete ok @/first\n"
                     "1 gap dropped files actor\n"
                     "1 write ok @ old\n"
                     "1 exit 0\n");
}

static void test_addresses(void) {
    run(NULL, COMMAND(actor, "addresses", scene));
    show();
    expect_code(0, 0);
    if (count_lines("1 read missing @/last\n") != 1) fail("the last bytes of a page:\n%s", out);
    if (count_lines("1 read ") != 3 || count_lines("1 read error @/xxx") != 1 ||
        count_lines("1 read missing @/xxx") != 1 || count_lines("gap") != 0) {
        fail("got:\n%s", out);
    }
}

/* What cannot be told is a gap, once, and nothing else is missing. */
static void test_deep(void) {
    run(NULL, COMMAND(actor, "deep", scene));
    show();
    expect_code(0, 0);
    int made = count_lines("1 mkdir ok @/ddd");
    if (made < 15 || made >= 31) fail("%d directories", made);
    if (count_lines("1 gap dropped files actor\n") != 1 || count_lines("gap") != 1 ||
        count_lines("write") != 0) {
        fail("got:\n%s", out);
    }
}

/* A path in there is only reported if it is the same file for us. */
static void test_own_root(void) {
    run(NULL, COMMAND(actor, "own-root", scene));
    show();
    if (record.code == 77) skip("not allowed to mount");
    expect("1 start actor by 0: actor own-root @\n"
           "1 mkdir ok @/root\n"
           "1 mkdir ok @/same\n"
           "1 gap dropped files actor\n"
           "1 write ok @/same/file new\n"
           "1 write ok @/same/again new\n"
           "1 exit 0\n");
    for (size_t i = 0; i < record.count; i++) {
        const rt_event *e = &record.events[i];
        if (e->type != RT_EVENT_FILE) continue;
        const char *path = e->u.file.path;
        if (strcmp(path, "/inside") == 0 || strcmp(path, "/relative") == 0) {
            fail("%s is not a file of this system", path);
        }
    }
}

/* However it gets a view of its own, a path in there is not reported as one of ours. */
static void test_own_view(void) {
    static const char *const ways[] = {"unshare", "setns",      "clone", "mount",
                                       "move_mount", "pivot_root", "chroot"};
    char scenes[80];
    strcpy(scenes, scene);
    for (size_t i = 0; i < sizeof ways / sizeof *ways; i++) {
        snprintf(scene, sizeof scene, "%.60s/%s", scenes, ways[i]);
        char out_dir[256], in_dir[256];
        in_scene(out_dir, sizeof out_dir, "out");
        in_scene(in_dir, sizeof in_dir, "in");
        check(mkdir(scene, 0755) == 0 && mkdir(out_dir, 0755) == 0 && mkdir(in_dir, 0755) == 0,
              "mkdir");
        run(NULL, COMMAND(actor, "own-view", scene, ways[i]));
        show();
        if (record.code == 77) skip("not allowed to mount");
        expect_code(0, 0);
        /* With only another root directory it is the same file, by another path. */
        bool only_root = strcmp(ways[i], "chroot") == 0;
        if (count_lines("write ok @/out/x new\n") != only_root ||
            count_lines("gap dropped files actor\n") != !only_root) {
            fail("%s:\n%s", ways[i], out);
        }
        /* From outside only the first one can be followed. */
        if (only_root && !strstr(out, "write ok @/out/up/there old\n"
                                      "2 write ok @/out/up/there\n")) {
            fail("%s:\n%s", ways[i], out);
        }
    }
}

static void test_denied(void) {
    run(become_nobody, COMMAND(actor, "denied", scene));
    expect("1 start actor by 0: actor denied @\n"
           "1 write ok @/locked new\n"
           "1 write ok @/locked old\n"
           "1 write denied @/locked\n"
           "1 read denied @/locked\n"
           "1 exit 0\n");
}

/* A library is reported once as loaded, and not as read. */
static void test_library(void) {
    char library[256];
    copy_actor("plugin.so", 0755);
    snprintf(actor, sizeof actor, "%s/plugin.so", actors);
    in_scene(library, sizeof library, "lib.so");
    copy_actor("lib.so", 0755);
    snprintf(actor, sizeof actor, "%s/actor", actors);
    run(NULL, COMMAND(actor, "library", scene, library));
    expect("1 start actor by 0: actor library @ @/lib.so\n"
           "1 load ok @/lib.so\n"
           "1 read ok @/lib.so\n"
           "1 exit 0\n");
    size_t loaded = 0;
    for (size_t i = 0; i < record.count; i++) {
        const rt_event *e = &record.events[i];
        if (e->type != RT_EVENT_FILE || !strstr(e->u.file.path, "libc.so.6")) continue;
        if (e->u.file.op == RT_FILE_READ) fail("libc was reported as read");
        loaded += e->u.file.op == RT_FILE_LOAD;
    }
    if (loaded > 1) fail("libc was reported as loaded %zu times", loaded);
}

static void test_interrupted(void) {
    run(NULL, COMMAND(actor, "interrupted", scene));
    show();
    if (count_lines("1 read ok @/pipe\n") != 1 || count_lines("2 write ok @/pipe old\n") != 1 ||
        count_lines("read") != 1) {
        fail("got:\n%s", out);
    }
    expect_code(0, 0);
}

static void test_no_descriptors(void) {
    play("no-descriptors", "1 start actor by 0: actor no-descriptors @\n"
                           "1 write ok @/still here new\n"
                           "1 exit 0\n");
}

/* ---- Direct system calls and other architectures ---- */

static void test_raw(void) {
    snprintf(actor, sizeof actor, "%s/raw", actors);
    run(NULL, COMMAND(actor, scene));
    show();
    expect_code(0, 0);
#ifdef __x86_64__
    if (count_lines("1 write ok @/old new\n1 delete ok @/old\n") != 1) fail("got:\n%s", out);
    char path[256];
    in_scene(path, sizeof path, "i386");
    if ((access(path, F_OK) == 0) != (count_lines("1 gap arch files raw\n") == 1)) {
        fail("got:\n%s", out);
    }
#endif
    if (count_lines("1 write ok @/raw new\n") != 1) fail("got:\n%s", out);
}

static void test_raw_32(void) {
    snprintf(actor, sizeof actor, "%s/raw_32", actors);
    if (access(actor, X_OK) != 0) skip("cannot build 32-bit programs");
    int code = run(NULL, COMMAND(actor, scene));
    if (code == 126) skip("this system does not run 32-bit programs");
    expect("1 start raw_32 by 0: raw_32 @\n"
           "1 gap arch files raw_32\n"
           "1 exit 0\n");
    await("raw");
}

/* ---- Processes ---- */

static void test_forks(void) {
    play("forks", "1 start actor by 0: actor forks @\n"
                  "2 start actor by 1: actor forks @\n"
                  "3 start actor by 2: actor forks @\n"
                  "3 exit 6\n"
                  "2 write ok @/child new\n"
                  "2 exit 5\n"
                  "1 exit 0\n");
}

static void test_ignores_children(void) {
    play("ignores-children", "1 start actor by 0: actor ignores-children @\n"
                             "2 start actor by 1: actor ignores-children @\n"
                             "2 exit 6\n"
                             "1 exit 0\n");
}

/* The next three need the other `observe`, see order.c. */
static void test_killed_children(void) {
    setenv("RUNTELL_TEST_KILL", "child", 1);
    run(NULL, COMMAND(actor, "ignores-children", scene));
    expect("1 start actor by 0: actor ignores-children @\n"
           "2 start actor by 1: actor ignores-children @\n"
           "2 exit 0 signal 9\n"
           "1 exit 0\n");
    run(NULL, COMMAND(actor, "forks", scene));
    expect("1 start actor by 0: actor forks @\n"
           "2 start actor by 1: actor forks @\n"
           "2 exit 0 signal 9\n"
           "1 exit 99\n");
}

/* Two processes are killed while they start another one. Those are orphans. */
static void test_killed_parents(void) {
    setenv("RUNTELL_TEST_KILL", "parent", 1);
    run(NULL, COMMAND(actor, "forks", scene));
    show();
    expect_code(0, SIGKILL);
    if (count_lines(" start actor by ") != 3 || count_lines(": actor forks @\n") != 3 ||
        count_lines(" exit 0 signal 9\n") != 2 || count_lines(" exit 6\n") != 1 ||
        count_lines("gap") != 0) {
        fail("got:\n%s", out);
    }
}

/* Nobody is left who could tell what the child was. That has to be said. */
static void test_killed_family(void) {
    setenv("RUNTELL_TEST_KILL", "both", 1);
    run(NULL, COMMAND(actor, "ignores-children", scene));
    show();
    expect_code(0, SIGKILL);
    if (count_lines(" start ") != 2 && count_lines("1 gap dropped files net env children\n") != 1) {
        fail("got:\n%s", out);
    }
}

static void test_executes(void) {
    play("executes", "1 start actor by 0: actor executes @\n"
                     "2 start actor by 1: actor executes @\n"
                     "2 probe missing @/none\n"
                     "2 start actor by 1: '' exit . '' ''\n"
                     "2 exit 3\n"
                     "3 start actor by 1: spawned exit . '' ''\n"
                     "3 exit 3\n"
                     "4 start actor by 1: actor executes @\n"
                     "4 start actor by 1: '' exit . '' ''\n"
                     "4 exit 3\n"
                     "1 start actor by 0: last exit . '' ''\n"
                     "1 exit 3\n");
}

static void test_signaled(void) {
    play("killed", "1 start actor by 0: actor killed @\n1 exit 0 signal 9\n");
    expect_code(0, SIGKILL);
    play("crashes", "1 start actor by 0: actor crashes @\n1 exit 0 signal 11\n");
    expect_code(0, SIGSEGV);
}

/* ---- Ending in the middle of a call ---- */

#define MAX_NAMES 20000

static int compare_names(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

/* What there must be in the scene if exactly the reported changes were made. */
static size_t expected_names(char **names) {
    size_t count = 0;
    for (size_t i = 0; i < record.count; i++) {
        const rt_event *e = &record.events[i];
        if (e->type != RT_EVENT_FILE || e->u.file.result != RT_RESULT_OK) continue;
        rt_file_op op = e->u.file.op;
        if (!in_test(e->u.file.path) || strcmp(e->u.file.path, scene) == 0) continue;
        const char *path = e->u.file.path + strlen(scene) + 1;
        if (op == RT_FILE_DELETE || op == RT_FILE_RENAME) {
            size_t k = 0;
            while (k < count && strcmp(names[k], path) != 0) k++;
            if (k == count) fail("%s is gone, but was never there", path);
            names[k] = names[--count];
        }
        if (op == RT_FILE_RENAME) path = e->u.file.to + strlen(scene) + 1;
        if (op == RT_FILE_WRITE || op == RT_FILE_MKDIR || op == RT_FILE_RENAME) {
            if (count == MAX_NAMES) fail("too many files");
            names[count++] = (char *)path;
        }
    }
    qsort(names, count, sizeof *names, compare_names);
    return count;
}

/* Returns how many changes are missing from the record, or are in it but did not happen. */
static size_t compare_with_disk(void) {
    static char *reported[MAX_NAMES], *found[MAX_NAMES];
    size_t n = expected_names(reported), count = 0, wrong = 0, a = 0, b = 0;
    DIR *d = opendir(scene);
    check(d != NULL, scene);
    for (struct dirent *entry; (entry = readdir(d));) {
        if (entry->d_name[0] == '.') continue;
        if (count == MAX_NAMES) fail("too many files");
        check((found[count++] = strdup(entry->d_name)) != NULL, "strdup");
    }
    closedir(d);
    qsort(found, count, sizeof *found, compare_names);
    while (a < n || b < count) {
        int order = a == n ? 1 : b == count ? -1 : strcmp(reported[a], found[b]);
        if (order != 0) wrong++;
        if (order <= 0) a++;
        if (order >= 0) b++;
    }
    for (size_t i = 0; i < count; i++) free(found[i]);
    return wrong;
}

static void empty_scene(void) {
    char command[256];
    snprintf(command, sizeof command, "rm -rf %s && mkdir %s", scene, scene);
    check(system(command) == 0, command);
}

/*
 * A call may have changed the disk although its thread never came back from it. On a busy
 * system the tracer can miss, once in hundreds of times, that a thread did not even start
 * its call. Then it says that it does not know.
 */
static void test_ends_busy(void) {
    static const char *const ways[] = {"killed", "exits", "exec"};
    int gaps = 0;
    for (int round = 0; round < 60; round++) {
        const char *way = ways[round % 3];
        run(NULL, COMMAND(actor, "ends-busy", scene, way));
        show();
        expect_code(round % 3 ? 3 : 0, round % 3 ? 0 : SIGKILL);
        size_t wrong = compare_with_disk();
        if (wrong) fail("%s, round %d: %zu changes are wrong", way, round, wrong);
        int unknown = count_lines("gap dropped files actor\n");
        if (count_lines("gap") != unknown) fail("%s, round %d: another gap", way, round);
        gaps += unknown;
        empty_scene();
    }
    if (gaps > 3) fail("%d gaps", gaps);
    if (gaps) printf("%d gaps\n", gaps);
}

/* Needs the other `observe`, see order.c. What is not known has to be said. */
static void test_ends_unseen(void) {
    int incomplete = 0;
    setenv("RUNTELL_TEST_END", "unseen", 1);
    for (int round = 0; round < 20; round++) {
        run(NULL, COMMAND(actor, "ends-busy", scene, round % 2 ? "killed" : "exits"));
        show();
        size_t wrong = compare_with_disk();
        if (wrong && !count_lines("gap")) fail("round %d: %zu changes are wrong", round, wrong);
        incomplete += wrong > 0;
        empty_scene();
    }
    if (!incomplete) fail("nothing was ever missing, so this has tested nothing");
}

static void test_threads(void) {
    run(NULL, COMMAND(actor, "threads", scene));
    show();
    if (count_lines("1 write ok @/t") != 800 || count_lines("\n") != 802) fail("got:\n%s", out);
    play("first-thread-ends", "1 start actor by 0: actor first-thread-ends @\n"
                              "1 write ok @/late new\n"
                              "1 exit 4\n");
    play("exec-thread", "1 start actor by 0: actor exec-thread @\n"
                        "1 write ok @/before new\n"
                        "1 start actor by 0: '' exit .\n"
                        "1 exit 3\n");
}

static void test_many(void) {
    run(NULL, COMMAND(actor, "many", scene));
    show();
    expect_code(0, 0);
    int unknown = count_lines("gap dropped files actor\n"); /* see test_ends_busy */
    if (count_lines(" start ") != 201 || count_lines(" exit ") != 201 || unknown > 3 ||
        count_lines("gap") != unknown) {
        fail("%d starts, %d exits, %d gaps", count_lines(" start "), count_lines(" exit "),
             count_lines("gap"));
    }
    if (count_lines(" exit 0 signal 9\n") != 30) fail("not all killed processes were seen");
}

static void test_untraced(void) {
    play("untraced", "1 start actor by 0: actor untraced @\n"
                     "2 start actor by 1: actor untraced @\n"
                     "2 write ok @/escaped new\n"
                     "2 exit 0\n"
                     "1 exit 0\n");
}

/* It is not waited for, not killed, and keeps working. */
static void test_leaves_behind(void) {
    char late[256];
    in_scene(late, sizeof late, "late");
    run(NULL, COMMAND(actor, "leaves-behind", scene));
    if (access(late, F_OK) == 0) fail("the observer waited for the end");
    expect("1 start actor by 0: actor leaves-behind @\n"
           "1 exit 0\n"
           "2 start actor by 1: actor leaves-behind @\n"
           "2 gap running files net env children actor\n");
    await("late");
}

static void test_killed_observer(void) {
    pid_t pid = start(NULL, COMMAND(actor, "slow", scene));
    await("ready");
    kill(pid, SIGKILL);
    wait_for(pid);
    await("done");
}

/* ---- Starting ---- */

static void write_script(const char *name, const char *text) {
    char path[256];
    in_scene(path, sizeof path, name);
    FILE *f = fopen(path, "w");
    check(f != NULL, path);
    fputs(text, f);
    fclose(f);
    check(chmod(path, 0755) == 0, path);
}

static void use_path(void) {
    char path[300];
    snprintf(path, sizeof path, "/nonexistent:%s:/usr/bin:/bin", scene);
    setenv("PATH", path, 1);
}

static void expect_failure(const char *name, int expected) {
    int code = run(use_path, COMMAND(name));
    if (code != expected) fail("%s: %d instead of %d", name, code, expected);
}

static void test_starting(void) {
    char path[256];
    write_script("script", "#!/bin/sh\nread x < $0\nexit 7\n");
    write_script("bare", "exit 8\n");
    write_script("broken", "#!/nonexistent/interpreter\n");
    write_script("locked", "#!/bin/sh\n");
    in_scene(path, sizeof path, "locked");
    check(chmod(path, 0644) == 0, "chmod");

    run(use_path, COMMAND("script", "x"));
    show();
    expect_code(7, 0);
    if (!strstr(out, " by 0: sh @/script x\n") || !strstr(out, "1 read ok @/script\n")) {
        fail("got:\n%s", out);
    }
    run(use_path, COMMAND("bare"));
    show();
    expect_code(8, 0);
    if (count_lines(" by 0: sh @/bare\n") != 1 || count_lines("start") != 1) fail("got:\n%s", out);

    expect_failure("no such command", 127);
    expect_failure("", 127);
    expect_failure("/nonexistent/command", 127);
    expect_failure("locked", 126);
    expect_failure("broken", 126);
    expect_failure("/tmp", 126);
}

/* ---- Signals ---- */

static int output[2];

static void capture(void) {
    dup2(output[1], 1);
    setpgid(0, 0);
}

static void expect_output(const char *expected) {
    char text[256] = "";
    ssize_t n = read(output[0], text, sizeof text - 1);
    if (n < 0 || strcmp(text, expected) != 0) fail("expected %sgot %s", expected, text);
}

static void test_signals(void) {
    char ready[256];
    in_scene(ready, sizeof ready, "ready");
    check(pipe(output) == 0, "pipe");
    /* To the observer alone, as `kill` and `timeout` do. */
    pid_t pid = start(capture, COMMAND(actor, "signals", scene));
    await("ready");
    kill(pid, SIGUSR1);
    pause_ms(100);
    kill(pid, SIGTERM);
    wait_for(pid);
    expect_output("INT 0 TERM 1 CONT 0 USR1 1 TSTP 0\n");
    /* To the group. */
    check(unlink(ready) == 0, "unlink");
    pid = start(capture, COMMAND(actor, "signals", scene));
    await("ready");
    kill(-pid, SIGUSR1);
    pause_ms(100);
    kill(-pid, SIGINT);
    wait_for(pid);
    expect_output("INT 1 TERM 0 CONT 0 USR1 1 TSTP 0\n");
    show();
    expect_code(0, 0);
}

/* `timeout` sends a signal to the command and then to the group. */
static void test_blocked_signal(void) {
    check(pipe(output) == 0, "pipe");
    pid_t pid = start(capture, COMMAND(actor, "waits", scene));
    await("ready");
    pause_ms(50);
    kill(pid, SIGTERM);
    kill(-pid, SIGTERM);
    wait_for(pid);
    expect_output("TERM 1\n");
    char ready[256];
    in_scene(ready, sizeof ready, "ready");
    check(unlink(ready) == 0, "unlink");
    pid = start(capture, COMMAND(actor, "waits", scene));
    await("ready");
    pause_ms(50);
    kill(pid, SIGTERM);
    wait_for(pid);
    expect_output("TERM 1\n");
}

static void test_group_signals(void) {
    check(pipe(output) == 0, "pipe");
    int status = wait_for(start(capture, COMMAND(actor, "group-signals", scene)));
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) fail("the observer: %#x", status);
    show();
    if (record.code != 5) {
        char text[1024] = "";
        ssize_t n = read(output[0], text, sizeof text - 1);
        fail("the command ended with %d:\n%s", (int)record.code, n > 0 ? text : "");
    }
}

/* What `nohup` does: whoever starts later must not be killed when the terminal is closed. */
static void ignore_hangup(void) {
    signal(SIGHUP, SIG_IGN);
}

static void test_ignored_signal(void) {
    run(ignore_hangup, COMMAND("sh", "-c", "kill -HUP $$; exit 5"));
    show();
    expect_code(5, 0);
    run(NULL, COMMAND("sh", "-c", "kill -HUP $$; exit 5"));
    show();
    expect_code(0, SIGHUP);
}

/* A timer that was set before Runtell started is meant for the command. */
static void set_alarm(void) {
    alarm(1);
}

static void test_alarm(void) {
    if (run(set_alarm, COMMAND("sleep", "10")) != 0) fail("the observer was killed");
    show();
    expect_code(0, SIGALRM);
}

static char state_of(pid_t pid) {
    char name[64], line[256], state = '?';
    snprintf(name, sizeof name, "/proc/%d/status", (int)pid);
    FILE *f = fopen(name, "r");
    while (f && fgets(line, sizeof line, f)) sscanf(line, "State: %c", &state);
    if (f) fclose(f);
    return state;
}

/* Only Runtell is told to continue. It has to tell the command. */
static void continue_alone(preparation prepare) {
    char ready[256];
    in_scene(ready, sizeof ready, "ready");
    pid_t pid = start(prepare, COMMAND(actor, "suspends", scene));
    await("ready");
    for (int i = 0; i < 200 && state_of(pid) != 'T'; i++) pause_ms(10);
    if (state_of(pid) != 'T') fail("the observer did not stop");
    pause_ms(100);
    kill(pid, SIGCONT);
    wait_for(pid);
    read_record();
    expect_code(0, 0);
    check(unlink(ready) == 0, "unlink");
}

/* A shell with job control: sees the observer stop and continue with the command. */
static preparation extra;

static void capture_and_extra(void) {
    capture();
    if (extra) extra();
}

static void as_shell(const char *terminal, const char *name, const char *more) {
    setsid();
    int fd = open(terminal, O_RDWR);
    if (fd < 0) _exit(10);
    signal(SIGTTOU, SIG_IGN);
    pid_t pid = start(capture_and_extra, COMMAND(actor, name, scene, more));
    setpgid(pid, pid);
    if (tcsetpgrp(fd, pid) != 0) _exit(11);
    int status;
    if (waitpid(pid, &status, WUNTRACED) != pid) _exit(12);
    if (WIFSTOPPED(status)) {
        tcsetpgrp(fd, getpid());
        pause_ms(50);
        tcsetpgrp(fd, pid);
        kill(-pid, SIGCONT);
        char resumed[256];
        in_scene(resumed, sizeof resumed, "resumed");
        close(open(resumed, O_WRONLY | O_CREAT, 0644));
        if (waitpid(pid, &status, WUNTRACED) != pid) _exit(13);
        if (WIFSTOPPED(status)) _exit(14);
        _exit(WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 20 : 15);
    }
    _exit(WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 21 : 16);
}

/* Not a key: waits until the shell has continued the command. */
#define RESUMED "."

static int in_terminal(const char *name, const char *more, const char *keys) {
    char *terminal;
    int master = posix_openpt(O_RDWR | O_NOCTTY);
    check(master >= 0 && grantpt(master) == 0 && unlockpt(master) == 0, "posix_openpt");
    terminal = ptsname(master);
    pid_t shell = fork();
    if (shell == 0) as_shell(terminal, name, more);
    await("ready");
    for (; *keys; keys++) {
        if (*keys == RESUMED[0]) {
            await("resumed");
            continue;
        }
        pause_ms(150);
        check(write(master, keys, 1) == 1, "write to the terminal");
    }
    int status = wait_for(shell);
    char file[256];
    in_scene(file, sizeof file, "ready");
    unlink(file);
    in_scene(file, sizeof file, "resumed");
    unlink(file);
    close(master);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

#define CTRL_C "\003"
#define CTRL_Z "\032"

static void test_terminal(void) {
    check(pipe(output) == 0, "pipe");
    int code = in_terminal("signals", NULL, CTRL_C);
    if (code != 21) fail("Ctrl+C: %d", code);
    expect_output("INT 1 TERM 0 CONT 0 USR1 0 TSTP 0\n");
    code = in_terminal("signals", NULL, CTRL_Z RESUMED CTRL_C);
    if (code != 20) fail("Ctrl+Z: %d", code);
    expect_output("INT 1 TERM 0 CONT 1 USR1 0 TSTP 0\n");
    /* The command does not want to be stopped, so Runtell is not either. */
    code = in_terminal("signals", "handle-stop", CTRL_Z CTRL_C);
    if (code != 21) fail("Ctrl+Z that is handled: %d", code);
    expect_output("INT 1 TERM 0 CONT 0 USR1 0 TSTP 1\n");
    code = in_terminal("suspends", NULL, "");
    if (code != 20) fail("SIGSTOP: %d", code);
    expect("1 start actor by 0: actor suspends @\n"
           "1 write ok @/ready new\n"
           "1 write ok @/continued new\n"
           "1 exit 0\n");
}

/* ---- Limits ---- */

static void test_traces(void) {
    run(NULL, COMMAND(actor, "traces", scene));
    expect("1 start actor by 0: actor traces @\n"
           "2 start actor by 1: actor traces @\n"
           "2 gap trace children actor\n"
           "2 exit 1\n"
           "1 exit 1\n");
}

static void test_listener(void) {
    run(NULL, COMMAND(actor, "listener", scene));
    show();
    if (record.code == 77) skip("a program cannot let another one decide");
    expect("1 start actor by 0: actor listener @\n"
           "1 write ok @/before new\n"
           "1 gap trace files actor\n"
           "2 start actor by 1: actor listener @\n"
           "2 gap trace files actor\n"
           "2 write ok @/child new\n"
           "2 start actor by 1: later exit .\n"
           "2 gap trace files actor\n"
           "2 exit 3\n"
           "1 exit 0\n");
}

static void test_ring(void) {
    run(NULL, COMMAND(actor, "ring", scene));
    show();
    if (record.code == 77) skip("io_uring is not available");
    expect("1 start actor by 0: actor ring @\n"
           "1 write ok @/after nothing new\n"
           "1 gap trace files net actor\n"
           "1 write ok @/after open new\n"
           "1 probe ok @/by ring\n"
           "1 exit 0\n");
    /* One where the system looks for requests by itself. */
    run(NULL, COMMAND(actor, "ring", scene, "polled"));
    show();
    if (record.code == 77) skip("io_uring needs a call for every request");
    expect("1 start actor by 0: actor ring @ polled\n"
           "1 gap trace files net actor\n"
           "1 exit 0\n");
}

static const char untraced_events[] = "1 start actor by 0: actor files @\n"
                                      "1 gap trace files net env children actor\n"
                                      "1 exit 0\n";

/* Makes one system call fail, for all requests or, if it is not 0, for one. */
static void forbid(unsigned call, unsigned request, unsigned error) {
    struct sock_filter code[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, call, 0, 4),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, request, 1, 0),
        BPF_JUMP(BPF_JMP | BPF_JA, 0, 0, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | error),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    if (request) code[4].k = 1; /* another request: allowed */
    struct sock_fprog program = {sizeof code / sizeof *code, code};
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) || prctl(PR_SET_SECCOMP, 2, &program)) _exit(124);
}

/* As under a container profile that forbids it. */
static void forbid_ptrace(void) {
    forbid(SYS_ptrace, 0, EPERM);
}

/* As before Linux 5.3. */
static void forbid_call_info(void) {
    forbid(SYS_ptrace, 0x420e /* PTRACE_GET_SYSCALL_INFO */, EIO);
}

static void forbid_seccomp(void) {
    forbid(SYS_seccomp, 0, ENOSYS);
}

/* The leak check of a sanitizer build is a tracer too and would fail. */
static void no_leak_check(void) {
    setenv("ASAN_OPTIONS", "detect_leaks=0", 1);
}

/* Without a tracer Runtell has to notice by itself that the command was stopped. */
static void test_stopping(void) {
    no_leak_check();
    check(pipe(output) == 0, "pipe");
    continue_alone(NULL);
    continue_alone(forbid_ptrace);
    extra = forbid_ptrace;
    int code = in_terminal("signals", NULL, CTRL_Z RESUMED CTRL_C);
    if (code != 20) fail("Ctrl+Z: %d", code);
    expect_output("INT 1 TERM 0 CONT 1 USR1 0 TSTP 0\n");
    code = in_terminal("suspends", NULL, "");
    if (code != 20) fail("SIGSTOP: %d", code);
}

#if defined(__SANITIZE_ADDRESS__)
#define SANITIZED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define SANITIZED 1
#endif
#endif

/* The command has started: whatever happens to us, its result is the result. */
static void test_low_memory(void) {
#ifdef SANITIZED
    skip("the sanitizer needs memory itself");
#endif
    char go[256];
    const struct rlimit nothing = {1 << 20, 1 << 20};
    pid_t pid = start(NULL, COMMAND(actor, "many-arguments", scene));
    await("ready");
    check(prlimit(pid, RLIMIT_AS, &nothing, NULL) == 0, "prlimit");
    in_scene(go, sizeof go, "go");
    close(open(go, O_WRONLY | O_CREAT, 0644));
    int status = wait_for(pid);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) fail("the observer: %#x", status);
    show();
    expect_code(3, 0);
    if (!strstr(out, "2 start actor by 1:\n2 exit 3\n1 write ok @/after new\n1 exit 3\n"
                     "1 gap dropped files net env children\n")) {
        fail("got:\n%s", out);
    }
}

static void test_forbidden(void) {
    no_leak_check();
    int code = run(forbid_ptrace, COMMAND(actor, "files", scene));
    if (code != 0) fail("observe returned %d", code);
    expect(untraced_events);
    run(forbid_ptrace, COMMAND(actor, "killed", scene));
    read_record();
    expect_code(0, SIGKILL);
    if (run(forbid_ptrace, COMMAND("no such command")) != 127) fail("not found");
    run(forbid_call_info, COMMAND(actor, "exit", scene));
    expect("1 start actor by 0: actor exit @\n"
           "1 gap trace files net env children actor\n"
           "1 exit 3\n");

    run(forbid_seccomp, COMMAND(actor, "forks", scene));
    expect("1 start actor by 0: actor forks @\n"
           "1 gap trace files actor\n"
           "2 start actor by 1: actor forks @\n"
           "3 start actor by 2: actor forks @\n"
           "3 exit 6\n"
           "2 exit 5\n"
           "1 exit 0\n");
}

/* Only one of them can trace. The inner one says that it does not. */
static void test_nested(void) {
    char inner[256];
    no_leak_check();
    in_scene(inner, sizeof inner, "inner.rec");
    run(NULL, COMMAND(observe_path, "/nonexistent", session, inner, actor, "files", scene));
    show();
    expect_code(0, 0);
    if (count_lines("mkdir ok @/d\n") != 1) fail("got:\n%s", out);
    strcpy(record_path, inner);
    expect(untraced_events);
}

/* In a container root may not look at other users' processes. */
static void test_other_user(void) {
    need_root();
    run(NULL, COMMAND(actor, "other-user", scene, scene));
    expect_files("1 start actor by 0: actor other-user @ @\n"
                 "1 write ok @ old\n"
                 "1 start actor by 0: other files @\n");
}

/* The system hides programs that may be run but not read. */
static void test_unreadable(void) {
    need_root();
    copy_actor("secret", 0711);
    int code = run(become_nobody, COMMAND(actor, "files", scene));
    if (code != 0) fail("observe returned %d", code);
    expect("1 start @/secret by 0: @/secret files @\n"
           "1 gap protected files @/secret\n"
           "1 exit 0\n");
}

/*
 * Run by itself it gets its rights and is not observed, further down it loses them. The
 * actor ends with the number of the rights that it has.
 */
static void expect_loss_of_rights(const char *plain, int rights) {
    char expected[256];
    snprintf(expected, sizeof expected, "1 start @/rights by 0: @/rights rights @\n"
                                        "1 gap protected files net env children @/rights\n"
                                        "1 exit %d\n", rights);
    run(become_nobody, COMMAND(actor, "rights", scene));
    expect(expected);
    run(become_nobody, COMMAND(plain, "runs", scene, actor, actor, "rights", scene));
    show();
    if (!strstr(out, "2 start @/rights by 1: @/rights rights @\n"
                     "2 gap protected files net env children @/rights\n"
                     "2 exit 0\n")) {
        fail("got:\n%s", out);
    }
}

static void test_privileges(void) {
    struct statvfs fs;
    struct vfs_cap_data raw_sockets = {VFS_CAP_REVISION_2 | VFS_CAP_FLAGS_EFFECTIVE,
                                       {{1u << CAP_NET_RAW, 0}, {0, 0}}};
    char plain[4096];
    need_root();
    if (statvfs(work, &fs) == 0 && fs.f_flag & ST_NOSUID) skip("no special rights in /tmp");
    strcpy(plain, actor);
    copy_actor("rights", 04755); /* those of its owner */
    expect_loss_of_rights(plain, 1);
    check(chmod(actor, 02755) == 0, "chmod"); /* those of its group */
    expect_loss_of_rights(plain, 2);
    check(chmod(actor, 0755) == 0, "chmod"); /* a single one, like ping has it */
    check(setxattr(actor, "security.capability", &raw_sockets, sizeof raw_sockets, 0) == 0,
          "setxattr");
    expect_loss_of_rights(plain, 4);
}

/* ---- */

static const struct {
    const char *name;
    void (*run)(void);
} tests[] = {
    {"files", test_files},
    {"static", test_static},
    {"descriptors", test_descriptors},
    {"existed", test_existed},
    {"every-call", test_every_call},
    {"no-files", test_no_files},
    {"own-view", test_own_view},
    {"addresses", test_addresses},
    {"deep", test_deep},
    {"own-root", test_own_root},
    {"denied", test_denied},
    {"library", test_library},
    {"interrupted", test_interrupted},
    {"no-descriptors", test_no_descriptors},
    {"raw", test_raw},
    {"raw-32", test_raw_32},
    {"forks", test_forks},
    {"ignores-children", test_ignores_children},
    {"killed-children", test_killed_children},
    {"killed-parents", test_killed_parents},
    {"killed-family", test_killed_family},
    {"executes", test_executes},
    {"signaled", test_signaled},
    {"ends-busy", test_ends_busy},
    {"ends-unseen", test_ends_unseen},
    {"threads", test_threads},
    {"many", test_many},
    {"untraced", test_untraced},
    {"leaves-behind", test_leaves_behind},
    {"killed-observer", test_killed_observer},
    {"starting", test_starting},
    {"signals", test_signals},
    {"blocked-signal", test_blocked_signal},
    {"group-signals", test_group_signals},
    {"ignored-signal", test_ignored_signal},
    {"alarm", test_alarm},
    {"stopping", test_stopping},
    {"low-memory", test_low_memory},
    {"terminal", test_terminal},
    {"traces", test_traces},
    {"listener", test_listener},
    {"ring", test_ring},
    {"forbidden", test_forbidden},
    {"nested", test_nested},
    {"other-user", test_other_user},
    {"unreadable", test_unreadable},
    {"privileges", test_privileges},
};

int main(int argc, char **argv) {
    if (argc != 4) return 2;
    observe_path = argv[1];
    actors = argv[2];
    for (size_t i = 0; i < sizeof tests / sizeof *tests; i++) {
        if (strcmp(argv[3], tests[i].name) != 0) continue;
        alarm(60); /* nothing here may hang */
        set_up();
        tests[i].run();
        rt_record_free(&record);
        return 0;
    }
    fprintf(stderr, "no test %s\n", argv[3]);
    return 2;
}
