/* usage: test_segment <empty scratch directory> */
#include "segment.h"
#include "segment_layout.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

static int failures;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #condition);                \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static const char *dir;

static void path_of(char *out, size_t size, const char *name) {
    snprintf(out, size, "%s/%s", dir, name);
}

static void save(const char *name, const void *data, size_t size) {
    char path[1024];
    path_of(path, sizeof path, name);
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(data, 1, size, f) != size || fclose(f) != 0) {
        perror(path);
        exit(1);
    }
}

static void discard(const char *name) {
    char path[1024];
    path_of(path, sizeof path, name);
    remove(path);
}

/* What the sink saw, one short line per event. */
static char seen[4096];
static size_t event_count, gap_count;

static void remember(void *context, const rt_event *e) {
    char line[256] = "";
    (void)context;
    event_count++;
    if (e->type == RT_EVENT_GAP) gap_count++;
    if (e->type == RT_EVENT_PROCESS) {
        snprintf(line, sizeof line, "%d process %s %s;", (int)e->time_us, e->u.process.path,
                 e->u.process.argv ? e->u.process.argv[1] : "-");
    } else if (e->type == RT_EVENT_FILE) {
        static const char *const existed[] = {"", " new", " old"};
        snprintf(line, sizeof line, "%d %s %s%s;", (int)e->time_us, rt_file_op_name(e->u.file.op),
                 e->u.file.path, existed[e->u.file.existed]);
    } else if (e->type == RT_EVENT_NET) {
        snprintf(line, sizeof line, "%d net %s %d;", (int)e->time_us, e->u.net.host, e->u.net.port);
    } else if (e->type == RT_EVENT_ENV) {
        snprintf(line, sizeof line, "%d env %s %s;", (int)e->time_us, e->u.env.name,
                 e->u.env.value ? e->u.env.value : "-");
    } else if (e->type == RT_EVENT_EXIT) {
        snprintf(line, sizeof line, "%d exit %d;", (int)e->time_us, (int)e->u.exit.code);
    } else {
        snprintf(line, sizeof line, "%d gap %s;", (int)e->time_us,
                 rt_gap_reason_name(e->u.gap.reason));
    }
    if (strlen(seen) + strlen(line) < sizeof seen) strcat(seen, line);
}

static void replay(void) {
    rt_sink sink = {remember, NULL};
    rt_error err = {RT_OK, 0, ""};
    seen[0] = '\0';
    event_count = gap_count = 0;
    if (rt_segments_replay(dir, 1000, 7, sink, &err) != RT_OK) {
        fprintf(stderr, "replay: %s\n", err.message);
        failures++;
    }
}

static rt_event file_event(uint64_t time, const char *path) {
    rt_event e;
    memset(&e, 0, sizeof e);
    e.type = RT_EVENT_FILE;
    e.proc = 7;
    e.time_us = time;
    e.u.file.path = path;
    return e;
}

static void *new_segment(void) {
    void *s = calloc(1, RT_SEGMENT_SIZE);
    if (!s) abort();
    return s;
}

static void test_all_types(void) {
    const char *argv[] = {"sh", "-c", NULL};
    void *a = new_segment(), *b = new_segment();
    rt_event e;
    memset(&e, 0, sizeof e);
    e.proc = 7;
    e.time_us = 1000;
    e.type = RT_EVENT_PROCESS;
    e.u.process.path = "/bin/sh";
    e.u.process.argv = argv;
    CHECK(rt_segment_append(a, &e));
    e.time_us = 1900;
    e.type = RT_EVENT_EXIT;
    e.u.exit.code = -3;
    e.u.exit.signal = 0;
    CHECK(rt_segment_append(a, &e));

    memset(&e.u, 0, sizeof e.u);
    e.time_us = 1200;
    e.type = RT_EVENT_FILE;
    e.u.file.op = RT_FILE_WRITE;
    e.u.file.path = "/a";
    e.u.file.existed = RT_EXISTED_YES;
    CHECK(rt_segment_append(a, &e));
    e.u.file.path = "/b";
    e.u.file.existed = RT_EXISTED_NO;
    CHECK(rt_segment_append(a, &e));

    memset(&e.u, 0, sizeof e.u);
    e.time_us = 1500;
    e.type = RT_EVENT_NET;
    e.u.net.host = "example.org";
    e.u.net.port = 443;
    CHECK(rt_segment_append(b, &e));
    memset(&e.u, 0, sizeof e.u);
    e.type = RT_EVENT_ENV;
    e.u.env.name = "HOME";
    CHECK(rt_segment_append(b, &e));
    memset(&e.u, 0, sizeof e.u);
    e.time_us = 900; /* before the start: counts as 0 */
    e.type = RT_EVENT_GAP;
    e.u.gap.reason = RT_GAP_STATIC;
    e.u.gap.lost = RT_LOST_ENV;
    CHECK(rt_segment_append(b, &e));

    save("a.ev", a, RT_SEGMENT_SIZE);
    save("b.ev", b, RT_SEGMENT_SIZE);
    save("other.txt", "x", 1);
    replay();
    CHECK(strcmp(seen, "0 gap static;0 process /bin/sh -c;200 write /a old;200 write /b new;"
                       "500 net example.org 443;500 env HOME -;900 exit -3;") == 0);
    if (failures) fprintf(stderr, "seen: %s\n", seen);
    discard("a.ev");
    discard("b.ev");
    discard("other.txt");
    free(a);
    free(b);
}

/* The lists and what goes with them; what does not fit is left out, the least important first. */
static const rt_event *kept;
static char kept_text[512];

static void keep_last(void *context, const rt_event *e) {
    static rt_event copy;
    (void)context;
    copy = *e;
    kept = &copy;
    kept_text[0] = '\0';
    if (e->type == RT_EVENT_NET) {
        for (size_t i = 0; e->u.net.addrs && e->u.net.addrs[i]; i++) {
            strcat(strcat(kept_text, e->u.net.addrs[i]), ";");
        }
    } else if (e->type == RT_EVENT_PROCESS) {
        strcat(kept_text, e->u.process.argv ? "argv " : "- ");
        strcat(kept_text, e->u.process.script ? e->u.process.script : "-");
        for (size_t i = 0; e->u.process.env && e->u.process.env[i] && i < 3; i++) {
            strcat(strcat(kept_text, " "), e->u.process.env[i]);
        }
    } else if (e->type == RT_EVENT_EXIT) {
        strcat(kept_text, e->u.exit.signal ? e->u.exit.signal : "-");
    }
}

static const char *round_trip(const rt_event *e) {
    rt_sink sink = {keep_last, NULL};
    void *s = new_segment();
    kept = NULL;
    CHECK(rt_segment_append(s, e));
    save("one.ev", s, RT_SEGMENT_SIZE);
    CHECK(rt_segments_replay(dir, 1000, 7, sink, NULL) == RT_OK);
    discard("one.ev");
    free(s);
    return kept ? kept_text : "nothing";
}

static void test_lists(void) {
    static const char *const addresses[] = {"10.0.0.1", "::1", NULL};
    static const char *const argv[] = {"sh", NULL};
    static const char *const env[] = {"A", "CI=1", NULL};
    char *huge = malloc(RT_SEGMENT_SIZE + 1);
    if (!huge) abort();
    memset(huge, 'x', RT_SEGMENT_SIZE);
    huge[RT_SEGMENT_SIZE] = '\0';
    const char *const long_list[] = {huge, NULL};
    rt_event e = file_event(2000, "/x");

    e.type = RT_EVENT_NET;
    memset(&e.u, 0, sizeof e.u);
    e.u.net.op = RT_NET_RESOLVE;
    e.u.net.host = "a.example";
    e.u.net.addrs = addresses;
    CHECK(strcmp(round_trip(&e), "10.0.0.1;::1;") == 0);
    e.u.net.result = RT_RESULT_UNREACHABLE;
    e.u.net.addrs = NULL;
    CHECK(strcmp(round_trip(&e), "") == 0 && kept->u.net.result == RT_RESULT_UNREACHABLE);

    e.type = RT_EVENT_EXIT;
    memset(&e.u, 0, sizeof e.u);
    CHECK(strcmp(round_trip(&e), "-") == 0);
    e.u.exit.signal = "SIGKILL";
    CHECK(strcmp(round_trip(&e), "SIGKILL") == 0);

    e.type = RT_EVENT_PROCESS;
    memset(&e.u, 0, sizeof e.u);
    e.u.process.path = "/bin/sh";
    e.u.process.argv = argv;
    CHECK(strcmp(round_trip(&e), "argv -") == 0 && !kept->u.process.same_env);
    e.u.process.same_env = true;
    CHECK(strcmp(round_trip(&e), "argv -") == 0 && kept->u.process.same_env);
    e.u.process.same_env = false;
    e.u.process.script = "/run.sh";
    e.u.process.env = env;
    CHECK(strcmp(round_trip(&e), "argv /run.sh A CI=1") == 0);
    e.u.process.argv = long_list;
    CHECK(strcmp(round_trip(&e), "- /run.sh A CI=1") == 0);
    e.u.process.env = long_list;
    CHECK(strcmp(round_trip(&e), "- /run.sh") == 0);
    free(huge);
}

/* Interleave segments at every byte of the timestamp, with two events at each time. */
enum { SEGMENTS = 65 }; /* enough events to grow the array while reading */

static uint64_t stamp(size_t n) {
    if (!n) return 0;
    return n == 8 ? UINT64_MAX : UINT64_C(1) << (8 * (n - 1));
}

static void check_order(void *context, const rt_event *e) {
    size_t *count = context;
    size_t group = *count / (2 * SEGMENTS);
    CHECK(e->type == RT_EVENT_FILE);
    CHECK(group <= 8 && e->time_us == stamp(group));
    CHECK(e->proc == 1 + *count % 2);
    (*count)++;
}

static void test_many_segments(void) {
    char name[32];
    void *s = new_segment();
    for (int i = 8; i >= 0; i--) {
        rt_event e = file_event(stamp((size_t)i), "/file");
        for (e.proc = 1; e.proc <= 2; e.proc++) CHECK(rt_segment_append(s, &e));
    }
    uint32_t used;
    memcpy(&used, s, sizeof used);
    for (int i = 0; i < SEGMENTS; i++) {
        snprintf(name, sizeof name, "many-%d.ev", i);
        save(name, s, used);
    }
    size_t count = 0;
    rt_sink sink = {check_order, &count};
    CHECK(rt_segments_replay(dir, 0, 7, sink, NULL) == RT_OK);
    CHECK(count == 9 * 2 * SEGMENTS);
    for (int i = 0; i < SEGMENTS; i++) {
        snprintf(name, sizeof name, "many-%d.ev", i);
        discard(name);
    }
    free(s);
}

static void test_full(void) {
    void *s = new_segment();
    rt_event e = file_event(1000, "/some/file");
    size_t n = 0;
    while (rt_segment_append(s, &e)) n++;
    CHECK(n > 10000);
    CHECK(!rt_segment_append(s, &e));
    save("full.ev", s, RT_SEGMENT_SIZE);
    replay();
    CHECK(event_count == n && gap_count == 0);
    discard("full.ev");

    /* Huge arguments are left out, the process itself is still reported. */
    char *huge = malloc(RT_SEGMENT_SIZE + 1);
    if (!huge) abort();
    memset(huge, 'x', RT_SEGMENT_SIZE);
    huge[RT_SEGMENT_SIZE] = '\0';
    const char *argv[] = {"sh", huge, NULL};
    memset(s, 0, RT_SEGMENT_SIZE);
    memset(&e, 0, sizeof e);
    e.type = RT_EVENT_PROCESS;
    e.proc = 7;
    e.time_us = 1000;
    e.u.process.path = "/bin/sh";
    e.u.process.argv = argv;
    CHECK(rt_segment_append(s, &e));
    save("huge.ev", s, RT_SEGMENT_SIZE);
    replay();
    CHECK(strcmp(seen, "0 process /bin/sh -;") == 0);
    discard("huge.ev");
    free(huge);
    free(s);
}

/* An event that only counts while it is switched on. */
static void test_reserved(void) {
    void *s = new_segment();
    rt_event e = file_event(1001, "/one"), gap;
    memset(&gap, 0, sizeof gap);
    gap.type = RT_EVENT_GAP;
    gap.proc = 7;
    gap.u.gap.reason = RT_GAP_DROPPED;
    gap.u.gap.lost = RT_LOST_FILES;
    gap.u.gap.what = "/bin/program";
    void *place = rt_segment_reserve(s, &gap);
    CHECK(place && rt_segment_append(s, &e));
    save("r.ev", s, RT_SEGMENT_SIZE);
    replay();
    CHECK(strcmp(seen, "1 read /one;") == 0);
    for (uint64_t time = 1002; time < 1004; time++) {
        rt_segment_switch_on(place, time);
        save("r.ev", s, RT_SEGMENT_SIZE);
        replay();
        CHECK(strcmp(seen, time == 1002 ? "1 read /one;2 gap dropped;"
                                        : "1 read /one;3 gap dropped;") == 0);
        rt_segment_switch_off(place);
    }
    save("r.ev", s, RT_SEGMENT_SIZE);
    replay();
    CHECK(strcmp(seen, "1 read /one;") == 0);
    while (rt_segment_append(s, &e)) continue;
    CHECK(!rt_segment_reserve(s, &gap));
    discard("r.ev");
    free(s);
}

static void test_damage(void) {
    void *s = new_segment();
    rt_event one = file_event(1001, "/one"), two = file_event(1002, "/two");
    CHECK(rt_segment_append(s, &one));
    uint32_t second;
    memcpy(&second, s, sizeof second);
    CHECK(rt_segment_append(s, &two));

    /* A record that was reserved but never finished. */
    uint32_t zero = 0, ready = RT_RECORD_READY;
    memcpy((char *)s + RT_SEGMENT_HEADER + 4, &zero, 4);
    save("d.ev", s, RT_SEGMENT_SIZE);
    replay();
    CHECK(strcmp(seen, "2 read /two;2 gap dropped;") == 0);
    memcpy((char *)s + RT_SEGMENT_HEADER + 4, &ready, 4);

    /* A record whose size was never written. */
    memcpy((char *)s + second, &zero, 4);
    save("d.ev", s, RT_SEGMENT_SIZE);
    replay();
    CHECK(strcmp(seen, "1 read /one;1 gap dropped;") == 0);

    /* Random garbage must not crash the reader. */
    unsigned long long seed = 20261225;
    char *copy = malloc(4096);
    if (!copy) abort();
    for (int round = 0; round < 1500; round++) {
        memcpy(copy, s, 4096);
        for (int i = 0; i < 1 + round % 5; i++) {
            seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
            copy[(size_t)(seed >> 33) % 160] = (char)(seed >> 20);
        }
        save("d.ev", copy, 4096);
        rt_sink sink = {remember, NULL};
        rt_segments_replay(dir, 1000, 7, sink, NULL);
        seen[0] = '\0';
    }
    free(copy);
    discard("d.ev");
    free(s);
}

#ifndef _WIN32
#define PER_WRITER 2000

static void *write_many(void *segment) {
    rt_event e = file_event(1000, "/shared");
    for (int i = 0; i < PER_WRITER; i++) {
        if (!rt_segment_append(segment, &e)) return segment;
    }
    return NULL;
}

/* What is not an ordinary file is not opened, and the others are still read. */
static void test_not_a_file(void) {
    char path[1024], target[1024];
    void *s = new_segment();
    rt_event e = file_event(1001, "/one");
    CHECK(rt_segment_append(s, &e));
    save("a.ev", s, RT_SEGMENT_SIZE);
    save("other", s, RT_SEGMENT_SIZE);
    path_of(path, sizeof path, "1.ev");
    CHECK(mkfifo(path, 0600) == 0);
    alarm(10); /* it would wait for ever */
    replay();
    alarm(0);
    CHECK(strcmp(seen, "1 read /one;1 gap dropped;") == 0);
    discard("1.ev");
    path_of(target, sizeof target, "other");
    CHECK(symlink(target, path) == 0);
    replay();
    CHECK(strcmp(seen, "1 read /one;1 gap dropped;") == 0);
    discard("1.ev");
    discard("other");
    discard("a.ev");
    free(s);
}

/* Threads of two processes append to one segment; one process is then killed. */
static void test_shared(void) {
    char path[1024];
    pthread_t threads[4];
    path_of(path, sizeof path, "shared.ev");
    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600);
    CHECK(fd >= 0 && ftruncate(fd, RT_SEGMENT_SIZE) == 0);
    void *s = mmap(NULL, RT_SEGMENT_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    CHECK(s != MAP_FAILED);
    close(fd);

    pid_t child = fork();
    for (int i = 0; i < 4; i++) pthread_create(&threads[i], NULL, write_many, s);
    for (int i = 0; i < 4; i++) {
        void *full;
        pthread_join(threads[i], &full);
        if (full) failures++;
    }
    if (child == 0) {
        if (failures) _exit(1);
        kill(getpid(), SIGKILL);
    }
    int status;
    CHECK(waitpid(child, &status, 0) == child && WIFSIGNALED(status));
    munmap(s, RT_SEGMENT_SIZE);
    replay();
    CHECK(event_count == 8 * PER_WRITER && gap_count == 0);
    discard("shared.ev");
}
#endif

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: test_segment <empty scratch directory>\n");
        return 2;
    }
    dir = argv[1];
    discard("1.ev"); /* a run that waited for ever has left it */
    test_all_types();
    test_lists();
    test_many_segments();
    test_full();
    test_reserved();
    test_damage();
#ifndef _WIN32
    test_shared();
    test_not_a_file();
#endif
    if (failures) fprintf(stderr, "%d checks failed\n", failures);
    return failures ? 1 : 0;
}
