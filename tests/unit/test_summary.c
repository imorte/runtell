/*
 * Compares summaries with the expected texts in tests/unit/summary.
 *
 * usage: test_summary <fixtures directory> <summary directory> [--update]
 *
 * With --update the expected texts are replaced by what the program prints now. Read the
 * difference before you commit it.
 */
#include "check.h"
#include "summary.h"
#include "text.h"
#include "utf8.h"

#include <stdlib.h>

#define HEADER                                                                                     \
    "{\"type\":\"header\",\"format\":1,\"tool\":\"0.1.0\",\"os\":\"linux\",\"arch\":\"arm64\","    \
    "\"started\":\"2026-12-25T09:00:00Z\",\"cwd\":\"$PROJECT\",\"argv\":[\"make\"]}\n"

static const char *expected_directory;
static bool update;

static void read_stream(FILE *f, rt_text *out) {
    char buffer[4096];
    size_t n;
    while ((n = fread(buffer, 1, sizeof buffer, f)) > 0) rt_text_add(out, buffer, n);
}

static bool read_file(const char *directory, const char *name, const char *extension,
                      rt_text *out) {
    rt_text path = {0};
    rt_text_format(&path, "%s/%s%s", directory, name, extension);
    FILE *f = fopen(rt_text_string(&path), "rb");
    if (f) read_stream(f, out);
    else fprintf(stderr, "cannot open %s\n", rt_text_string(&path));
    if (f) fclose(f);
    rt_text_free(&path);
    return f != NULL;
}

static void summarize(const char *record, size_t length, bool all, rt_text *out) {
    rt_record r;
    rt_error err = {RT_OK, 0, ""};
    rt_summary_options options = {all, false, NULL};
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

/* Whatever is in a record, only text may reach the terminal. */
static void check_safe(const char *name, const rt_text *t) {
    rt_text safe = {0};
    const char *p = rt_text_string(t);
    while (*p) {
        size_t n = strcspn(p, "\n");
        rt_text_escape(&safe, p, n);
        p += n;
        if (*p) rt_text_putc(&safe, *p++);
    }
    if (strcmp(rt_text_string(&safe), rt_text_string(t)) != 0) {
        fprintf(stderr, "%s: the summary has unsafe characters\n", name);
        failures++;
    }
    rt_text_free(&safe);
}

static void compare(const char *name, const rt_text *got) {
    rt_text path = {0}, expected = {0};
    check_safe(name, got);
    rt_text_format(&path, "%s/%s.txt", expected_directory, name);
    if (update) {
        FILE *f = fopen(rt_text_string(&path), "wb");
        if (!f || fwrite(got->data, 1, got->length, f) != got->length || fclose(f) != 0) {
            perror(rt_text_string(&path));
            exit(1);
        }
    } else if (!read_file(expected_directory, name, ".txt", &expected)) {
        failures++;
    } else if (strcmp(rt_text_string(&expected), rt_text_string(got)) != 0) {
        fprintf(stderr, "%s: expected\n%s\ngot\n%s\n", name, rt_text_string(&expected),
                rt_text_string(got));
        failures++;
    }
    rt_text_free(&expected);
    rt_text_free(&path);
}

static void test_record(const char *name, const rt_text *record) {
    rt_text got = {0}, all_name = {0};
    summarize(record->data, record->length, false, &got);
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
    static unsigned long long seed = 20261225;
    char *copy = malloc(record->length);
    if (!copy) abort();
    for (int round = 0; round < 600; round++) {
        rt_text got = {0};
        memcpy(copy, record->data, record->length);
        for (int i = 0; i < 1 + round % 3; i++) {
            seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
            size_t at = (size_t)(seed >> 33) % record->length;
            copy[at] = interesting[(size_t)(seed >> 20) % (sizeof interesting - 1)];
        }
        summarize(copy, record->length, round % 2 == 0, &got);
        check_safe(name, &got);
        rt_text_free(&got);
    }
    free(copy);
}

static void test_file(const char *directory, const char *name) {
    rt_text record = {0};
    if (read_file(directory, name, ".rec", &record)) {
        test_record(name, &record);
        test_damaged(name, &record);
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
        CHECK(strstr(rt_text_string(&got), "INCOMPLETE") != NULL);
    }
    rt_text_free(&got);
    rt_text_free(&record);
}

/* Cut short, but the caller knows how the command ended. */
static void test_known_result(void) {
    rt_record r;
    rt_text got = {0};
    rt_run_result result = {3, 0};
    rt_summary_options options = {false, false, &result};
    FILE *f = tmpfile();
    if (!f) exit(1);
    CHECK(rt_record_parse(HEADER, strlen(HEADER), &r, NULL) == RT_OK);
    CHECK(rt_summary_print(&r, &options, f, NULL) == RT_OK);
    rewind(f);
    read_stream(f, &got);
    fclose(f);
    CHECK(strstr(rt_text_string(&got), "\nexit code 3 after ") != NULL);
    CHECK(strstr(rt_text_string(&got), "\nINCOMPLETE: ") != NULL);
    CHECK(strstr(rt_text_string(&got), "unknown") == NULL);
    rt_record_free(&r);
    rt_text_free(&got);
}

static void test_color(const char *fixtures) {
    rt_text record = {0}, got = {0};
    rt_record r;
    rt_summary_options options = {false, true, NULL};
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

int main(int argc, char **argv) {
    static const char *const fixtures[] = {"ok", "fail", "gaps", "newer"};
    static const char *const own[] = {"changes", "opened", "failures", "programs", "hostile",
                                      "existed"};
    if (argc < 3) {
        fprintf(stderr, "usage: test_summary <fixtures> <summary directory> [--update]\n");
        return 2;
    }
    expected_directory = argv[2];
    update = argc > 3 && strcmp(argv[3], "--update") == 0;
    for (size_t i = 0; i < sizeof fixtures / sizeof *fixtures; i++) test_file(argv[1], fixtures[i]);
    for (size_t i = 0; i < sizeof own / sizeof *own; i++) test_file(argv[2], own[i]);
    test_large();
    test_deep();
    test_known_result();
    test_color(argv[1]);
    return failures ? 1 : 0;
}
