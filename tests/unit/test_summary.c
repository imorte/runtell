/*
 * Compares summaries with the expected texts in tests/unit/summary.
 *
 * usage: test_summary <fixtures directory> <summary directory> [--update]
 *
 * With --update the expected texts are replaced by what the program prints now. Read the
 * difference before you commit it.
 */
#include "check.h"
#include "expected.h"
#include "summary.h"
#include "text.h"

#include <stdlib.h>

#define HEADER                                                                                     \
    "{\"type\":\"header\",\"format\":2,\"tool\":\"0.1.0\",\"os\":\"linux\",\"arch\":\"arm64\","    \
    "\"started\":\"2026-12-25T09:00:00Z\",\"cwd\":\"$PROJECT\",\"argv\":[\"make\"],"           \
    "\"watched\":[\"files\"]}\n"

static void summarize(const char *record, size_t length, bool all, rt_text *out) {
    rt_record r;
    rt_error err = {RT_OK, 0, ""};
    rt_summary_options options = {all, false, NULL, 0};
    if (rt_record_parse(record, length, &r, &err) != RT_OK) return;
    FILE *f = tmpfile();
    if (!f) {
        perror("tmpfile");
        exit(1);
    }
    CHECK(rt_summary_print(&r, &options, f, &err) == RT_OK);
    rewind(f);
    read_stream(f, out);
    fclose(f);
    rt_record_free(&r);
}

static void test_record(const char *name, const rt_text *record) {
    rt_text got = {0}, all_name = {0};
    summarize(record->data, record->length, false, &got);
    CHECK(got.length > 0); /* else the record is broken */
    compare(name, &got);
    rt_text_clear(&got);
    summarize(record->data, record->length, true, &got);
    rt_text_format(&all_name, "%s.all", name);
    compare(rt_text_string(&all_name), &got);
    rt_text_free(&all_name);
    rt_text_free(&got);
}

/* Changes bytes at random; the summary must cope with whatever can still be read. */
static void test_damaged(const char *name, const rt_text *record) {
    static const char interesting[] = "\"\\{}[]:,u0-e\n/~$.\x1b\xff";
    char *copy = malloc(record->length);
    if (!copy) abort();
    for (int round = 0; round < 600; round++) {
        rt_text got = {0};
        memcpy(copy, record->data, record->length);
        for (int i = 0; i < 1 + round % 3; i++) {
            copy[random_below(record->length)] = interesting[random_below(sizeof interesting - 1)];
        }
        summarize(copy, record->length, round % 2 == 0, &got);
        check_safe(name, &got);
        rt_text_free(&got);
    }
    free(copy);
}

/* Replaces what is between `"<key>":"` and the next quote. */
static void put_with_value(rt_text *out, const char *line, size_t length, const char *key,
                           const char *value) {
    rt_text start = {0};
    rt_text_format(&start, "\"%s\":\"", key);
    const char *end = line + length;
    const char *found = strstr(line, rt_text_string(&start));
    if (found && found < end) {
        const char *after = found + start.length;
        const char *quote = memchr(after, '"', (size_t)(end - after));
        rt_text_add(out, line, (size_t)(after - line));
        rt_text_put(out, value);
        line = quote ? quote : end;
    }
    rt_text_add(out, line, (size_t)(end - line));
    rt_text_free(&start);
}

/*
 * Records that are whole but make no sense: lines are missing, doubled or in another place,
 * and names are not paths. A random byte hardly ever leads there.
 */
static void test_scrambled(const char *name, const rt_text *record) {
    static const char *const names[] = {"", "/", "a", "b", "c.d", "~", "$PROJECT", ".env", "//x",
                                        "$TMP/", "x/../y", "/dev/", "e", "f", "g", "h", "i", "j"};
    size_t count = 0;
    const char **lines = calloc(record->length, sizeof *lines);
    if (!lines) abort();
    for (const char *p = record->data; *p; p = strchr(p, '\n') + 1) lines[count++] = p;
    for (int round = 0; round < 200; round++) {
        rt_text scrambled = {0}, got = {0};
        const char *first = strchr(lines[0], '\n') + 1;
        size_t odd = 1 + random_below(6); /* one line in so many gets another name */
        rt_text_add(&scrambled, lines[0], (size_t)(first - lines[0]));
        for (size_t i = 1; i < count * 2; i++) {
            const char *line = lines[random_below(3) ? 1 + i / 2 % (count - 1)
                                                     : 1 + random_below(count - 1)];
            size_t length = (size_t)(strchr(line, '\n') + 1 - line);
            if (strncmp(line, "{\"type\":\"end\"", 13) == 0) continue;
            const char *value = names[random_below(sizeof names / sizeof *names)];
            if (random_below(odd) == 0) {
                put_with_value(&scrambled, line, length, random_below(4) ? "path" : "to", value);
            } else {
                rt_text_add(&scrambled, line, length);
            }
        }
        summarize(scrambled.data, scrambled.length, round % 4 == 0, &got);
        check_safe(name, &got);
        rt_text_free(&got);
        rt_text_free(&scrambled);
    }
    free(lines);
}

static void test_file(const char *directory, const char *name) {
    rt_text record = {0};
    if (read_file(directory, name, ".rec", &record)) {
        test_record(name, &record);
        test_damaged(name, &record);
        test_scrambled(name, &record);
    } else {
        failures++;
    }
    rt_text_free(&record);
}

#define FILE_EVENT(op, result, path)                                                               \
    "{\"type\":\"file\",\"proc\":%d,\"t\":%d,\"op\":\"" op "\",\"result\":\"" result               \
    "\",\"path\":\"" path "\"}\n"

/* A build with hundreds of processes and files must still fit on a screen. */
static void test_large(void) {
    rt_text record = {0}, got = {0};
    size_t lines = 0;
    rt_text_put(&record, HEADER "{\"type\":\"process\",\"proc\":1,\"t\":0,\"parent\":0,"
                                "\"path\":\"/usr/bin/make\",\"argv\":[\"make\"]}\n");
    for (int i = 0; i < 300; i++) {
        int t = 10 * i;
        int cc = 2 * i + 2;
        rt_text_format(&record,
                       "{\"type\":\"process\",\"proc\":%d,\"t\":%d,\"parent\":1,"
                       "\"path\":\"/usr/bin/cc\",\"argv\":[\"cc\",\"src/%d.c\"]}\n",
                       cc, t, i);
        rt_text_format(&record,
                       "{\"type\":\"process\",\"proc\":%d,\"t\":%d,\"parent\":%d,"
                       "\"path\":\"/usr/bin/as\",\"argv\":[\"as\"]}\n",
                       cc + 1, t, cc);
        rt_text_format(&record, FILE_EVENT("read", "ok", "$PROJECT/src/%d.c"), cc, t, i);
        rt_text_format(&record, FILE_EVENT("read", "ok", "/usr/include/%d.h"), cc, t, i % 40);
        rt_text_format(&record, FILE_EVENT("read", "missing", "$PROJECT/lib/%d.x"), cc, t, i);
        rt_text_format(&record, FILE_EVENT("read", "denied", "/secret/%d/x"), cc, t, i);
        rt_text_format(&record, FILE_EVENT("write", "ok", "$PROJECT/build/%d/x.o"), cc, t, i % 3);
        rt_text_format(&record, FILE_EVENT("write", "ok", "$PROJECT/lib%d/a"), cc, t, i % 3);
        rt_text_format(&record, FILE_EVENT("write", "ok", "$PROJECT/build/%d.log"), cc, t, i);
        rt_text_format(&record, FILE_EVENT("delete", "ok", "$PROJECT/stale/%d"), cc, t, i);
        rt_text_format(&record, FILE_EVENT("mkdir", "ok", "$PROJECT/new/%d"), cc, t, i);
        rt_text_format(&record, FILE_EVENT("read", "ok", "$PROJECT/conf/%d.yaml"), cc, t, i);
        rt_text_format(&record,
                       "{\"type\":\"file\",\"proc\":%d,\"t\":%d,\"op\":\"rename\",\"result\":\"ok\","
                       "\"path\":\"$PROJECT/from%d\",\"to\":\"$PROJECT/to%d\"}\n",
                       cc, t, i, i);
        rt_text_format(&record,
                       "{\"type\":\"gap\",\"proc\":%d,\"t\":%d,\"reason\":\"static\","
                       "\"lost\":[\"files\"],\"what\":\"/opt/tool%d\"}\n",
                       cc, t, i % 50);
        rt_text_format(&record, "{\"type\":\"exit\",\"proc\":%d,\"t\":%d,\"code\":%d}\n", cc, t,
                       i == 77);
    }
    rt_text_put(&record, "{\"type\":\"end\",\"events\":4501,\"code\":2}\n");
    summarize(record.data, record.length, false, &got);
    compare("large", &got);
    for (size_t i = 0; i < got.length; i++) lines += got.data[i] == '\n';
    CHECK(lines <= 60);
    rt_text_free(&got);
    rt_text_free(&record);
}

/* Deep trees, long chains: things that break recursion. */
static void test_deep(void) {
    rt_text record = {0}, got = {0};
    rt_text_put(&record, HEADER);
    for (int i = 1; i < 30000; i++) {
        rt_text_format(&record,
                       "{\"type\":\"process\",\"proc\":%d,\"t\":0,\"parent\":%d,\"path\":\"/p%d\"}\n",
                       i, i - 1, i % 7);
        rt_text_format(&record,
                       "{\"type\":\"file\",\"proc\":1,\"t\":0,\"op\":\"rename\",\"result\":\"ok\","
                       "\"path\":\"r%d\",\"to\":\"r%d/a/b/c\"}\n",
                       i - 1, i);
    }
    rt_text_put(&record, "{\"type\":\"file\",\"proc\":1,\"t\":0,\"op\":\"write\",\"result\":\"ok\","
                         "\"path\":\"");
    for (int i = 0; i < 100000; i++) rt_text_put(&record, "/d");
    rt_text_put(&record, "\"}\n");
    for (int all = 0; all < 2; all++) {
        rt_text_clear(&got);
        summarize(record.data, record.length, all, &got);
        CHECK(strstr(rt_text_string(&got), "Truncated record") != NULL);
    }
    rt_text_free(&got);
    rt_text_free(&record);
}

/*
 * A process that became something else very often and then started very many others. Each of
 * them was once compared with everything the first had been. At 100,000 each that takes much
 * longer than the time limit of this test, and now a second.
 */
static void test_many_programs(void) {
    enum { MANY = 100000 };
    rt_text record = {0}, got = {0};
    rt_text_put(&record, HEADER);
    for (int i = 0; i < MANY; i++) {
        rt_text_put(&record, "{\"type\":\"process\",\"proc\":1,\"t\":0,\"parent\":0,"
                             "\"path\":\"/a\",\"argv\":[\"a\",\"b\"]}\n");
    }
    for (int i = 2; i < MANY; i++) {
        for (int again = 0; again < 2; again++) {
            rt_text_format(&record,
                           "{\"type\":\"process\",\"proc\":%d,\"t\":1,\"parent\":1,"
                           "\"path\":\"/a\",\"argv\":[\"a\",\"c\"]}\n",
                           i);
        }
    }
    summarize(record.data, record.length, false, &got);
    CHECK(strstr(rt_text_string(&got), "  a c  x99998\n") != NULL);
    rt_text_free(&got);
    rt_text_free(&record);
}

/* Cut short, but the caller knows how the command ended. */
static void test_known_result(void) {
    rt_record r;
    rt_text got = {0};
    rt_run_result result = {3, 0};
    rt_summary_options options = {false, false, &result, 0};
    FILE *f = tmpfile();
    if (!f) exit(1);
    CHECK(rt_record_parse(HEADER, strlen(HEADER), &r, NULL) == RT_OK);
    CHECK(rt_summary_print(&r, &options, f, NULL) == RT_OK);
    rewind(f);
    read_stream(f, &got);
    fclose(f);
    CHECK(strstr(rt_text_string(&got), "\nexit code 3 after ") != NULL);
    CHECK(strstr(rt_text_string(&got), "\nTruncated record: ") != NULL);
    CHECK(strstr(rt_text_string(&got), "unknown") == NULL);
    rt_record_free(&r);
    rt_text_free(&got);
}

static void test_color(const char *fixtures) {
    rt_text record = {0}, got = {0};
    rt_record r;
    rt_summary_options options = {false, true, NULL, 0};
    FILE *f = tmpfile();
    if (!f || !read_file(fixtures, "ok", ".rec", &record)) exit(1);
    CHECK(rt_record_parse(record.data, record.length, &r, NULL) == RT_OK);
    CHECK(rt_summary_print(&r, &options, f, NULL) == RT_OK);
    rewind(f);
    read_stream(f, &got);
    fclose(f);
    CHECK(strstr(rt_text_string(&got), "\x1b[1mChanged\x1b[0m\n") != NULL);
    rt_record_free(&r);
    rt_text_free(&got);
    rt_text_free(&record);
}

/* Even a harmless program can be missing its arguments. */
static void test_lost_arguments(void) {
    static const char record[] =
        "{\"type\":\"header\",\"format\":2,\"tool\":\"t\",\"os\":\"linux\",\"arch\":\"arm64\","
        "\"started\":\"s\",\"cwd\":\"/\",\"argv\":[\"true\"],"
        "\"watched\":[\"files\",\"arguments\"]}\n"
        "{\"type\":\"process\",\"proc\":1,\"parent\":0,\"t\":0,\"path\":\"/usr/bin/true\"}\n"
        "{\"type\":\"gap\",\"proc\":1,\"t\":1,\"reason\":\"dropped\",\"lost\":[\"arguments\"]}\n"
        "{\"type\":\"end\",\"events\":2,\"code\":0}\n";
    rt_text got = {0};
    summarize(record, sizeof record - 1, false, &got);
    CHECK(strstr(rt_text_string(&got), "Incomplete recording: true") != NULL);
    CHECK(strstr(rt_text_string(&got), "/usr/bin/true (its arguments)") != NULL);
    rt_text_clear(&got);
    summarize(record, sizeof record - 1, true, &got);
    CHECK(strstr(rt_text_string(&got), "/usr/bin/true: its arguments\n") != NULL);
    rt_text_free(&got);
}

int main(int argc, char **argv) {
    static const char *const fixtures[] = {"ok", "fail", "gaps", "newer"};
    static const char *const own[] = {"changes", "opened", "failures", "programs", "hostile",
                                      "existed", "refused",  "cause",    "asked",    "caches",
                                      "devices", "blind",    "calm",     "takeover", "network",
                                      "copies",  "again",    "developer"};
    if (argc < 3) {
        fprintf(stderr, "usage: test_summary <fixtures> <summary directory> [--update]\n");
        return 2;
    }
    expected_directory = argv[2];
    update = argc > 3 && strcmp(argv[3], "--update") == 0;
    for (size_t i = 0; i < sizeof fixtures / sizeof *fixtures; i++) test_file(argv[1], fixtures[i]);
    for (size_t i = 0; i < sizeof own / sizeof *own; i++) test_file(argv[2], own[i]);
    test_lost_arguments();
    test_large();
    test_deep();
    test_many_programs();
    test_known_result();
    test_color(argv[1]);
    return failures ? 1 : 0;
}
