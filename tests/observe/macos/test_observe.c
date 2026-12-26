/*
 * Runs commands with and without the observer in the same fresh directory, compares
 * what they print and return, and checks the recorded events.
 *
 * usage: test_observe <observe> <library dir> <programs dir> <work dir> <test>
 *
 * Events are compared as text, one per line:
 *
 *   1 start 0 BIN/actor | actor touch one
 *   1 write ok one
 *   1 gap protected files,net /bin/sh
 *   1 exit 0
 *
 * Processes are numbered in order of appearance. Files outside of the directory and
 * of the programs are left out. After a script's interpreter and arguments comes the path of
 * the script in brackets. Some tests also look whether a file was there before, which adds
 * " (new)" or " (old)". Ports that the system has chosen are PORT.
 */
#include "runtell/record.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <removefile.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <util.h>

#define SKIPPED 77
#define NOT_STARTED 211
#define MAX_PROCESSES 256

extern char **environ;

static const char *observe, *library_dir, *programs;
static char work[PATH_MAX]; /* new for every test */
static char home[PATH_MAX];
static char run_dir[PATH_MAX], session_dir[PATH_MAX], record_path[PATH_MAX];
static char actor[PATH_MAX];
static int failures;

static void fail(const char *format, ...) {
    va_list args;
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    fputc('\n', stderr);
    failures++;
}

static void die(const char *what) {
    perror(what);
    exit(1);
}

static void skip(const char *why) {
    printf("skipped: %s\n", why);
    exit(SKIPPED);
}

/* ---- Files ---- */

static void write_file(const char *directory, const char *name, const char *text, mode_t mode) {
    char path[PATH_MAX];
    snprintf(path, sizeof path, "%s/%s", directory, name);
    FILE *f = fopen(path, "w");
    if (!f || fputs(text, f) < 0 || fclose(f) != 0 || chmod(path, mode) != 0) die(path);
}

/* Up to a limit; the caller frees it. */
static char *read_file(const char *directory, const char *name) {
    char path[PATH_MAX];
    snprintf(path, sizeof path, "%s/%s", directory, name);
    char *text = calloc(1, 1 << 20);
    FILE *f = fopen(path, "r");
    if (!text) die("calloc");
    if (f) {
        if (fread(text, 1, (1 << 20) - 1, f) == 0 && ferror(f)) die(path);
        fclose(f);
    }
    return text;
}

static void clear_directory(const char *path) {
    /* Everything this test makes is below its own directory. */
    if (strncmp(path, work, strlen(work)) != 0) die("clear_directory");
    if (removefile(path, NULL, REMOVEFILE_RECURSIVE) != 0 && errno != ENOENT) die(path);
}

static char extra_name[100], extra_text[2000]; /* one more file, executable */
static bool no_copies; /* as if copies of system tools did not work here */
static rlim_t file_limit; /* 0 for none */

static void prepare_directory(void) {
    clear_directory(run_dir);
    clear_directory(session_dir);
    if (mkdir(run_dir, 0755) != 0 || mkdir(session_dir, 0700) != 0) die("mkdir");
    char dir[PATH_MAX];
    snprintf(dir, sizeof dir, "%s/dir", run_dir);
    if (mkdir(dir, 0755) != 0) die(dir);
    write_file(run_dir, "input.txt", "some text\n", 0644);
    write_file(run_dir, "noshebang", "exit 3\n", 0755);
    write_file(dir, "inner.txt", "more\n", 0644);
    write_file(dir, "inner.sh", "#!/bin/sh\necho \"$0\" \"$1\"\nexit 8\n", 0755);
    if (extra_name[0]) write_file(run_dir, extra_name, extra_text, 0755);
    if (no_copies) write_file(session_dir, "copies", "", 0600);
}

/* ---- Running ---- */

static pid_t start(const char *const *argv, const char *out, const char *err) {
    pid_t pid = fork();
    if (pid < 0) die("fork");
    if (pid > 0) return pid;
    char path[PATH_MAX];
    setpgid(0, 0);
    if (chdir(run_dir) != 0) die(run_dir);
    int null = open("/dev/null", O_RDONLY);
    snprintf(path, sizeof path, "%s/%s", work, out);
    int o = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    snprintf(path, sizeof path, "%s/%s", work, err);
    int e = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (null < 0 || o < 0 || e < 0) die(path);
    dup2(null, 0);
    dup2(o, 1);
    dup2(e, 2);
    for (int fd = 3; fd < 20; fd++) close(fd);
    struct rlimit limit = {file_limit, file_limit};
    if (file_limit && setrlimit(RLIMIT_FSIZE, &limit) != 0) die("setrlimit");
    execvp(argv[0], (char *const *)(uintptr_t)argv);
    _exit(NOT_STARTED);
}

static int finish(pid_t pid) {
    int status;
    if (waitpid(pid, &status, 0) != pid) die("waitpid");
    return status;
}

static pid_t start_observed(const char *const *command) {
    const char *argv[128] = {observe, library_dir, session_dir, record_path};
    size_t n = 4;
    while (*command && n < 127) argv[n++] = *command++;
    argv[n] = NULL;
    return start(argv, "observed.out", "observed.err");
}

static rt_record record;

/* Process ids in order of appearance in the record. */
static uint64_t known[MAX_PROCESSES];
static int known_count;

static void read_record(void) {
    rt_error err;
    FILE *f = fopen(record_path, "rb");
    if (!f) die(record_path);
    rt_record_free(&record);
    known_count = 0;
    if (rt_record_read(f, &record, &err) != RT_OK) {
        fprintf(stderr, "record: %s\n", err.message);
        exit(1);
    }
    fclose(f);
    if (!record.complete) fail("the record is not complete");
}

static bool ignore_process_ids; /* in messages of shells */

/* And the spaces that fill them up to the same width. */
static void remove_numbers(char *text) {
    char *start = text, *to = text;
    for (; *text; text++) {
        if (*text >= '0' && *text <= '9') continue;
        if (*text != ' ' || to == start || to[-1] != ' ') *to++ = *text;
    }
    *to = '\0';
}

static void compare_files(const char *a, const char *b) {
    char *x = read_file(work, a), *y = read_file(work, b);
    if (ignore_process_ids) {
        remove_numbers(x);
        remove_numbers(y);
    }
    if (strcmp(x, y) != 0) fail("--- %s\n%s\n--- %s\n%s", a, x, b, y);
    free(x);
    free(y);
}

/* Either can be NULL. */
static bool is_same(const char *a, const char *b) {
    return a && b ? strcmp(a, b) == 0 : a == b;
}

/* The heart of it: nothing may change when we watch. */
static void run_both(const char *const *command) {
    prepare_directory();
    int plain = finish(start(command, "plain.out", "plain.err"));
    if (WIFEXITED(plain) && WEXITSTATUS(plain) == NOT_STARTED) skip("this cannot be run here");
    prepare_directory();
    int observed = finish(start_observed(command));
    if (observed != 0) {
        char *err = read_file(work, "observed.err");
        fail("observe failed with %x: %s", observed, err);
        exit(1);
    }
    read_record();
    compare_files("plain.out", "observed.out");
    compare_files("plain.err", "observed.err");
    int code = WIFEXITED(plain) ? WEXITSTATUS(plain) : 0;
    const char *signal_name = rt_signal_name(WIFSIGNALED(plain) ? WTERMSIG(plain) : 0);
    if (record.code != code || !is_same(record.signal, signal_name)) {
        fail("ended with %d, %s; without Runtell %d, %s", (int)record.code,
             record.signal ? record.signal : "no signal", code,
             signal_name ? signal_name : "no signal");
    }
}

#define RUN(...) run_both((const char *const[]){__VA_ARGS__, NULL})

/* ---- Events as text ---- */

enum { STARTS = 1, FILES = 2, GAPS = 4 };

/* False for files that are none of the test's business. */
static bool shorten(const char *path, char out[PATH_MAX]) {
    size_t r = strlen(run_dir), p = strlen(programs);
    if (strcmp(path, run_dir) == 0) {
        strcpy(out, ".");
    } else if (strncmp(path, run_dir, r) == 0 && path[r] == '/') {
        snprintf(out, PATH_MAX, "%s", path + r + 1);
    } else if (strncmp(path, programs, p) == 0 && path[p] == '/') {
        snprintf(out, PATH_MAX, "BIN/%s", path + p + 1);
    } else {
        snprintf(out, PATH_MAX, "%s", path);
        return false;
    }
    return true;
}

static int number_of(uint64_t pid) {
    for (int i = 0; i < known_count; i++) {
        if (known[i] == pid) return i + 1;
    }
    if (pid == 0 || known_count == MAX_PROCESSES) return 0;
    known[known_count++] = pid;
    return known_count;
}

static bool show_existed;

/* Returns false if the event is not wanted. */
static bool describe(const rt_event *e, unsigned what, char *out, size_t size) {
    char path[PATH_MAX], to[PATH_MAX] = "";
    int proc = number_of(e->proc);
    size_t n;
    *out = '\0';
    switch (e->type) {
    case RT_EVENT_PROCESS:
        shorten(e->u.process.path, path);
        n = (size_t)snprintf(out, size, "%d start %d %s |", proc, number_of(e->u.process.parent),
                             path);
        for (const char *const *a = e->u.process.argv; a && *a && n < size; a++) {
            shorten(*a, path);
            n += (size_t)snprintf(out + n, size - n, " %s", path);
        }
        if (e->u.process.script && n < size) {
            shorten(e->u.process.script, path);
            snprintf(out + n, size - n, " [%s]", path);
        }
        return what & STARTS;
    case RT_EVENT_EXIT:
        if (e->u.exit.signal) snprintf(out, size, "%d killed %s", proc, e->u.exit.signal);
        else snprintf(out, size, "%d exit %d", proc, (int)e->u.exit.code);
        return what & STARTS;
    case RT_EVENT_GAP:
        shorten(e->u.gap.what ? e->u.gap.what : "-", path);
        n = (size_t)snprintf(out, size, "%d gap %s ", proc, rt_gap_reason_name(e->u.gap.reason));
        for (unsigned bit = 1; bit <= RT_LOST_CHILDREN; bit <<= 1) {
            if (!(e->u.gap.lost & bit)) continue;
            n += (size_t)snprintf(out + n, size - n, "%s%s", out[n - 1] == ' ' ? "" : ",",
                                  rt_lost_name((rt_lost)bit));
        }
        snprintf(out + n, size - n, " %s", path);
        return what & GAPS;
    case RT_EVENT_FILE:
        if (!shorten(e->u.file.path, path)) return false;
        if (e->u.file.to) shorten(e->u.file.to, to);
        n = (size_t)snprintf(out, size, "%d %s %s %s%s%s", proc, rt_file_op_name(e->u.file.op),
                             rt_result_name(e->u.file.result), path, *to ? " -> " : "", to);
        if (show_existed && e->u.file.existed != RT_EXISTED_UNKNOWN && n < size) {
            bool old = e->u.file.existed == RT_EXISTED_YES;
            snprintf(out + n, size - n, old ? " (old)" : " (new)");
        }
        return what & FILES;
    default: snprintf(out, size, "unexpected type %d", e->type); return true;
    }
}

static char *all_events(unsigned what) {
    size_t size = 1 << 20, n = 0;
    char *text = calloc(1, size), line[2 * PATH_MAX];
    if (!text) die("calloc");
    for (size_t i = 0; i < record.count; i++) {
        if (!describe(&record.events[i], what, line, sizeof line)) continue;
        if (n + strlen(line) + 2 >= size) break;
        n += (size_t)snprintf(text + n, size - n, "%s\n", line);
    }
    return text;
}

static void expect(unsigned what, const char *want) {
    char *got = all_events(what);
    if (strcmp(got, want) != 0) fail("--- expected\n%s--- got\n%s", want, got);
    free(got);
}

static size_t count_events(const char *line) {
    char got[2 * PATH_MAX];
    size_t n = 0;
    for (size_t i = 0; i < record.count; i++) {
        describe(&record.events[i], 0, got, sizeof got);
        n += strcmp(got, line) == 0;
    }
    return n;
}

static void expect_count(size_t want, const char *line) {
    size_t n = count_events(line);
    if (n == want) return;
    char *starts = all_events(STARTS | GAPS);
    fail("%zu times instead of %zu: %s\n%s", n, want, line, starts);
    free(starts);
}

/* ---- Files ---- */

static void test_open(void) {
    RUN(actor, "open");
    expect(FILES | GAPS, "1 read ok input.txt\n"
                         "1 read missing missing.txt\n"
                         "1 read missing input.txt/below\n"
                         "1 write ok new.txt\n"
                         "1 write error new.txt\n"
                         "1 write ok new.txt\n"
                         "1 read ok new.txt\n"
                         "1 write ok new.txt\n"
                         "1 read denied new.txt\n"
                         "1 probe ok dir\n"
                         "1 read ok dir/inner.txt\n"
                         "1 write ok dir/made.txt\n"
                         "1 probe ok dir/made.txt\n"
                         "1 read ok input.txt\n"
                         "1 write ok new2.txt\n"
                         "1 write ok new2.txt\n"
                         "1 read ok new2.txt\n"
                         "1 read missing nodir/x\n"
                         "1 write ok new2.txt\n"
                         "1 read ok dir/inner.txt\n"
                         "1 read ok dir/../input.txt\n"
                         "1 read ok dir/inner.txt\n");
}

static void test_probe(void) {
    RUN(actor, "probe");
    expect(FILES, "1 probe ok input.txt\n"
                  "1 probe missing missing.txt\n"
                  "1 write ok link\n"
                  "1 probe ok link\n"
                  "1 probe ok input.txt\n"
                  "1 probe denied input.txt\n"
                  "1 probe ok dir\n"
                  "1 probe ok dir/inner.txt\n"
                  "1 probe missing dir/nothing\n"
                  "1 probe ok link\n"
                  "1 probe ok link\n");
}

static void test_list(void) {
    RUN(actor, "list");
    expect(FILES, "1 list ok dir\n"
                  "1 list missing nodir\n"
                  "1 list ok dir\n"
                  "1 probe ok dir\n"
                  "1 list ok dir\n");
}

static void test_change(void) {
    RUN(actor, "change");
    expect(FILES, "1 mkdir ok a\n"
                  "1 mkdir error a\n"
                  "1 mkdir missing no/dir\n"
                  "1 probe ok a\n"
                  "1 mkdir ok a/b\n"
                  "1 write ok x\n"
                  "1 write ok y\n"
                  "1 rename ok x -> a/x\n"
                  "1 rename missing missing -> z\n"
                  "1 rename ok a/x -> x2\n"
                  "1 write ok x2\n"
                  "1 write ok y\n"
                  "1 write ok hard\n"
                  "1 write ok soft\n"
                  "1 delete ok hard\n"
                  "1 delete missing missing\n"
                  "1 delete denied a\n"
                  "1 delete ok soft\n"
                  "1 delete ok a/b\n"
                  "1 delete ok a\n"
                  "1 mkdir ok c\n"
                  "1 delete ok c\n");
}

static void test_copy(void) {
    show_existed = true;
    RUN(actor, "copy");
    expect_count(1, "1 write ok clone.txt (new)");
    expect_count(1, "1 write missing clone2.txt");
    expect_count(1, "1 write missing nodir/clone3.txt");
    expect_count(1, "1 write ok copy.txt (new)");
    expect_count(1, "1 write ok copy2.txt (new)");
    /* How often depends on the version of copyfile. */
    if (!count_events("1 write ok copy.txt (old)")) fail("the second copy is missing");
    show_existed = false;
}

static void test_existed(void) {
    show_existed = true;
    RUN(actor, "existed");
    expect(FILES | GAPS, "1 write ok old (new)\n"
                         "1 probe ok dir\n"
                         "1 write ok input.txt (old)\n"
                         "1 write ok input.txt (old)\n"
                         "1 write ok new (new)\n"
                         "1 write ok excl (new)\n"
                         "1 write error old\n"
                         "1 write ok dir/inner.txt (old)\n"
                         "1 write ok dir/made (new)\n"
                         "1 write ok old (old)\n"
                         "1 write ok creat (new)\n"
                         "1 write ok link (new)\n"
                         "1 write ok link (new)\n"
                         "1 write ok link (old)\n"
                         "1 write error link\n"
                         "1 write ok hard (new)\n"
                         "1 write ok fifo (new)\n"
                         "1 write ok clone (new)\n"
                         "1 write ok old (old)\n"
                         "1 write ok old (old)\n"
                         "1 rename ok excl -> moved (new)\n"
                         "1 rename ok new -> moved (old)\n"
                         "1 write ok dangling (new)\n"
                         "1 rename ok moved -> dangling (old)\n"
                         "1 rename ok dangling -> dir/moved (new)\n"
                         "1 write ok old (old)\n"
                         "1 write ok clone (old)\n"
                         "1 rename ok old -> old2 (new)\n"
                         "1 rename error old2 -> clone\n"
                         "1 write ok old2 (old)\n"
                         "1 write ok old3 (new)\n"
                         "1 rename ok old3 -> old2 (old)\n"
                         "1 write ok fifo2 (new)\n"
                         "1 write ok fifo2 (old)\n");
    show_existed = false;
}

/* How often `op` on a path shows up. Making the file is a write as well. */
static void test_every_call(void) {
    static const char *const made_and_written[] = {
        "chmod",    "lchmod",  "fchmodat", "chown",     "lchown", "fchownat",    "chflags",
        "lchflags", "utimes",  "lutimes",  "utimensat", "utime",  "setattrlist"};
    static const char *const made_and_probed[] = {"statfs", "statvfs", "pathconf", "statx"};
    static const char *const written[] = {"creat", "mkfifo", "mknod"};
    char line[100];
    RUN(actor, "every-call");
    for (size_t i = 0; i < sizeof made_and_written / sizeof *made_and_written; i++) {
        snprintf(line, sizeof line, "1 write ok all/%s", made_and_written[i]);
        expect_count(2, line);
    }
    for (size_t i = 0; i < sizeof made_and_probed / sizeof *made_and_probed; i++) {
        snprintf(line, sizeof line, "1 write ok all/%s", made_and_probed[i]);
        expect_count(1, line);
        snprintf(line, sizeof line, "1 probe ok all/%s", made_and_probed[i]);
        expect_count(1, line);
    }
    for (size_t i = 0; i < sizeof written / sizeof *written; i++) {
        snprintf(line, sizeof line, "1 write ok all/%s", written[i]);
        expect_count(1, line);
    }
    /* Not every disk supports this one. */
    size_t protected = count_events("1 write ok all/protected");
    protected += count_events("1 write error all/protected");
    if (protected != 1) fail("open_dprotected_np was seen %zu times", protected);
    expect_count(3, "1 write ok all/setxattr"); /* made, set, removed */
    expect_count(2, "1 probe ok all/setxattr");
    expect_count(1, "1 probe ok all/setattrlist");
    expect_count(1, "1 mkdir ok all/mkdirx");
    expect_count(1, "1 mkdir ok all/mkpath");
    expect_count(1, "1 probe missing all/missing");
}

/* What the actor could call depends on the system, and on the one it was built for. */
static void test_newer_calls(void) {
    RUN(actor, "newer-calls");
    char *called = read_file(work, "plain.out");
    if (!*called) skip("this system has none of them");
    if (strstr(called, "addchdir")) {
        expect_count(1, "2 start 1 /bin/sh | /bin/sh ./inner.sh arg [dir/inner.sh]");
    }
    if (strstr(called, "fchflagsat")) expect_count(1, "1 write ok input.txt");
    free(called);
}

/* Around our functions, but not around libc. */
static void test_syscall(void) {
    RUN(actor, "syscall");
    expect(STARTS | FILES | GAPS, "1 start 0 BIN/actor | BIN/actor syscall\n"
                                  "1 mkdir ok a\n"
                                  "1 write ok a/x\n"
                                  "1 probe ok a\n"
                                  "1 read missing a/y\n"
                                  "1 rename ok a/x -> a/z\n"
                                  "1 rename ok a/z -> x\n"
                                  "1 write ok y\n"
                                  "1 write ok x\n"
                                  "1 write ok y\n"
                                  "1 probe ok x\n"
                                  "1 delete ok x\n"
                                  "1 probe ok dir\n"
                                  "1 list ok dir\n"
                                  "2 start 1 BIN/actor | actor touch one\n"
                                  "2 write ok one\n"
                                  "2 exit 0\n"
                                  "1 gap dropped files BIN/actor\n"
                                  "1 exit 9\n");
}

/* The system does not tell where a directory is if its path is longer than PATH_MAX. */
static void test_deep(void) {
    RUN(actor, "deep");
    expect(GAPS, "1 gap dropped files BIN/actor\n");
}

static void test_load(void) {
    char plugin[PATH_MAX];
    snprintf(plugin, sizeof plugin, "%s/plugin.so", programs);
    RUN(actor, "load", plugin);
    expect(FILES, "1 load ok BIN/plugin.so\n");
}

static void test_load_missing(void) {
    RUN(actor, "load-missing");
    expect(FILES | GAPS, "1 load missing nodir/x.so\n"
                         "1 load error input.txt\n"
                         "1 gap dropped files BIN/actor\n");
}

/* Every file is made and opened for reading. After that it is written once more, or twice. */
static void test_descriptors(void) {
    static const char *const names[] = {"fchmod",  "fchmodx",  "fchown",       "fchflags",
                                        "futimes", "futimens", "fsetattrlist", "acl"};
    char line[100];
    show_existed = true;
    RUN(actor, "descriptors");
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
        snprintf(line, sizeof line, "1 write ok fd/%s (new)", names[i]);
        expect_count(1, line);
        snprintf(line, sizeof line, "1 write ok fd/%s (old)", names[i]);
        expect_count(1, line);
    }
    expect_count(2, "1 write ok fd/xattr (old)");
    expect_count(1, "1 write error fd/xattr");
    expect_count(0, "1 write ok fd/written (old)");
    expect(GAPS, "");
    show_existed = false;
}

static void test_bind(void) {
    show_existed = true;
    RUN(actor, "bind");
    expect(FILES | GAPS, "1 write ok socket (new)\n"
                         "1 write error socket\n"
                         "1 write ok socke (new)\n");
    show_existed = false;
}

/* ---- Programs ---- */

static void test_spawn_open(void) {
    show_existed = true;
    RUN(actor, "spawn-open");
    expect(STARTS | FILES | GAPS,
           "1 start 0 BIN/actor | BIN/actor spawn-open\n"
           "2 start 1 /bin/sh | /bin/sh ./inner.sh x [dir/inner.sh]\n"
           "2 read ok input.txt\n"
           "2 write ok out (new)\n"
           "2 write ok dir/both (new)\n"
           "2 read ok dir/both\n"
           "2 read ok dir/inner.sh\n"
           "2 exit 8\n"
           "1 delete ok dir/both\n"
           "3 start 1 /bin/sh | /bin/sh ./inner.sh x [dir/inner.sh]\n"
           "3 read ok input.txt\n"
           "3 write ok out (old)\n"
           "3 write ok dir/both (new)\n"
           "3 read ok dir/both\n"
           "3 read ok dir/inner.sh\n"
           "3 exit 8\n"
           "1 read ok input.txt\n"
           "1 write ok out (old)\n"
           "1 write error dir/both\n"
           "1 read error dir/both\n"
           "1 delete ok dir/both\n"
           "1 read ok input.txt\n"
           "1 write ok out (old)\n"
           "1 write ok dir/both (new)\n"
           "1 read ok dir/both\n"
           "1 probe missing dir/nosuch\n"
           "1 read missing nodir/x\n"
           "4 start 1 BIN/actor | actor touch one\n"
           "4 write ok one (new)\n"
           "4 exit 0\n"
           "1 exit 0\n");
    show_existed = false;
}

static void test_spawn(void) {
    RUN(actor, "spawn");
    expect(STARTS | FILES | GAPS,
           "1 start 0 BIN/actor | BIN/actor spawn\n"
           "2 start 1 BIN/actor | actor touch one\n"
           "2 write ok one\n"
           "2 exit 0\n"
           "3 start 1 BIN/actor | actor exit 300\n"
           "3 exit 44\n"
           "4 start 1 BIN/actor | actor die\n"
           "4 killed SIGKILL\n"
           "5 start 1 BIN/actor | actor names\n"
           "5 exit 0\n"
           "1 probe missing nosuch\n"
           "1 probe denied input.txt\n"
           "6 start 1 /bin/sh | /bin/sh ./inner.sh arg [dir/inner.sh]\n"
           "6 read ok dir/inner.sh\n"
           "6 exit 8\n"
           "7 start 1 BIN/actor | actor touch one\n"
           "7 write ok one\n"
           "7 exit 0\n"
           "8 start 1 BIN/actor | actor touch one\n"
           "8 write ok one\n"
           "8 exit 0\n"
           "9 start 1 BIN/actor | actor touch one\n"
           "9 write ok one\n"
           "9 exit 0\n"
           "10 start 1 BIN/actor | actor touch one\n"
           "10 write ok one\n"
           "10 exit 0\n"
           "1 exit 0\n");
}

static void test_exec(void) {
    RUN(actor, "exec");
    expect(STARTS | FILES | GAPS,
           "1 start 0 BIN/actor | BIN/actor exec\n"
           "2 start 1 BIN/actor | actor touch one\n"
           "2 write ok one\n"
           "2 exit 0\n"
           "3 start 1 BIN/actor | actor touch two\n"
           "3 write ok two\n"
           "3 exit 0\n"
           "4 start 1 BIN/actor | BIN/actor exec\n"
           "4 write ok before\n"
           "4 start 1 BIN/actor | actor touch three\n"
           "4 write ok three\n"
           "4 exit 0\n"
           "5 start 1 BIN/actor | BIN/actor exec\n"
           "5 probe missing nosuch\n"
           "5 probe denied input.txt\n"
           "5 probe error noshebang\n"
           "5 exit 9\n"
           "6 start 1 BIN/actor | actor touch one\n"
           "6 write ok one\n"
           "6 exit 0\n"
           "7 start 1 BIN/actor | actor touch one\n"
           "7 write ok one\n"
           "7 exit 0\n"
           "1 exit 0\n");
}

static void test_fork(void) {
    RUN(actor, "fork");
    expect(STARTS | FILES | GAPS, "1 start 0 BIN/actor | BIN/actor fork\n"
                                  "2 start 1 BIN/actor | BIN/actor fork\n"
                                  "2 write ok child\n"
                                  "2 exit 4\n"
                                  "3 start 1 BIN/actor | BIN/actor fork\n"
                                  "3 exit 5\n"
                                  "1 write ok parent\n"
                                  "1 exit 6\n");
}

static void test_shell_functions(void) {
    RUN(actor, "shell");
    char want[4 * PATH_MAX];
    snprintf(want, sizeof want,
             "1 start 0 BIN/actor | BIN/actor shell\n"
             "2 start 1 /bin/sh | sh -c '%s' touch one; exit 3\n"
             "3 start 2 BIN/actor | BIN/actor touch one\n"
             "3 exit 0\n"
             "2 exit 3\n"
             "4 start 1 /bin/sh | sh -c '%s' touch two\n"
             "4 start 1 BIN/actor | BIN/actor touch two\n"
             "4 exit 0\n"
             "1 exit 0\n",
             actor, actor);
    expect(STARTS | GAPS, want);
}

static void test_failures(void) {
    const char *missing[] = {"no-such-program", NULL}, *text[] = {"./input.txt", NULL};
    prepare_directory();
    int status = finish(start_observed(missing));
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 127) fail("missing: %x", status);
    prepare_directory();
    status = finish(start_observed(text));
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 126) fail("not executable: %x", status);

    extra_name[0] = '\0';
    RUN("./noshebang");
    expect(STARTS | GAPS, "1 start 0 /bin/sh | sh ./noshebang [noshebang]\n"
                          "1 exit 3\n");
}

/* ---- Shells and env ---- */

static void script(const char *name, const char *text) {
    snprintf(extra_name, sizeof extra_name, "%s", name);
    snprintf(extra_text, sizeof extra_text, "%s", text);
}

static void test_sh(void) {
    RUN("/bin/sh", "-c", "$0 touch a && /bin/echo x > found; exit 5", actor);
    expect_count(1, "1 start 0 /bin/sh | "
                    "/bin/sh -c $0 touch a && /bin/echo x > found; exit 5 BIN/actor");
    expect_count(1, "2 start 1 BIN/actor | BIN/actor touch a");
    expect_count(1, "2 write ok a");
    /* System programs are reported too, although most of them cannot be observed. */
    expect_count(1, "3 start 1 /bin/echo | /bin/echo x");
    expect_count(1, "3 write ok found");
    expect(GAPS, "3 gap protected files,net,children /bin/echo\n");
    expect_count(1, "3 exit 0");
    expect_count(1, "1 exit 5");

    RUN("/bin/sh", "tool", "x"); /* does not exist */
    expect_count(1, "1 read missing tool");
    char text[PATH_MAX + 200];
    snprintf(text, sizeof text, "#!/bin/sh\n'%s' touch made\nexit 5\n", actor);
    script("tool", text);
    RUN("./tool", "a b", "c");
    expect(STARTS | GAPS, "1 start 0 /bin/sh | /bin/sh ./tool a b c [tool]\n"
                          "2 start 1 BIN/actor | BIN/actor touch made\n"
                          "2 exit 0\n"
                          "1 exit 5\n");
    expect_count(1, "1 read ok tool");

    script("tool", "#!./dir/inner.sh\necho deep\n");
    RUN("./tool");
    RUN("/usr/bin/env", "./tool");
    RUN(actor, "run", "./tool");

    script("tool", "#!/no/such/interpreter\n");
    const char *command[] = {"./tool", NULL};
    prepare_directory();
    int status = finish(start_observed(command));
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 126) fail("no interpreter: %x", status);
    extra_name[0] = '\0';
}

/* Where no copy can be made the shell runs all the same, and that is said. */
static void test_no_copies(void) {
    no_copies = true;
    RUN("/bin/sh", "-c", "$0 touch a; echo $SHLVL; exit 5", actor);
    expect(STARTS | GAPS, "1 start 0 /bin/sh | "
                          "/bin/sh -c $0 touch a; echo $SHLVL; exit 5 BIN/actor\n"
                          "1 gap protected files,net,children /bin/sh\n"
                          "1 exit 5\n");
    RUN("/bin/cat", "input.txt");
    expect(FILES | GAPS, "1 gap protected files,net,children /bin/cat\n");
    no_copies = false;
}

/* What scripts do most of the time. One line for each file tool that there is a copy of. */
static void test_file_tools(void) {
    show_existed = true;
    RUN("/bin/sh", "-c",
        "cat input.txt > made && cp made copied && mv copied moved && ln moved hard && "
        "ln -s moved soft && touch touched && chmod 600 touched && mkdir new && rmdir new && "
        "install -m 644 made installed && echo x | tee teed && ls dir && rm moved hard && "
        "t=$(mktemp ./tXXXXXX) && rm $t");
    expect(GAPS, "");
    expect_count(1, "2 read ok input.txt");
    expect_count(1, "3 read ok made");
    expect_count(1, "3 write ok copied (new)");
    expect_count(1, "4 rename ok copied -> moved (new)");
    expect_count(1, "5 write ok hard (new)");
    expect_count(1, "6 write ok soft (new)");
    expect_count(1, "7 write ok touched (new)");
    expect_count(1, "8 write ok touched (old)");
    expect_count(1, "9 mkdir ok new");
    expect_count(1, "10 delete ok new");
    if (!count_events("11 write ok installed (new)") && !count_events("11 write ok installed")) {
        /* Some versions make another file first and rename that. */
        char *files = all_events(FILES);
        if (!strstr(files, "-> installed")) fail("install is missing:\n%s", files);
        free(files);
    }
    expect_count(1, "14 list ok dir");
    expect_count(1, "15 delete ok moved");
    expect_count(1, "15 delete ok hard");
    char *files = all_events(FILES);
    if (!strstr(files, " write ok teed (new)")) fail("tee is missing:\n%s", files);
    if (!strstr(files, " write ok ./t") && !strstr(files, " write ok t")) {
        fail("mktemp is missing:\n%s", files);
    }
    free(files);
    show_existed = false;

    RUN("/bin/rm", "input.txt");
    expect_count(1, "1 start 0 /bin/rm | /bin/rm input.txt");
    expect_count(1, "1 delete ok input.txt");
    RUN("/bin/rm", "missing", "dir");
    if (record.code == 0) fail("rm should have failed");
}

/*
 * The copies must do the same as the originals, down to what is known about the files. The
 * program that looks at the result at the end is not one of them.
 */
static void test_file_tools_same(void) {
#define LOOK                                                                       \
    "; echo \"code $?\"; for f in $(/usr/bin/find . | /usr/bin/sort); do "          \
    "/usr/bin/stat -f '%N %Sp %Sf %z %b %l %SY' $f; /usr/bin/xattr $f 2>&1; done; " \
    "/usr/bin/chflags -R nouchg .; "                                               \
    "/usr/bin/find . -mindepth 1 ! -path './dir*' ! -name noshebang -delete; "     \
    "/usr/bin/printf 'some text\\n' > input.txt"
#define PREPARE                                                                    \
    "/usr/bin/xattr -w color red input.txt; /usr/bin/chflags hidden input.txt; "   \
    "/usr/bin/printf x > fixed; /usr/bin/chflags uchg fixed; "                     \
    "/usr/bin/truncate -s 1M sparse; umask 022; "
    RUN(actor, "each-text", "/bin/sh",
        PREPARE "cp input.txt new" LOOK,
        PREPARE "cp -p input.txt fixed new" LOOK,
        PREPARE "cp -p fixed new" LOOK,
        PREPARE "cp -X input.txt new" LOOK,
        PREPARE "cp -c input.txt new" LOOK,
        PREPARE "cp sparse new" LOOK,
        PREPARE "cp input.txt fixed" LOOK,
        PREPARE "cp missing new" LOOK,
        PREPARE "cp -a dir input.txt no; mkdir copy; cp -a dir input.txt copy" LOOK,
        PREPARE "mv input.txt new; mv fixed new2" LOOK,
        PREPARE "ln input.txt new; ln input.txt new; ln -sfv input.txt new" LOOK,
        PREPARE "rm -v sparse input.txt; rm fixed; rm missing; rm -rf fixed" LOOK,
        PREPARE "mkdir -m 700 a; mkdir a; mkdir -pv b/c; rmdir a b; rmdir -p b/c" LOOK,
        PREPARE "touch -t 202001020304 new; touch -r new input.txt; touch no/file" LOOK,
        PREPARE "chmod 600 input.txt; chmod 600 fixed; chmod nobody input.txt" LOOK,
        PREPARE "chmod +a 'everyone deny delete' sparse; ls -le sparse | cut -c1-11; "
                "rm sparse; chmod -N sparse" LOOK,
        PREPARE "install -m 600 input.txt new; install -d a/b; install -pS sparse new2" LOOK,
        PREPARE "echo x | tee new new2; echo y | tee -a new; echo z | tee fixed" LOOK,
        PREPARE "f=$(mktemp ./tXXX); test -f $f; echo $?; rm $f; mktemp no/fXXX 2>&1 | wc -l" LOOK,
        "cat input.txt - missing < dir/inner.sh; echo $?; cat -n input.txt; cat dir",
        "ls -A; ls missing; ls -d dir; echo $?; ls -1 | cat",
        "cat < input.txt >&-; echo $?",
        "cp; mv; ln; rm; mkdir; rmdir; touch; chmod; install; tee -x; mktemp -x; ls -%",
        "yes | rm -i input.txt; ls");
#undef LOOK
#undef PREPARE
}

/*
 * A shell must do exactly the same under observation. The program runs each text with
 * the shell, so that all of them need only one copy of it.
 */
static void test_same(const char *shell) {
    if (access(shell, X_OK) != 0) skip("this shell is not here");
    ignore_process_ids = true; /* "line 1: 123 Killed: 9" */
    RUN(actor, "each-text", shell,
        "echo $0 $1 $#; exit 7",
        "echo $0 $BASH $BASH_VERSION $ZSH_NAME $ZSH_EVAL_CONTEXT",
        "nosuch",
        "./input.txt",
        "if",
        "echo (",
        "echo $-; set -u; echo $MISSING; echo after",
        "readonly A=1; A=2; echo after",
        "echo $((1/0)); echo after",
        "echo a; (echo b; exit 3); echo $?",
        "for i in 1 2; do echo $i; done",
        "cat <<END\n$HOME\nEND",
        "echo '$DYLD' \"it's\"",
        "echo $_; /usr/bin/printenv _",
        "A=1 /usr/bin/printenv A",
        ">out /bin/echo x; /bin/cat out",
        "export -p",
        "export -p > saved.env; cat saved.env",
        "set | grep -e DYLD -e RUNTELL -e copies",
        "/usr/bin/env",
        "echo $SHLVL; /bin/sh -c 'echo $SHLVL'; /bin/sh -c /usr/bin/env",
        "echo \"$BASH_EXECUTION_STRING\"",
        "/bin/ps -o ucomm=,command= -p $$",
        "set -e -x; echo traced; false; echo no",
        "trap 'echo returned' RETURN; f() { :; }; f; echo after",
        "trap 'echo bye' EXIT; exit 4",
        "\"$ACTOR\" die; echo $?",
        "/bin/sleep 0.05 & jobs; wait",
        "type cat; command -v cat; umask",
        "exec 3>fd3; echo x >&3; exec 3>&-; cat fd3",
        "cd dir; pwd; echo *",
        "read x < input.txt; echo $x; cat <(echo sub)",
        "dir/inner.sh x; echo $?",
        "/bin/sh dir/inner.sh y",
        "./noshebang; echo $?",
        /* The kernel does not accept a script as the interpreter of a script. */
        "printf '#!./dir/inner.sh\\necho deep\\n' > two; chmod +x two; ./two; echo $?",
        "kill -9 $$",
        "true &\nwait $!; echo $?");
    ignore_process_ids = false;
}

static void test_sh_same(void) {
    test_same("/bin/sh");
}

static void test_bash_same(void) {
    test_same("/bin/bash");
}

/* Runs as it is where it takes part in the policy for scripts, see copy_make.c. */
static void test_zsh_same(void) {
    test_same("/bin/zsh");
}

static void test_dash_same(void) {
    test_same("/bin/dash");
}

static void test_ksh_same(void) {
    test_same("/bin/ksh");
}

static void test_scripts_same(void) {
    ignore_process_ids = true;
    RUN(actor, "each-script",
        "#!/bin/bash\nset -u\necho $MISSING\necho after\n",
        "#!/bin/zsh\nset -u\necho $MISSING\necho after\n",
        "#!/bin/sh\nreadonly A=1\nA=2\necho after\n",
        "#!/bin/sh\necho $((1/0))\necho after\n",
        "#!/bin/sh\necho \"{\"; return 3; echo after\n",
        "#!/bin/bash\necho 'echo appended' >> \"$0\"\necho end\n",
        "#!/bin/sh\nexport -p > saved.env\ncat saved.env\n",
        "#!/bin/bash\ndeclare -x\n",
        "#!/bin/bash\nset | grep -v PPID\n",
        "#!/bin/bash\nnosuch\nif\n",
        "#!/bin/bash\n\"$ACTOR\" die\necho $?\n",
        "#!/bin/bash\nset -x\necho a\n",
        "#!/bin/bash\nif (return 0 2>/dev/null); then echo sourced; fi\n",
        "#!/bin/bash\necho ${#BASH_SOURCE[@]} ${BASH_SOURCE[0]} $LINENO $BASH_SUBSHELL\n",
        "#!/bin/bash\n[[ $0 == \"$BASH_SOURCE\" ]] && echo main\n",
        "#!/bin/zsh\necho $0 $ZSH_EVAL_CONTEXT\nzmodload zsh/datetime && echo loaded\n",
        "#!/bin/sh\n[ \"$0\" = ./tool ] && echo main\necho \"$#|$*\"\n",
        "#!/bin/sh -e\n/bin/cat input.txt\nfalse\necho no\n",
        "#!/bin/dash\necho $0 $1\n",
        "#!/bin/ksh\necho $0 $1 ${.sh.version}\n",
        "#!/bin/csh\necho $0 $1 $shlvl\nsetenv\n",
        "#!/bin/tcsh -f\necho $0 $1 $tcsh\n",
        "#!/usr/bin/env bash\necho $0 $BASH $SHLVL\n",
        "#!/usr/bin/env -S A=1 bash -e\necho $A $-\n",
        "echo no interpreter $0 $1\n");
    ignore_process_ids = false;
}

static void test_startup_files(void) {
    static const char *const names[] = {".profile", ".bash_profile", ".bashrc", ".zshenv",
                                        ".zprofile", ".zshrc", ".zlogin", ".env", ".cshrc"};
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
        char text[100];
        snprintf(text, sizeof text, "echo this is %s\n", names[i]);
        write_file(home, names[i], text, 0644);
    }
    RUN("/bin/sh", "-c",
        "/bin/sh -l -c 'echo 1'; /bin/bash -l -c 'echo 2'; /bin/zsh -l -c 'echo 3'; "
        "ENV=$HOME/.env /bin/sh -i -c 'echo 4'; /bin/bash -i -c 'echo 5'; /bin/zsh -i -c 'echo 6'; "
        "/bin/csh -c 'echo 7'; ENV=$HOME/.env /bin/ksh -i -c 'echo 8'");
}

static void test_shell_options(void) {
    RUN("/bin/sh", "-c",
        "sh -e -c 'false; echo no'; sh -xc 'echo traced'; sh -c; echo $?; "
        "bash -eo pipefail -c 'false | true; echo no'; bash --norc -c 'echo x'; "
        "bash --posix -c 'echo $SHELLOPTS'; bash -n -c 'if'; echo 'echo $0 $1' | sh -s arg");
}

/*
 * A shell replaces itself with the last command. Whoever stops the shell then stops the
 * command, and nothing is left behind. `*` and `$()` need another shell in between.
 */
static void test_signal_to_shell(void) {
    RUN(actor, "stop-shell", "\"$ACTOR\" wait-for-signal");
    RUN(actor, "stop-shell", "\"$ACTOR\" wait-for-signal src/*.{css,ts}");
    RUN(actor, "stop-shell", "\"$ACTOR\" wait-for-signal $(echo x)");
    RUN(actor, "stop-shell", "\"$ACTOR\" wait-for-signal; echo after");
}

static void test_env(void) {
    char text[PATH_MAX + 200];
    RUN("/usr/bin/env", "A=1", actor, "touch", "x");
    expect(STARTS | FILES | GAPS, "1 start 0 /usr/bin/env | /usr/bin/env A=1 BIN/actor touch x\n"
                                  "1 gap protected files,net /usr/bin/env\n"
                                  "1 start 0 BIN/actor | BIN/actor touch x\n"
                                  "1 write ok x\n"
                                  "1 exit 0\n");
    RUN("/usr/bin/env", "-i", "A=1", actor, "names");
    expect_count(1, "1 start 0 BIN/actor | BIN/actor names");
    RUN("/usr/bin/env", "-u", "HOME", "A=1", actor, "names");
    expect_count(1, "1 start 0 BIN/actor | BIN/actor names");
    RUN("/usr/bin/env", "/bin/echo", "x");
    expect(STARTS | GAPS, "1 start 0 /usr/bin/env | /usr/bin/env /bin/echo x\n"
                          "1 start 0 /bin/echo | /bin/echo x\n"
                          "1 gap protected files,net,children /bin/echo\n"
                          "1 exit 0\n");
    RUN("/usr/bin/env", "sh", "-c", "exit 3");
    expect_count(1, "1 start 0 /bin/sh | sh -c exit 3");
    RUN("/usr/bin/env", "./noshebang");
    RUN("/usr/bin/env", "no-such-program");
    RUN("/usr/bin/env", "-i", "A=1");
    RUN("/usr/bin/env", "-S", "A=1 /bin/echo x", "y");
    RUN("/usr/bin/env", "--bad-option");

    RUN("/usr/bin/env", "dir/inner.sh", "x");
    expect(STARTS | GAPS, "1 start 0 /usr/bin/env | /usr/bin/env dir/inner.sh x\n"
                          "1 start 0 /bin/sh | /bin/sh dir/inner.sh x [dir/inner.sh]\n"
                          "1 exit 8\n");
    if (strpbrk(actor, " \t\"'\\$#")) return; /* cannot be written in a script */
    snprintf(text, sizeof text, "#!/usr/bin/env -S A=1 %s touch\n", actor);
    script("tool", text);
    RUN("./tool");
    expect(STARTS | FILES | GAPS,
           "1 start 0 /usr/bin/env | /usr/bin/env -S A=1 BIN/actor touch ./tool [tool]\n"
           "1 start 0 BIN/actor | BIN/actor touch ./tool\n"
           "1 write ok tool\n"
           "1 exit 0\n");
    /* A script like tsc, started by a shell: the most common case with npm. */
    RUN("/bin/sh", "-c", "./tool && echo done");
    expect_count(1, "2 start 1 /usr/bin/env | /usr/bin/env -S A=1 BIN/actor touch ./tool [tool]");
    expect_count(1, "2 start 1 BIN/actor | BIN/actor touch ./tool");
    /* The most common script of all, and one that is started by an env we cannot look into. */
    snprintf(text, sizeof text, "#!/usr/bin/env %s\n", actor);
    script("exit", text);
    RUN("./exit");
    expect(STARTS | GAPS, "1 start 0 /usr/bin/env | /usr/bin/env BIN/actor ./exit [exit]\n"
                          "1 gap protected files,net /usr/bin/env\n"
                          "1 start 0 BIN/actor | BIN/actor ./exit\n"
                          "1 exit 99\n");
    snprintf(text, sizeof text, "#!%s touch\n", actor);
    script("tool", text);
    RUN("/usr/bin/env", "./tool");
    expect(STARTS | GAPS, "1 start 0 /usr/bin/env | /usr/bin/env ./tool\n"
                          "1 gap protected files,net /usr/bin/env\n"
                          "1 start 0 BIN/actor | BIN/actor touch ./tool [tool]\n"
                          "1 exit 0\n");
    extra_name[0] = '\0';
}

/* ---- Programs that cannot be observed ---- */

/* `name` is a copy of the actor, signed in a special way. */
static void check_signed(const char *name, const char *gap) {
    char path[PATH_MAX], want[2 * PATH_MAX];
    snprintf(path, sizeof path, "%s/%s", programs, name);
    if (access(path, X_OK) != 0) {
        printf("%s was not built\n", name);
        return;
    }
    RUN(path, "touch", "x");
    if (gap) {
        snprintf(want, sizeof want,
                 "1 start 0 BIN/%s | BIN/%s touch x\n"
                 "1 gap %s BIN/%s\n"
                 "1 exit 0\n",
                 name, name, gap, name);
    } else {
        snprintf(want, sizeof want,
                 "1 start 0 BIN/%s | BIN/%s touch x\n"
                 "1 write ok x\n"
                 "1 exit 0\n",
                 name, name);
    }
    expect(STARTS | FILES | GAPS, want);
}

static void test_signed(void) {
    const char *all = "protected files,net,children";
    check_signed("actor", NULL);
    check_signed("actor-runtime", all);
    check_signed("actor-library-validation", all);
    check_signed("actor-restrict", all);
    check_signed("actor-setuid", all);
    check_signed("actor-entitled", NULL);
}

static void test_architectures(void) {
    static const char *const names[] = {"actor-x86_64", "actor-arm64e"};
    int tried = 0;
    for (size_t i = 0; i < 2; i++) {
        char path[PATH_MAX];
        snprintf(path, sizeof path, "%s/%s", programs, names[i]);
        if (access(path, X_OK) != 0) continue;
        prepare_directory();
        const char *command[] = {path, "exit", "0", NULL};
        if (finish(start(command, "plain.out", "plain.err")) != 0) {
            printf("%s does not run on this machine\n", names[i]);
            continue;
        }
        tried++;
        check_signed(names[i], NULL);
        RUN(path, "open");
        expect_count(1, "1 read missing nodir/x");
        expect_count(1, "1 write ok dir/made.txt");
        RUN(path, "list");
        expect_count(3, "1 list ok dir");
        RUN(path, "exec");
        expect_count(1, "4 write ok three");
    }
    if (!tried) skip("no other architectures here");
}

/* The library should have loaded, and nothing else says that it did not. */
static void test_never_ran(void) {
    RUN(actor, "never-ran");
    expect(STARTS | FILES | GAPS, "1 start 0 BIN/actor | BIN/actor never-ran\n"
                                  "2 start 1 BIN/actor | actor touch one\n"
                                  "2 gap inject files,net,children BIN/actor\n"
                                  "2 killed SIGKILL\n"
                                  "1 exit 0\n");
}

/* ---- Trouble ---- */

static void test_sandbox(void) {
    RUN(actor, "sandbox");
    expect(STARTS | GAPS, "1 start 0 BIN/actor | BIN/actor sandbox\n"
                          "2 start 1 BIN/actor | actor exit 5\n"
                          "2 gap inject files,net,children BIN/actor\n"
                          "2 exit 5\n"
                          "1 exit 0\n");
}

static void test_close_all(void) {
    RUN(actor, "close-all");
    expect_count(200, "1 write ok noise");
}

static void test_threads(void) {
    RUN(actor, "threads");
    for (int i = 0; i < 8; i++) {
        char line[100];
        snprintf(line, sizeof line, "1 probe missing thread-%d", i);
        expect_count(4000, line);
    }
    for (int i = 2; i < 7; i++) {
        char line[100];
        snprintf(line, sizeof line, "%d write ok forked", i);
        expect_count(1, line);
        snprintf(line, sizeof line, "%d exit 0", i);
        expect_count(1, line);
    }
    char *gaps = all_events(GAPS);
    if (*gaps) fail("unexpected gaps:\n%s", gaps);
    free(gaps);
}

/* Nobody can say what became of the calls in progress. The record has to admit that. */
static void test_end_busy(void) {
    RUN(actor, "end-busy", "exit");
    expect(STARTS | FILES | GAPS, "1 start 0 BIN/actor | BIN/actor end-busy exit\n"
                                  "1 write ok fifo\n"
                                  "1 gap dropped files BIN/actor\n"
                                  "1 gap dropped files BIN/actor\n"
                                  "1 write ok other\n"
                                  "1 exit 0\n");
    RUN(actor, "end-busy", "kill");
    expect_count(2, "1 gap dropped files BIN/actor");
    expect_count(1, "1 killed SIGKILL");
}

/* A child that was killed and that nobody has waited for. */
static void test_kill_unnoticed(void) {
    RUN(actor, "kill-unnoticed", "child");
    expect(STARTS | GAPS, "1 start 0 BIN/actor | BIN/actor kill-unnoticed child\n"
                          "2 start 1 BIN/actor | actor wait-for-signal\n"
                          "2 killed SIGKILL\n"
                          "1 exit 0\n");
    RUN(actor, "kill-unnoticed", "grandchild");
    expect(STARTS | GAPS, "1 start 0 BIN/actor | BIN/actor kill-unnoticed grandchild\n"
                          "2 start 1 BIN/actor | actor start-and-leave\n"
                          "3 start 2 BIN/actor | actor wait-for-signal\n"
                          "2 exit 0\n"
                          "3 killed SIGKILL\n"
                          "1 exit 0\n");
    /* Its parent was killed as well and could not tell. */
    RUN(actor, "kill-unnoticed", "both");
    expect(STARTS | GAPS, "1 start 0 BIN/actor | BIN/actor kill-unnoticed both\n"
                          "2 start 1 BIN/actor | actor start-and-stay\n"
                          "3 start 2 BIN/actor | actor wait-for-signal\n"
                          "3 gap dropped files,net,children BIN/actor\n"
                          "2 killed SIGKILL\n"
                          "1 exit 0\n");
}

static void test_no_descriptors(void) {
    RUN(actor, "no-descriptors");
    expect(GAPS, "1 gap dropped files,net,children BIN/actor\n");
}

/* The system ends a program that makes a file bigger than its limit. */
static void test_file_limit(void) {
    file_limit = 50 * 1024;
    RUN(actor, "exit", "4");
    expect(STARTS | GAPS, "1 start 0 BIN/actor | BIN/actor exit 4\n"
                          "1 exit 4\n"
                          "1 gap dropped files,net,children BIN/actor\n");
    RUN("/bin/sh", "-c", "exit 4");
    expect(STARTS | GAPS, "1 start 0 /bin/sh | /bin/sh -c exit 4\n"
                          "1 gap protected files,net,children /bin/sh\n"
                          "1 exit 4\n");
    file_limit = 0;

    /* The command sets a limit for what it starts. */
    RUN("/bin/sh", "-c",
        "ulimit -f 1; \"$ACTOR\" touch x; /bin/bash -c 'echo $?; exit 3'; echo $?");
    expect_count(1, "2 start 1 BIN/actor | BIN/actor touch x");
    expect_count(1, "2 gap dropped files,net,children BIN/actor");
    expect_count(1, "3 gap dropped files,net,children /bin/bash");
    expect_count(1, "3 exit 3");
}

/* Threads can have very small stacks, and the program needs some of that itself. */
static void test_small_stack(void) {
    static const char *const names[] = {"actor", "actor-x86_64", "actor-arm64e"};
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
        char path[PATH_MAX];
        snprintf(path, sizeof path, "%s/%s", programs, names[i]);
        const char *command[] = {path, "exit", "0", NULL};
        prepare_directory();
        if (access(path, X_OK) != 0) continue;
        if (finish(start(command, "plain.out", "plain.err")) != 0) continue;
        RUN(path, "small-stack");
        expect_count(1, "1 rename ok a/b -> a/c");
        expect_count(1, "2 start 1 /bin/sh | sh -c exit 3");
        expect_count(1, "3 start 1 /bin/sh | /bin/sh ./inner.sh x [dir/inner.sh]");
    }
}

static void wait_for_file(const char *name) {
    char path[PATH_MAX];
    snprintf(path, sizeof path, "%s/%s", run_dir, name);
    for (int i = 0; i < 5000 && access(path, F_OK) != 0; i++) usleep(1000);
}

/* Programs in the background go on after Runtell has cleaned up. */
static void test_outlive(void) {
    char insert[PATH_MAX + 100], session[PATH_MAX + 100];
    prepare_directory();
    snprintf(insert, sizeof insert, "%s/runtell-observe.dylib", library_dir);
    snprintf(session, sizeof session, "1:1:%s", session_dir);
    setenv("DYLD_INSERT_LIBRARIES", insert, 1);
    setenv("DYLD_RUNTELL", session, 1);
    const char *command[] = {actor, "outlive", NULL};
    pid_t pid = start(command, "observed.out", "observed.err");
    unsetenv("DYLD_INSERT_LIBRARIES");
    unsetenv("DYLD_RUNTELL");
    wait_for_file("ready");
    clear_directory(session_dir);
    write_file(run_dir, "go", "", 0644);
    int status = finish(pid);
    char *out = read_file(work, "observed.out");
    if (status != 0 || !strstr(out, "outlived")) fail("status %x, output: %s", status, out);
    if (strstr(out, "DYLD")) fail("variables of an ended run are still passed on: %s", out);
    free(out);
}

static void test_background(void) {
    prepare_directory();
    const char *command[] = {actor, "background", NULL};
    if (finish(start_observed(command)) != 0) fail("observe failed");
    read_record();
    expect(GAPS, "2 gap running files,net,children BIN/actor\n");

    /* Also if it could not be observed in the first place. */
    prepare_directory();
    const char *text[] = {"/bin/sh", "-c", "sleep 1 >/dev/null 2>&1 & exit 0", NULL};
    if (finish(start_observed(text)) != 0) fail("observe failed");
    read_record();
    expect_count(1, "2 start 1 /bin/sleep | sleep 1");
    expect_count(1, "2 gap running files,net,children /bin/sleep");
}

/* A shell in the background goes on when its file and the session are gone. */
static void test_background_shell(void) {
    prepare_directory();
    const char *command[] = {"/bin/sh", "-c",
                             "(exec >/dev/null 2>&1; while [ ! -e go ]; do sleep 0.05; done; "
                             "/bin/sh -c '/usr/bin/env > variables'; echo $? > done) & exit 0",
                             NULL};
    if (finish(start_observed(command)) != 0) fail("observe failed");
    clear_directory(session_dir);
    write_file(run_dir, "go", "", 0644);
    wait_for_file("done");
    usleep(50000);
    char *code = read_file(run_dir, "done"), *variables = read_file(run_dir, "variables");
    if (strcmp(code, "0\n") != 0) fail("the shell got into trouble: %s", code);
    if (strstr(variables, "DYLD") || !strstr(variables, "PATH=")) fail("got: %s", variables);
    free(code);
    free(variables);
}

/* For failures on machines that nobody can look at later. */
static void show_session(void) {
    char *out = read_file(work, "observed.out");
    fprintf(stderr, "--- output\n%s--- session\n", out);
    free(out);
    DIR *d = opendir(session_dir);
    if (!d) fprintf(stderr, "%s\n", strerror(errno));
    struct dirent *entry;
    while (d && (entry = readdir(d))) {
        struct stat st;
        uint32_t used = 0;
        if (fstatat(dirfd(d), entry->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
        int fd = openat(dirfd(d), entry->d_name, O_RDONLY);
        if (fd >= 0 && S_ISREG(st.st_mode)) pread(fd, &used, sizeof used, 0);
        if (fd >= 0) close(fd);
        fprintf(stderr, "%o %lld %u %s\n", st.st_mode, (long long)st.st_size, used,
                entry->d_name);
    }
    if (d) closedir(d);
}

/*
 * Runtell was killed. What it has started goes on, and nobody answers any more. The next
 * run of Runtell deletes the session.
 */
static void test_killed(void) {
    const char *command[] = {actor, "leftover", NULL};
    prepare_directory();
    pid_t pid = start_observed(command);
    wait_for_file("ready");
    kill(pid, SIGKILL);
    finish(pid);
    write_file(run_dir, "go-1", "", 0644);
    wait_for_file("done-1");
    clear_directory(session_dir);
    write_file(run_dir, "go-2", "", 0644);
    wait_for_file("done-2");
    for (int i = 1; i <= 2; i++) {
        char name[20];
        snprintf(name, sizeof name, "done-%d", i);
        char *text = read_file(run_dir, name);
        if (strcmp(text, "code 5, soon 1\n") != 0) fail("%s: %s", name, text);
        free(text);
    }
}

/* The same if Runtell is only stopped: nobody waits long, and only once for each shell. */
static void test_stopped(void) {
    const char *command[] = {actor, "leftover", NULL};
    prepare_directory();
    pid_t pid = start_observed(command);
    wait_for_file("ready");
    kill(pid, SIGSTOP);
    write_file(run_dir, "go-1", "", 0644);
    wait_for_file("done-1");
    char noted[PATH_MAX];
    snprintf(noted, sizeof noted, "%s/copies/bash.failed", session_dir);
    if (access(noted, F_OK) != 0) fail("the next shell will wait again");
    write_file(run_dir, "go-2", "", 0644);
    wait_for_file("done-2");
    kill(pid, SIGCONT);
    if (finish(pid) != 0) fail("observe failed");
    for (int i = 1; i <= 2; i++) {
        char name[20];
        snprintf(name, sizeof name, "done-%d", i);
        char *text = read_file(run_dir, name);
        if (strcmp(text, "code 5, soon 1\n") != 0) fail("%s: %s", name, text);
        free(text);
    }
    read_record();
    expect(GAPS, "2 gap protected files,net,children /bin/sh\n"
                 "3 gap protected files,net,children /bin/sh\n");
}

/* Once the command has started, nothing may keep Runtell from telling how it ended. */
static void test_wrecked_session(void) {
    prepare_directory();
    const char *command[] = {actor, "wreck", session_dir, NULL};
    if (finish(start_observed(command)) != 0) fail("observe failed");
    read_record();
    if (record.code != 7) fail("the command ended with 7, not %d", (int)record.code);
    expect(GAPS, "1 gap dropped files,net,env,children -\n");
    if (failures) show_session();
}

/* Every signal arrives once, whether it was sent to everybody or to Runtell alone. */
static void test_signals(void) {
    static const int numbers[] = {SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGUSR1, SIGUSR2};
    for (size_t i = 0; i < 2 * sizeof numbers / sizeof *numbers; i++) {
        int number = numbers[i / 2];
        bool group = i % 2;
        char text[24];
        snprintf(text, sizeof text, "%d", number);
        const char *command[] = {actor, "count-signal", text, NULL};
        prepare_directory();
        pid_t pid = start_observed(command);
        wait_for_file("ready");
        kill(group ? -pid : pid, number);
        if (finish(pid) != 0) fail("Runtell did not survive signal %d", number);
        read_record();
        if (record.code != 1) {
            fail("signal %d to %s arrived %d times", number, group ? "the group" : "Runtell",
                 (int)record.code);
        }
    }

    /* Without a handler it ends the command. */
    const char *command[] = {actor, "wait-for-signal", NULL};
    prepare_directory();
    pid_t pid = start_observed(command);
    wait_for_file("ready");
    kill(pid, SIGTERM);
    if (finish(pid) != 0) fail("Runtell did not survive SIGTERM");
    read_record();
    expect(STARTS, "1 start 0 BIN/actor | BIN/actor wait-for-signal\n1 killed SIGTERM\n");
}

/* Scripts look like this whether they are already running. pgrep leaves out its parents. */
static void test_alone(void) {
    RUN("/bin/sh", "-c", "/usr/bin/pgrep -f 'only-on[c]e'; echo $?", "only-once");
}

/* Ctrl+Z, then fg. */
static void test_stop(void) {
    char number[24];
    int status = 0;
    snprintf(number, sizeof number, "%d", SIGTERM);
    const char *command[] = {actor, "count-signal", number, NULL};
    prepare_directory();
    pid_t pid = start_observed(command);
    wait_for_file("ready");
    kill(-pid, SIGTSTP);
    if (waitpid(pid, &status, WUNTRACED) != pid || !WIFSTOPPED(status)) {
        fail("Runtell has not stopped: %x", status);
        return;
    }
    kill(-pid, SIGCONT);
    kill(-pid, SIGTERM);
    if (finish(pid) != 0) fail("Runtell has not finished");
    read_record();
    if (record.code != 1) fail("SIGTERM arrived %d times", (int)record.code);
}

/* A real Ctrl+C must reach the command once, not twice. */
static void test_terminal(void) {
    int master, status;
    prepare_directory();
    pid_t pid = forkpty(&master, NULL, NULL, NULL);
    if (pid < 0) skip("there are no pseudo-terminals here");
    if (pid == 0) {
        if (chdir(run_dir) != 0) _exit(1);
        execl(observe, observe, library_dir, session_dir, record_path, actor, "count-signal",
              "2", (char *)NULL);
        _exit(1);
    }
    wait_for_file("ready");
    if (write(master, "\003", 1) != 1) fail("cannot write to the terminal");
    /* The last process does not end before its output has been read. */
    char echoed[100];
    while (read(master, echoed, sizeof echoed) > 0) continue;
    status = finish(pid);
    close(master);
    if (status != 0) fail("Runtell did not survive Ctrl+C: %x", status);
    read_record();
    if (record.code != 1) fail("SIGINT arrived %d times", (int)record.code);
}

/* ---- Real programs ---- */

static bool installed(const char *name) {
    char command[200];
    snprintf(command, sizeof command, "command -v %s >/dev/null", name);
    return system(command) == 0;
}

/* The command must be visible or the record must admit that it is not. */
static void check_seen(const char *program) {
    char *gaps = all_events(GAPS);
    size_t files = 0;
    for (size_t i = 0; i < record.count; i++) files += record.events[i].type == RT_EVENT_FILE;
    printf("%s: %zu events, %zu about files\n%s", program, record.count, files, gaps);
    if (files < 10 && !*gaps) fail("%s: neither events nor a gap", program);
    free(gaps);
}

static void test_npm(void) {
    if (!installed("npm")) skip("npm is not installed");
    setenv("npm_config_update_notifier", "false", 1);
    script("package.json",
           "{\"name\":\"x\",\"version\":\"1.0.0\",\"scripts\":{"
           "\"build\":\"node -e \\\"require('fs').writeFileSync('made','')\\\" && exit 6\"}}");
    RUN("npm", "--version");
    check_seen("npm --version");
    RUN("npm", "run", "build");
    check_seen("npm run build");
    if (count_events("2 write ok made") + count_events("3 write ok made") != 1) {
        char *starts = all_events(STARTS | GAPS);
        fail("the script's file is missing:\n%s", starts);
        free(starts);
    }
    extra_name[0] = '\0';
}

static void test_git(void) {
    if (!installed("git")) skip("git is not installed");
    setenv("GIT_CONFIG_GLOBAL", "/dev/null", 1);
    RUN("git", "init", "-q", ".");
    check_seen("git init");
    RUN("git", "status");
    check_seen("git status");
}

static void test_python(void) {
    if (!installed("python3")) skip("python3 is not installed");
    RUN("python3", "-c", "import json, subprocess; print(open('input.txt').read()); "
                         "print(subprocess.run(['/bin/echo', 'x']).returncode)");
    check_seen("python3");
}

/* ---- */

static const struct {
    const char *name;
    void (*run)(void);
} tests[] = {
    {"open", test_open},
    {"probe", test_probe},
    {"list", test_list},
    {"change", test_change},
    {"copy", test_copy},
    {"existed", test_existed},
    {"every-call", test_every_call},
    {"newer-calls", test_newer_calls},
    {"syscall", test_syscall},
    {"deep", test_deep},
    {"load", test_load},
    {"load-missing", test_load_missing},
    {"descriptors", test_descriptors},
    {"bind", test_bind},
    {"spawn", test_spawn},
    {"spawn-open", test_spawn_open},
    {"exec", test_exec},
    {"fork", test_fork},
    {"shell-functions", test_shell_functions},
    {"failures", test_failures},
    {"sh", test_sh},
    {"no-copies", test_no_copies},
    {"file-tools", test_file_tools},
    {"file-tools-same", test_file_tools_same},
    {"sh-same", test_sh_same},
    {"bash-same", test_bash_same},
    {"zsh-same", test_zsh_same},
    {"dash-same", test_dash_same},
    {"ksh-same", test_ksh_same},
    {"scripts-same", test_scripts_same},
    {"startup-files", test_startup_files},
    {"shell-options", test_shell_options},
    {"signal-to-shell", test_signal_to_shell},
    {"env", test_env},
    {"signed", test_signed},
    {"architectures", test_architectures},
    {"never-ran", test_never_ran},
    {"sandbox", test_sandbox},
    {"close-all", test_close_all},
    {"threads", test_threads},
    {"end-busy", test_end_busy},
    {"kill-unnoticed", test_kill_unnoticed},
    {"no-descriptors", test_no_descriptors},
    {"file-limit", test_file_limit},
    {"small-stack", test_small_stack},
    {"outlive", test_outlive},
    {"background", test_background},
    {"background-shell", test_background_shell},
    {"wrecked-session", test_wrecked_session},
    {"killed", test_killed},
    {"stopped", test_stopped},
    {"signals", test_signals},
    {"alone", test_alone},
    {"stop", test_stop},
    {"terminal", test_terminal},
    {"npm", test_npm},
    {"git", test_git},
    {"python", test_python},
};

int main(int argc, char **argv) {
    static char real_programs[PATH_MAX];
    if (argc != 6) return 2;
    observe = argv[1];
    library_dir = argv[2];
    programs = realpath(argv[3], real_programs);
    if (!programs || (mkdir(argv[4], 0755) != 0 && errno != EEXIST)) die(argv[4]);
    char made[PATH_MAX];
    snprintf(made, sizeof made, "%s/%s.XXXXXX", argv[4], argv[5]);
    if (!mkdtemp(made) || !realpath(made, work)) die(made);
    snprintf(run_dir, sizeof run_dir, "%s/run", work);
    snprintf(session_dir, sizeof session_dir, "%s/session", work);
    snprintf(record_path, sizeof record_path, "%s/record", work);
    snprintf(actor, sizeof actor, "%s/actor", programs);

    /*
     * The tests compare what programs print, some of them their variables. Those of the
     * caller are nobody's business, and only the real programs need to be found.
     */
    static char path[4 * PATH_MAX];
    static char *clean[] = {NULL};
    snprintf(path, sizeof path, "%s", getenv("PATH") ? getenv("PATH") : "");
    snprintf(home, sizeof home, "%s/home", work);
    if (mkdir(home, 0755) != 0) die(home);
    environ = clean;
    bool real = strcmp(argv[5], "npm") == 0 || strcmp(argv[5], "git") == 0 ||
                strcmp(argv[5], "python") == 0;
    setenv("PATH", real && *path ? path : "/usr/bin:/bin:/usr/sbin:/sbin", 1);
    setenv("HOME", home, 1);
    setenv("ACTOR", actor, 1);

    for (size_t i = 0; i < sizeof tests / sizeof *tests; i++) {
        if (strcmp(tests[i].name, argv[5]) != 0) continue;
        tests[i].run();
        rt_record_free(&record);
        if (failures) return 1; /* the files stay for a look */
        clear_directory(work);
        return 0;
    }
    fprintf(stderr, "no test called %s\n", argv[5]);
    return 2;
}
