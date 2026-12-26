/* From the raw events of an observer to a record. */
#include "check.h"
#include "clean.h"

#include <time.h>

static const char *const no_argv[] = {"x", NULL};

static rt_event event(rt_event_type type, uint64_t proc) {
    rt_event e;
    memset(&e, 0, sizeof e);
    e.type = type;
    e.proc = proc;
    return e;
}

static void send(rt_cleaner *c, const rt_event *e) {
    rt_sink sink = rt_cleaner_sink(c);
    sink.event(sink.context, e);
}

static void start(rt_cleaner *c, uint64_t proc, uint64_t parent, const char *path,
                  const char *const *argv) {
    rt_event e = event(RT_EVENT_PROCESS, proc);
    e.u.process.parent = parent;
    e.u.process.path = path;
    e.u.process.argv = argv;
    send(c, &e);
}

static void stop(rt_cleaner *c, uint64_t proc) {
    rt_event e = event(RT_EVENT_EXIT, proc);
    send(c, &e);
}

static void file(rt_cleaner *c, uint64_t proc, rt_file_op op, const char *path, const char *to) {
    /* Strings are valid only during the call. */
    char path_copy[256], to_copy[256];
    rt_event e = event(RT_EVENT_FILE, proc);
    snprintf(path_copy, sizeof path_copy, "%s", path);
    snprintf(to_copy, sizeof to_copy, "%s", to ? to : "");
    e.u.file.op = op;
    e.u.file.path = path_copy;
    e.u.file.to = to ? to_copy : NULL;
    send(c, &e);
    memset(path_copy, '#', sizeof path_copy - 1);
    memset(to_copy, '#', sizeof to_copy - 1);
}

static void begin(rt_cleaner *c, rt_record *r, rt_paths *paths, const char *const *argv) {
    rt_header header = {0, "1.2.3", "linux", "arm64", "now", "/home/me/app", argv};
    memset(paths, 0, sizeof *paths);
    rt_paths_add(paths, RT_PLACE_HOME, "/home/me");
    rt_paths_add(paths, RT_PLACE_PROJECT, "/home/me/app");
    rt_paths_add(paths, RT_PLACE_TMP, "/tmp");
    CHECK(rt_cleaner_begin(c, r, &header, paths, "/tmp/runtell-1", "/opt/runtell/lib/runtell",
                           NULL) == RT_OK);
}

static void end(rt_cleaner *c, rt_paths *paths, int64_t code, int signal) {
    rt_run_result result = {code, signal};
    CHECK(rt_cleaner_end(c, &result, NULL) == RT_OK);
    rt_paths_free(paths);
}

static void test_numbers(void) {
    static const struct {
        uint64_t proc, parent;
    } expected[] = {
        {1, 0}, /* 500 starts */
        {2, 1}, /* 700 starts */
        {2, 1}, /* 700 becomes another program */
        {2, 0}, /* 700 exits */
        {2, 0}, /* an event of 700 that came late */
        {3, 1}, /* a new process got the id 700 */
        {5, 4}, /* 900 starts, its parent 800 was never seen */
        {4, 0}, /* 800 reads a file */
        {4, 1}, /* and now we see it start */
        {1, 0}, /* 500 exits */
    };
    rt_cleaner c;
    rt_record r;
    rt_paths paths;
    begin(&c, &r, &paths, no_argv);
    start(&c, 500, 0, "/bin/a", NULL);
    start(&c, 700, 500, "/bin/sh", NULL);
    start(&c, 700, 500, "/bin/b", NULL);
    stop(&c, 700);
    file(&c, 700, RT_FILE_READ, "/x", NULL);
    start(&c, 700, 500, "/bin/c", NULL);
    start(&c, 900, 800, "/bin/d", NULL);
    file(&c, 800, RT_FILE_READ, "/x", NULL);
    start(&c, 800, 500, "/bin/e", NULL);
    stop(&c, 500);
    end(&c, &paths, 3, 0);
    CHECK(r.count == sizeof expected / sizeof *expected);
    for (size_t i = 0; i < r.count && i < sizeof expected / sizeof *expected; i++) {
        bool starts = r.events[i].type == RT_EVENT_PROCESS;
        if (r.events[i].proc == expected[i].proc &&
            (!starts || r.events[i].u.process.parent == expected[i].parent)) {
            continue;
        }
        fprintf(stderr, "event %zu has the wrong process: %d\n", i, (int)r.events[i].proc);
        failures++;
    }
    CHECK(r.complete && r.code == 3 && r.signal == 0);
    rt_record_free(&r);
}

static void test_many_processes(void) {
    rt_cleaner c;
    rt_record r;
    rt_paths paths;
    begin(&c, &r, &paths, no_argv);
    for (uint64_t i = 0; i < 5000; i++) start(&c, (i + 1) << 32, i << 32, "/bin/a", NULL);
    end(&c, &paths, 0, 0);
    CHECK(r.count == 5000);
    for (size_t i = 0; i < r.count; i++) {
        CHECK(r.events[i].proc == i + 1 && r.events[i].u.process.parent == i);
    }
    rt_record_free(&r);
}

/* These numbers all had the same place in the table when its hash was a fixed one. */
static void test_chosen_numbers(void) {
    rt_map map = {NULL, 0, 0};
    clock_t begin = clock();
    for (uint64_t i = 1; i <= 200000; i++) {
        uint64_t key = (i << 44) * 0xF1DE83E19937733Du;
        CHECK(rt_map_add(&map, key ^ key >> 32, (size_t)i) != NULL);
    }
    CHECK(map.count == 200000);
    CHECK(clock() - begin < 5 * CLOCKS_PER_SEC); /* it was a minute */
    rt_map_free(&map);
}

static void test_contents(void) {
    static const char *const argv[] = {"curl", "--token", "abc", "-o/home/me/app/x", NULL};
    rt_cleaner c;
    rt_record r;
    rt_paths paths;
    begin(&c, &r, &paths, argv);
    start(&c, 9, 0, "/home/me/bin/curl", argv);
    file(&c, 9, RT_FILE_RENAME, "/home/me/app/a", "/home/me/b");
    rt_event e = event(RT_EVENT_ENV, 9);
    e.u.env.name = "TOKEN";
    e.u.env.is_set = true;
    e.u.env.value = "must not get into the record";
    send(&c, &e);
    e = event(RT_EVENT_NET, 9);
    e.u.net.proto = RT_PROTO_UNIX;
    e.u.net.addr = "/tmp/x.sock";
    send(&c, &e);
    e = event(RT_EVENT_NET, 9);
    e.u.net.host = "example.com";
    e.u.net.addr = "10.0.0.1";
    e.u.net.port = 80;
    send(&c, &e);
    e = event(RT_EVENT_GAP, 9);
    e.u.gap.reason = RT_GAP_STATIC;
    e.u.gap.lost = RT_LOST_FILES;
    e.u.gap.what = "/home/me/bin/go";
    send(&c, &e);
    end(&c, &paths, 0, 15);

    CHECK_TEXT(r.header.cwd, "$PROJECT");
    CHECK_TEXT(r.header.argv[2], "***");
    CHECK_TEXT(r.header.argv[3], "-o$PROJECT/x");
    CHECK(r.header.argv[4] == NULL);
    CHECK(r.count == 6 && r.signal == 15);
    if (r.count == 6) {
        CHECK_TEXT(r.events[0].u.process.path, "~/bin/curl");
        CHECK_TEXT(r.events[0].u.process.argv[2], "***");
        CHECK_TEXT(r.events[1].u.file.path, "$PROJECT/a");
        CHECK_TEXT(r.events[1].u.file.to, "~/b");
        CHECK(r.events[2].u.env.value == NULL && r.events[2].u.env.is_set);
        CHECK_TEXT(r.events[3].u.net.addr, "$TMP/x.sock");
        CHECK_TEXT(r.events[4].u.net.addr, "10.0.0.1");
        CHECK(r.events[4].u.net.port == 80);
        CHECK_TEXT(r.events[5].u.gap.what, "~/bin/go");
    }
    rt_record_free(&r);
}

/* Runtell's own files are not what the command did. */
static void test_own_files(void) {
    rt_cleaner c;
    rt_record r;
    rt_paths paths;
    begin(&c, &r, &paths, no_argv);
    file(&c, 9, RT_FILE_WRITE, "/tmp/runtell-1/a.ev", NULL);
    file(&c, 9, RT_FILE_LOAD, "/opt/runtell/lib/runtell/libruntell.so", NULL);
    CHECK(r.count == 0);
    file(&c, 9, RT_FILE_WRITE, "/tmp/runtell-10/a.ev", NULL);
    file(&c, 9, RT_FILE_WRITE, "/opt/runtell/lib/runtell/libruntell.so", NULL);
    CHECK(r.count == 2);
    end(&c, &paths, 0, 0);
    rt_record_free(&r);
}

/* When memory runs out in the middle, what is there already stays. */
static void test_out_of_memory(void) {
    rt_cleaner c;
    rt_record r;
    rt_paths paths;
    rt_run_result result = {3, 0};
    begin(&c, &r, &paths, no_argv);
    start(&c, 9, 0, "/bin/a", NULL);
    c.failed = true;
    file(&c, 9, RT_FILE_READ, "/x", NULL);
    CHECK(rt_cleaner_end(&c, &result, NULL) == RT_ERR_NOMEM);
    CHECK(r.count == 1 && !r.complete);
    CHECK_TEXT(r.events[0].u.process.path, "/bin/a");
    CHECK_TEXT(r.header.cwd, "$PROJECT");
    rt_record_free(&r);
    rt_paths_free(&paths);
}

int main(void) {
    test_numbers();
    test_many_processes();
    test_chosen_numbers();
    test_contents();
    test_own_files();
    test_out_of_memory();
    return failures ? 1 : 0;
}
