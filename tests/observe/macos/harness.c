#include "harness.h"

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

const char *observe, *library_dir, *programs;
char work[PATH_MAX], home[PATH_MAX], run_dir[PATH_MAX], session_dir[PATH_MAX];
char record_path[PATH_MAX], actor[PATH_MAX];
int failures;

void fail(const char *format, ...) {
    va_list args;
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    fputc('\n', stderr);
    failures++;
}

void die(const char *what) {
    perror(what);
    exit(1);
}

void skip(const char *why) {
    printf("skipped: %s\n", why);
    exit(SKIPPED);
}

/* ---- Files ---- */

void write_file(const char *directory, const char *name, const char *text, mode_t mode) {
    char path[PATH_MAX];
    snprintf(path, sizeof path, "%s/%s", directory, name);
    FILE *f = fopen(path, "w");
    if (!f || fputs(text, f) < 0 || fclose(f) != 0 || chmod(path, mode) != 0) die(path);
}

/* Up to a limit; the caller frees it. */
char *read_file(const char *directory, const char *name) {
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

void clear_directory(const char *path) {
    /* Everything this test makes is below its own directory. */
    if (strncmp(path, work, strlen(work)) != 0) die("clear_directory");
    if (removefile(path, NULL, REMOVEFILE_RECURSIVE) != 0 && errno != ENOENT) die(path);
}

char extra_name[100], extra_text[2000];
bool no_copies;
rlim_t file_limit;

void script(const char *name, const char *text) {
    snprintf(extra_name, sizeof extra_name, "%s", name);
    snprintf(extra_text, sizeof extra_text, "%s", text);
}

void prepare_directory(void) {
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

void wait_for_file(const char *name) {
    char path[PATH_MAX];
    snprintf(path, sizeof path, "%s/%s", run_dir, name);
    for (int i = 0; i < 5000 && access(path, F_OK) != 0; i++) usleep(1000);
}

static void set_paths(void) {
    snprintf(run_dir, sizeof run_dir, "%s/run", work);
    snprintf(session_dir, sizeof session_dir, "%s/session", work);
    snprintf(record_path, sizeof record_path, "%s/record", work);
}

static char all_work[PATH_MAX];

void use_work(const char *name) {
    snprintf(work, sizeof work, "%s/%s", all_work, name);
    if (mkdir(work, 0755) != 0 && errno != EEXIST) die(work);
    set_paths();
}

/* ---- Running ---- */

pid_t start(const char *const *argv, const char *out, const char *err) {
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

int finish(pid_t pid) {
    int status;
    if (waitpid(pid, &status, 0) != pid) die("waitpid");
    return status;
}

pid_t start_observed(const char *const *command) {
    const char *argv[128] = {observe, library_dir, session_dir, record_path};
    size_t n = 4;
    while (*command && n < 127) argv[n++] = *command++;
    argv[n] = NULL;
    return start(argv, "observed.out", "observed.err");
}

rt_record record;

/* Process ids in order of appearance in the record. */
static uint64_t known[MAX_PROCESSES];
static int known_count;

void read_record(void) {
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

bool ignore_process_ids;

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

void compare_outputs(void) {
    compare_files("plain.out", "observed.out");
    compare_files("plain.err", "observed.err");
}

static int plain; /* how the command ends without Runtell */

void run_plain(const char *const *command) {
    prepare_directory();
    plain = finish(start(command, "plain.out", "plain.err"));
    if (WIFEXITED(plain) && WEXITSTATUS(plain) == NOT_STARTED) skip("this cannot be run here");
}

void check_observed(int status) {
    if (status != 0) {
        char *err = read_file(work, "observed.err");
        fail("observe failed with %x: %s", status, err);
        exit(1);
    }
    read_record();
    compare_outputs();
    int code = WIFEXITED(plain) ? WEXITSTATUS(plain) : 0;
    const char *signal_name = rt_signal_name(WIFSIGNALED(plain) ? WTERMSIG(plain) : 0);
    if (record.code != code || !is_same(record.signal, signal_name)) {
        fail("ended with %d, %s; without Runtell %d, %s", (int)record.code,
             record.signal ? record.signal : "no signal", code,
             signal_name ? signal_name : "no signal");
    }
}

void run_observed(const char *const *command) {
    prepare_directory();
    check_observed(finish(start_observed(command)));
}

void run_both(const char *const *command) {
    run_plain(command);
    run_observed(command);
}

/* ---- Events as text ---- */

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

bool show_existed;

static void describe_net(const rt_event *e, int proc, char *out, size_t size) {
    char path[PATH_MAX] = "";
    size_t n = (size_t)snprintf(out, size, "%d %s %s", proc, rt_net_op_name(e->u.net.op),
                                rt_result_name(e->u.net.result));
    if (e->u.net.op != RT_NET_RESOLVE) {
        n += (size_t)snprintf(out + n, size - n, " %s", rt_net_proto_name(e->u.net.proto));
    }
    if (e->u.net.host) n += (size_t)snprintf(out + n, size - n, " %s", e->u.net.host);
    if (e->u.net.addr) {
        shorten(e->u.net.addr, path);
        n += (size_t)snprintf(out + n, size - n, " %s", path);
    }
    for (const char *const *a = e->u.net.addrs; a && *a && n < size; a++) {
        n += (size_t)snprintf(out + n, size - n, " %s", *a);
    }
    if (e->u.net.port >= 1024) snprintf(out + n, size - n, " PORT");
    else if (e->u.net.port) snprintf(out + n, size - n, " %d", e->u.net.port);
}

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
        for (unsigned bit = 1; bit <= RT_LOST_ARGUMENTS; bit <<= 1) {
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
    case RT_EVENT_NET: describe_net(e, proc, out, size); return what & NET;
    case RT_EVENT_ENV:
        n = (size_t)snprintf(out, size, "%d env %s", proc, e->u.env.name);
        snprintf(out + n, size - n, "%s%s%s", e->u.env.is_set ? "" : " missing",
                 e->u.env.value ? "=" : "", e->u.env.value ? e->u.env.value : "");
        return what & ENV;
    }
    return true;
}

char *all_events(unsigned what) {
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

void expect(unsigned what, const char *want) {
    char *got = all_events(what);
    if (strcmp(got, want) != 0) fail("--- expected\n%s--- got\n%s", want, got);
    free(got);
}

size_t count_events(const char *line) {
    char got[2 * PATH_MAX];
    size_t n = 0;
    for (size_t i = 0; i < record.count; i++) {
        describe(&record.events[i], 0, got, sizeof got);
        n += strcmp(got, line) == 0;
    }
    return n;
}

void expect_count(size_t want, const char *line) {
    size_t n = count_events(line);
    if (n == want) return;
    char *starts = all_events(STARTS | GAPS);
    fail("%zu times instead of %zu: %s\n%s", n, want, line, starts);
    free(starts);
}

bool installed(const char *name) {
    char command[200];
    snprintf(command, sizeof command, "command -v %s >/dev/null", name);
    return system(command) == 0;
}

/* ---- */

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
    strcpy(all_work, work);
    set_paths();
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
    static const char *const with_path[] = {"npm", "git", "python", "real-node", "real-python",
                                            "real-git"};
    bool real = false;
    for (size_t i = 0; i < sizeof with_path / sizeof *with_path; i++) {
        real |= strcmp(argv[5], with_path[i]) == 0;
    }
    setenv("PATH", real && *path ? path : "/usr/bin:/bin:/usr/sbin:/sbin", 1);
    setenv("HOME", home, 1);
    setenv("ACTOR", actor, 1);

    for (size_t i = 0; tests[i].name; i++) {
        if (strcmp(tests[i].name, argv[5]) != 0) continue;
        tests[i].run();
        rt_record_free(&record);
        if (failures) return 1; /* the files stay for a look */
        strcpy(work, all_work);
        clear_directory(work);
        return 0;
    }
    fprintf(stderr, "no test called %s\n", argv[5]);
    return 2;
}
