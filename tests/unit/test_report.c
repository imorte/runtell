/*
 * Makes pages from the records in tests/unit/summary and from the pairs in tests/unit/diff, and
 * compares the data in them with the expected ones in tests/unit/report: NAME.txt for one record
 * and diff-NAME.txt for a pair. The records in that directory are about who did it and when.
 *
 * usage: test_report <report directory> <summary directory> <diff directory> [--update]
 *
 * With --update the expected data is replaced by what the program makes now. Read the difference
 * before you commit it.
 */
#include "check.h"
#include "expected.h"
#include "json.h"
#include "report.h"
#include "text.h"

/* False if a record cannot be read. `b` is NULL for a single one. */
static bool make(const rt_text *a, const rt_text *b, rt_text *page) {
    rt_record records[2];
    rt_error err = {RT_OK, 0, ""};
    const rt_report_options options = {{"some/where/a.rec", "b.rec"}, "test"};
    bool differs = false;
    if (rt_record_parse(rt_text_string(a), a->length, &records[0], &err) != RT_OK) return false;
    if (b && rt_record_parse(rt_text_string(b), b->length, &records[1], &err) != RT_OK) {
        rt_record_free(&records[0]);
        return false;
    }
    CHECK((b ? rt_report_diff(&records[0], &records[1], &options, page, &differs, &err)
             : rt_report_show(&records[0], &options, page, &err)) == RT_OK);
    rt_record_free(&records[0]);
    if (b) rt_record_free(&records[1]);
    return true;
}

static size_t count_of(const char *s, const char *what) {
    size_t count = 0;
    while ((s = strstr(s, what)) != NULL) {
        s += strlen(what);
        count++;
    }
    return count;
}

/* The data in a page. Whatever was in the record, it must not get out of its element. */
static void take_data(const char *name, const rt_text *page, rt_text *data) {
    static const char start[] = "<script type=\"application/json\" id=\"data\">";
    static const char end[] = "</script>";
    static rt_json_object object;
    rt_arena arena = {0};
    const char *text = rt_text_string(page), *s = strstr(text, start);
    const char *e = s ? strstr(s, end) : NULL;
    CHECK(s && e);
    if (!s || !e) return;
    s += strlen(start);
    rt_text_add(data, s, (size_t)(e - s));
    /* Our own parser is for records, where everything is in one line. */
    rt_text line = {0};
    rt_text_add(&line, rt_text_string(data), data->length);
    for (size_t i = 0; i < line.length; i++) {
        if (line.data[i] == '\n') line.data[i] = ' ';
    }
    const char *problem = rt_json_parse(rt_text_string(&line), line.length, &arena, &object);
    const bool closed = !strpbrk(rt_text_string(data), "<>&");
    if (problem || !closed || strlen(text) != page->length || count_of(text, "<script") != 2 ||
        count_of(text, end) != 2 || count_of(text, "sha256-") != 2) {
        fprintf(stderr, "%s: broken page: %s\n", name, problem ? problem : "wrong elements");
        failures++;
    }
    memset(&object, 0, sizeof object);
    rt_arena_free(&arena);
    rt_text_free(&line);
}

static void check_page(const char *name, const rt_text *a, const rt_text *b) {
    rt_text page = {0}, data = {0};
    if (make(a, b, &page)) {
        take_data(name, &page, &data);
        check_safe(name, &data);
    }
    rt_text_free(&page);
    rt_text_free(&data);
}

static void test_damaged(const char *name, const rt_text *a, const rt_text *b) {
    static const char interesting[] = "\"\\{}[]:,u0-9e\n/~$.<>@\x1b\xff";
    rt_text copy = {0};
    for (int round = 0; round < 150; round++) {
        rt_text_clear(&copy);
        rt_text_add(&copy, rt_text_string(a), a->length);
        for (int i = 0; i < 1 + round % 3; i++) {
            copy.data[random_below(a->length)] =
                interesting[random_below(sizeof interesting - 1)];
        }
        check_page(name, &copy, b);
    }
    rt_text_free(&copy);
}

static void test_one(const char *directory, const char *name) {
    rt_text record = {0}, page = {0}, data = {0};
    if (!read_file(directory, name, ".rec", &record)) {
        failures++;
        return;
    }
    CHECK(make(&record, NULL, &page));
    take_data(name, &page, &data);
    compare(name, &data);
    test_damaged(name, &record, NULL);
    rt_text_free(&record);
    rt_text_free(&page);
    rt_text_free(&data);
}

static void test_pair(const char *directory, const char *name) {
    rt_text records[2] = {{0}, {0}}, page = {0}, data = {0}, full_name = {0};
    if (!read_file(directory, name, ".a.rec", &records[0]) ||
        !read_file(directory, name, ".b.rec", &records[1])) {
        failures++;
        return;
    }
    rt_text_format(&full_name, "diff-%s", name);
    CHECK(make(&records[0], &records[1], &page));
    take_data(name, &page, &data);
    compare(rt_text_string(&full_name), &data);
    /* A run is not different from itself, and all of it is in one row. */
    rt_text_clear(&page);
    rt_text_clear(&data);
    CHECK(make(&records[0], &records[0], &page));
    take_data(name, &page, &data);
    CHECK(strstr(rt_text_string(&data), "\"findings\":[]"));
    CHECK(!strstr(rt_text_string(&data), "\"missing\":true"));
    test_damaged(name, &records[0], &records[1]);
    test_damaged(name, &records[1], &records[0]);
    rt_text_free(&full_name);
    rt_text_free(&page);
    rt_text_free(&data);
    rt_text_free(&records[0]);
    rt_text_free(&records[1]);
}

/* More than the page can have. Nothing may take the square of that, and the page must say so. */
static void test_large(void) {
    enum { MANY = 20000 };
    rt_text records[2] = {{0}, {0}}, page = {0}, data = {0};
    for (int side = 0; side < 2; side++) {
        rt_text *r = &records[side];
        rt_text_put(r, "{\"type\":\"header\",\"format\":2,\"tool\":\"0.4.0\",\"os\":\"linux\","
                       "\"arch\":\"arm64\",\"started\":\"2026-12-25T09:00:00Z\",\"cwd\":\"/\","
                       "\"argv\":[\"make\"],\"watched\":[\"files\"]}\n"
                       "{\"type\":\"process\",\"proc\":1,\"t\":0,\"parent\":0,"
                       "\"path\":\"/usr/bin/make\",\"argv\":[\"make\"],\"env\":[]}\n");
        for (int i = 2; i < MANY; i++) {
            rt_text_format(r, "{\"type\":\"process\",\"proc\":%d,\"t\":%d,\"parent\":%d,"
                              "\"path\":\"/usr/bin/cc\",\"argv\":[\"cc\",\"%d.c\"]}\n",
                           i, i, i % 3 ? 1 : i - 1, i);
            for (int k = 0; k < 9; k++) {
                rt_text_format(r, "{\"type\":\"file\",\"proc\":%d,\"t\":%d,\"op\":\"read\","
                                  "\"result\":\"ok\",\"path\":\"$PROJECT/%d/%d.h\"}\n",
                               i, i, k, i % 97);
            }
            rt_text_format(r, "{\"type\":\"env\",\"proc\":%d,\"t\":%d,\"name\":\"X%d\","
                              "\"set\":%s}\n", i, i, i, side ? "true" : "false");
            rt_text_format(r, "{\"type\":\"file\",\"proc\":%d,\"t\":%d,\"op\":\"write\","
                              "\"result\":\"ok\",\"path\":\"$PROJECT/x%d/%d-%d.o\"}\n",
                           i, i, i, i, side);
        }
    }
    CHECK(make(&records[0], &records[1], &page));
    take_data("large", &page, &data);
    CHECK(strstr(rt_text_string(&data), "\"hidden\":14999"));
    CHECK(strstr(rt_text_string(&data), "\"more\":"));
    CHECK(count_of(rt_text_string(&data), "\"start\":") == 10000);
    rt_text_free(&page);
    rt_text_free(&data);
    rt_text_free(&records[0]);
    rt_text_free(&records[1]);
}

int main(int argc, char **argv) {
    static const char *const single[] = {"cause",    "changes",  "copies", "failures", "hostile",
                                         "network",  "programs", "refused", "takeover", "blind"};
    static const char *const pairs[] = {"settings", "variables", "programs", "shells",  "libraries",
                                        "network",  "files",     "systems",  "short",   "refused",
                                        "chosen",   "amounts",   "arguments", "scripts"};
    static const char *const own[] = {"who", "loop", "long"}; /* in the first directory */
    if (argc < 4) return 2;
    expected_directory = argv[1];
    update = argc > 4 && strcmp(argv[4], "--update") == 0;
    for (size_t i = 0; i < sizeof single / sizeof *single; i++) test_one(argv[2], single[i]);
    for (size_t i = 0; i < sizeof pairs / sizeof *pairs; i++) test_pair(argv[3], pairs[i]);
    for (size_t i = 0; i < sizeof own / sizeof *own; i++) test_one(argv[1], own[i]);
    test_pair(argv[1], "times");
    test_large();
    return failures ? 1 : 0;
}
