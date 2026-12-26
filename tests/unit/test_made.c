/* Which names count as made up, and that two runs with other ones look the same. */
#include "check.h"
#include "made.h"

#include <stdlib.h>

static const struct {
    const char *name;
    bool temporary;
    const char *pattern; /* NULL: nothing is made up */
} expected[] = {
    /* Dates, times, process numbers */
    {"run-2026-12-26T13-39-00.955Z.log", false, "run-#-#-#T#-#-#.#Z.log"},
    {"2026-12-26T13_39_00_410Z-debug-0.log", false, "#-#-#T#_#_#_#Z-debug-#.log"},
    {"out-3682.log", false, "out-#.log"},
    {"pid1234", false, "pid#"},
    {"took-1092ms", false, "took-#ms"},
    /* mkstemp and its relatives */
    {"app-cKVhWn", false, "app-*"},
    {"tmp_obj_t5khx4", false, "tmp_obj_*"},
    {"66fd46a2.mp3Lz3", false, "*.*"},
    {"981922613b2afb6025042ff6bd878ac1994e85", false, "*"},
    {"7bb52497-3984-4af9-b376-66945e567222.tmp", false, "*uuid.tmp"},
    {"lgqea9h3", true, "*"},
    {"tmp01j_obgk", true, "*"},
    {"ccgXk2Ti.s", true, "*.s"},
    /* Names that somebody has chosen */
    {"index.js", false, NULL},
    {"MainActivity.class", false, NULL},
    {"CMakeFiles", false, NULL},
    {"XMLHttpRequest.js", false, NULL},
    {"utf8.c", false, NULL},
    {"app57.log", false, "app#.log"},
    {"python3", false, NULL},
    {"node_modules", false, NULL},
    {"", false, NULL},
};

static void test_patterns(void) {
    for (size_t i = 0; i < sizeof expected / sizeof *expected; i++) {
        rt_text got = {0};
        const char *name = expected[i].name;
        const char *want = expected[i].pattern ? expected[i].pattern : name;
        bool replaced = rt_made_pattern(name, strlen(name), expected[i].temporary, &got);
        if (replaced != (expected[i].pattern != NULL) || strcmp(rt_text_string(&got), want) != 0) {
            fprintf(stderr, "%s: %s instead of %s\n", name, rt_text_string(&got), want);
            failures++;
        }
        rt_text_free(&got);
    }
}

#define HEADER                                                                                     \
    "{\"type\":\"header\",\"format\":2,\"tool\":\"0.3.0\",\"os\":\"linux\",\"arch\":\"arm64\","    \
    "\"started\":\"2026-12-25T09:00:00Z\",\"cwd\":\"$PROJECT\",\"argv\":[\"make\"],"           \
    "\"watched\":[\"files\",\"net\"]}\n"
#define EVENT(op, path)                                                                            \
    "{\"type\":\"file\",\"proc\":1,\"t\":1,\"op\":\"" op "\",\"result\":\"ok\",\"path\":\"" path   \
    "\"}\n"

static void collect(rt_record *record, rt_made *made, const char *text) {
    rt_error err = {RT_OK, 0, ""};
    CHECK(rt_record_parse(text, strlen(text), record, &err) == RT_OK);
    CHECK(rt_made_collect(made, record, &err) == RT_OK);
}

static char *path_in(const rt_made *made, const char *path) {
    rt_text out = {0};
    rt_made_path(made, path, &out);
    if (!out.data) rt_text_put(&out, "");
    return out.data;
}

static char *argument_in(const rt_made *made, const char *argument) {
    rt_text out = {0};
    rt_made_argument(made, argument, &out);
    if (!out.data) rt_text_put(&out, "");
    return out.data;
}

static void check_equal(char *got, const char *want) {
    CHECK_TEXT(got, want);
    free(got);
}

static void test_match(void) {
    rt_record records[2];
    rt_made made[2];
    rt_error err = {RT_OK, 0, ""};
    /* The first ones look made up only next to each other, the last ones not even then. */
    collect(&records[0], &made[0],
            HEADER "{\"type\":\"file\",\"proc\":1,\"t\":1,\"op\":\"mkdir\",\"result\":\"error\","
            "\"path\":\"$PROJECT\"}\n"
            EVENT("mkdir", "$PROJECT/b/Try-NTjctx")
            EVENT("write", "$PROJECT/b/Try-NTjctx/cm_f3a86.dir")
            EVENT("write", "$PROJECT/b/report-build.txt") EVENT("read", "$PROJECT/lib-x7Gk2p.so")
            "{\"type\":\"net\",\"proc\":1,\"t\":1,\"op\":\"listen\",\"proto\":\"tcp\","
            "\"result\":\"ok\",\"addr\":\"127.0.0.1\",\"port\":40123}\n");
    collect(&records[1], &made[1],
            HEADER EVENT("mkdir", "$PROJECT/b/Try-wbybQP")
            EVENT("write", "$PROJECT/b/Try-wbybQP/cm_01771.dir")
            EVENT("write", "$PROJECT/b/report-tests.txt"));
    CHECK(rt_made_match(&made[0], &made[1], &err) == RT_OK);
    check_equal(path_in(&made[0], "$PROJECT/b/Try-NTjctx/cm_f3a86.dir/x"),
                "$PROJECT/b/Try-*/cm_*.dir/x");
    check_equal(path_in(&made[1], "$PROJECT/b/Try-wbybQP/cm_01771.dir/x"),
                "$PROJECT/b/Try-*/cm_*.dir/x");
    check_equal(path_in(&made[0], "$PROJECT/b/report-build.txt"), "$PROJECT/b/report-build.txt");

    /* The name without its extension, inside of arguments, and a port. */
    check_equal(argument_in(&made[0], "-o$PROJECT/b/Try-NTjctx/cm_f3a86"),
                "-o$PROJECT/b/Try-*/cm_*");
    check_equal(argument_in(&made[0], "http://127.0.0.1:40123/x"), "http://127.0.0.1:#port/x");
    check_equal(argument_in(&made[0], "--level=12"), "--level=12");

    /* What was there before is not touched, whatever it looks like. */
    check_equal(path_in(&made[0], "$PROJECT/lib-x7Gk2p.so"), "$PROJECT/lib-x7Gk2p.so");
    CHECK(!rt_made_by_run(&made[0], "$PROJECT/lib-x7Gk2p.so"));
    CHECK(!rt_made_by_run(&made[0], "$PROJECT/b"));
    CHECK(!rt_made_by_run(&made[0], "$PROJECT")); /* it was there already */
    CHECK(rt_made_by_run(&made[0], "$PROJECT/b/Try-NTjctx"));
    CHECK(rt_made_by_run(&made[0], "$PROJECT/b/Try-NTjctx/not/seen"));
    for (int i = 0; i < 2; i++) {
        rt_made_free(&made[i]);
        rt_record_free(&records[i]);
    }
}

static void test_loosely(void) {
    static const struct {
        const char *argument;
        const char *pattern;
        bool numbers;
    } cases[] = {
        /* Different every time */
        {"--seed=36821", "--seed=#", false},
        {"id=7BB52497-3984-4AF9-B376-66945E567222", "id=*uuid", false},
        {"--since=2026-12-26T13:39:00.955Z", "--since=#date", false}, /* the day after */
        {"/tmp/x-cKVhWn/log", "/tmp/x-*/log", false},
        {"981922613b2afb6025042ff6bd878ac1994e85", "*", false},
        {"812", "#", true},
        /* Chosen by somebody */
        {"--retries=3", "--retries=3", false},
        {"--port=3000", "--port=3000", false},
        {"--max-old-space-size=16384", "--max-old-space-size=16384", false},
        {"--limit=50000", "--limit=50000", false},
        {"--since=2020-01-01", "--since=2020-01-01", false},
        {"-Xmx512m", "-Xmx512m", false},
        {"--charset=utf8mb4", "--charset=utf8mb4", false},
        {"--platform=arm64v8", "--platform=arm64v8", false},
        {"--window=1280x720", "--window=1280x720", false},
        {"-DCMAKE_C_COMPILER=clang", "-DCMAKE_C_COMPILER=clang", false},
        {"812", "812", false},
    };
    rt_record record;
    rt_made made;
    collect(&record, &made, HEADER);
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        rt_text got = {0};
        rt_made_loosely(&made, cases[i].argument, cases[i].numbers, &got);
        CHECK_TEXT(rt_text_string(&got), cases[i].pattern);
        rt_text_free(&got);
    }
    rt_made_free(&made);
    rt_record_free(&record);
}

int main(void) {
    test_patterns();
    test_loosely();
    test_match();
    return failures ? 1 : 0;
}
