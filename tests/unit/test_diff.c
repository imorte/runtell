/*
 * Compares pairs of records and what is printed about them with the expected texts in
 * tests/unit/diff: NAME.a.rec, NAME.b.rec, NAME.txt and, with --all, NAME.all.txt.
 *
 * usage: test_diff <diff directory> <summary directory> [--update]
 *
 * With --update the expected texts are replaced by what the program prints now. Read the
 * difference before you commit it.
 */
#include "check.h"
#include "diff.h"
#include "expected.h"
#include "text.h"

#define HEADER                                                                                     \
    "{\"type\":\"header\",\"format\":2,\"tool\":\"0.3.0\",\"os\":\"linux\",\"arch\":\"arm64\","    \
    "\"started\":\"2026-12-25T09:00:00Z\",\"cwd\":\"$PROJECT\",\"argv\":[\"make\"],"           \
    "\"watched\":[\"files\",\"net\",\"env\",\"children\"]}\n"

/* Appends the comparison and what the exit code would be. False if a record cannot be read. */
static bool diff(const rt_text *a, const rt_text *b, bool all, rt_text *out) {
    rt_record first, second;
    rt_error err = {RT_OK, 0, ""};
    rt_diff_options options = {all, false, {"a.rec", "b.rec"}};
    bool differs = false;
    if (rt_record_parse(rt_text_string(a), a->length, &first, &err) != RT_OK) return false;
    if (rt_record_parse(rt_text_string(b), b->length, &second, &err) != RT_OK) {
        rt_record_free(&first);
        return false;
    }
    FILE *f = tmpfile();
    if (!f) {
        perror("tmpfile");
        exit(1);
    }
    CHECK(rt_diff_print(&first, &second, &options, f, &differs, &err) == RT_OK);
    rewind(f);
    read_stream(f, out);
    rt_text_format(out, "exit code %d\n", differs);
    fclose(f);
    rt_record_free(&first);
    rt_record_free(&second);
    return true;
}

static bool is_empty(const rt_text *printed) {
    return strstr(rt_text_string(printed), "No differences\n") &&
           strstr(rt_text_string(printed), "exit code 0\n");
}

static void check_same(const char *name, const rt_text *record) {
    rt_text got = {0};
    if (!diff(record, record, false, &got)) return;
    if (!is_empty(&got)) {
        fprintf(stderr, "%s is different from itself:\n%s\n", name, rt_text_string(&got));
        failures++;
    }
    rt_text_free(&got);
}

/* Whatever can still be read must be compared, and only text may be printed. */
static void test_damaged(const char *name, const rt_text *a, const rt_text *b) {
    static const char interesting[] = "\"\\{}[]:,u0-e\n/~$.\x1b\xff";
    rt_text copy = {0};
    for (int round = 0; round < 300; round++) {
        rt_text got = {0};
        rt_text_clear(&copy);
        rt_text_add(&copy, rt_text_string(b), b->length);
        for (int i = 0; i < 1 + round % 3; i++) {
            copy.data[random_below(b->length)] =
                interesting[random_below(sizeof interesting - 1)];
        }
        if (diff(a, &copy, round % 2 == 0, &got)) check_safe(name, &got);
        rt_text_free(&got);
    }
    rt_text_free(&copy);
}

static void test_pair(const char *name) {
    rt_text records[2] = {{0}, {0}}, got = {0}, all_name = {0};
    if (!read_file(expected_directory, name, ".a.rec", &records[0]) ||
        !read_file(expected_directory, name, ".b.rec", &records[1])) {
        failures++;
        return;
    }
    CHECK(diff(&records[0], &records[1], false, &got));
    compare(name, &got);
    rt_text_clear(&got);
    CHECK(diff(&records[0], &records[1], true, &got));
    rt_text_format(&all_name, "%s.all", name);
    compare(rt_text_string(&all_name), &got);
    check_same(name, &records[0]);
    check_same(name, &records[1]);
    test_damaged(name, &records[0], &records[1]);
    test_damaged(name, &records[1], &records[0]);
    rt_text_free(&all_name);
    rt_text_free(&got);
    rt_text_free(&records[0]);
    rt_text_free(&records[1]);
}

/* Every record that the summary is tested with is the same as itself. */
static void test_itself(const char *directory) {
    static const char *const names[] = {"again", "asked", "blind", "caches", "calm", "cause",
                                        "changes", "copies", "devices", "existed", "failures",
                                        "hostile"};
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
        rt_text record = {0};
        if (read_file(directory, names[i], ".rec", &record)) check_same(names[i], &record);
        else failures++;
        rt_text_free(&record);
    }
}

/* Compile each file twice, in opposite orders. Either run can mix the two kinds of shell. */
static void test_repeated_shells(void) {
    enum { MANY = 2000 };
    rt_text records[2] = {{0}, {0}}, got = {0};
    for (int side = 0; side < 2; side++) {
        rt_text *r = &records[side];
        rt_text_put(r, HEADER "{\"type\":\"process\",\"proc\":1,\"t\":0,\"parent\":0,"
                              "\"path\":\"/usr/bin/make\",\"argv\":[\"make\"],\"env\":[]}\n");
        for (int i = 0; i < MANY; i++) {
            int shell = 2 * i + 2;
            int file = (side ? MANY - 1 - i : i) / 2;
            bool replaced = file % 3 == side;
            rt_text_format(r, "{\"type\":\"process\",\"proc\":%d,\"t\":1,\"parent\":1,"
                              "\"path\":\"/bin/sh\",\"argv\":[\"sh\",\"-c\",\"cc\"]}\n", shell);
            rt_text_format(r, "{\"type\":\"process\",\"proc\":%d,\"t\":1,\"parent\":%d,"
                              "\"path\":\"/usr/bin/cc\",\"argv\":[\"cc\",\"unit%d.c\"]}\n",
                           replaced ? shell : shell + 1, replaced ? 1 : shell, file);
        }
        /* A direct invocation must not take the place of one through the shell. */
        rt_text_format(r, "{\"type\":\"process\",\"proc\":%d,\"t\":1,\"parent\":1,"
                          "\"path\":\"/usr/bin/cc\",\"argv\":[\"cc\",\"unit0.c\"]}\n",
                       2 * MANY + 2);
        rt_text_format(r, "{\"type\":\"end\",\"events\":%d,\"code\":0}\n", 2 + 2 * MANY);
    }
    for (int side = 0; side < 2; side++) {
        rt_text_clear(&got);
        CHECK(diff(&records[side], &records[!side], false, &got));
        CHECK(is_empty(&got));
    }
    /* A real change to one of the repeated commands must still be reported. */
    char *file = strstr(records[1].data, "unit2.c");
    CHECK(file);
    if (file) {
        memcpy(file, "other.c", strlen("other.c"));
        rt_text_clear(&got);
        CHECK(diff(&records[0], &records[1], false, &got));
        CHECK(strstr(rt_text_string(&got), "other.c"));
        CHECK(strstr(rt_text_string(&got), "exit code 1\n"));
    }
    rt_text_free(&got);
    rt_text_free(&records[0]);
    rt_text_free(&records[1]);
}

/* Many of everything, all of it different: nothing may take the square of that. */
static void test_large(void) {
    enum { MANY = 40000 };
    rt_text records[2] = {{0}, {0}}, got = {0};
    for (int side = 0; side < 2; side++) {
        rt_text *r = &records[side];
        rt_text_put(r, HEADER "{\"type\":\"process\",\"proc\":1,\"t\":0,\"parent\":0,"
                              "\"path\":\"/usr/bin/make\",\"argv\":[\"make\"],\"env\":[]}\n");
        for (int i = 2; i < MANY; i++) {
            rt_text_format(r, "{\"type\":\"process\",\"proc\":%d,\"t\":1,\"parent\":%d,"
                              "\"path\":\"/usr/bin/cc\",\"argv\":[\"cc\",\"%d-%d.c\"]}\n",
                           i, i % 3 ? 1 : i - 1, i, side);
            rt_text_format(r, "{\"type\":\"file\",\"proc\":%d,\"t\":1,\"op\":\"write\","
                              "\"result\":\"ok\",\"path\":\"$PROJECT/x%d/a-%dKq%d.o\"}\n",
                           i, i % 5, i, side);
            rt_text_format(r, "{\"type\":\"file\",\"proc\":%d,\"t\":1,\"op\":\"load\","
                              "\"result\":\"ok\",\"path\":\"/lib%d/lib%d.so.%d\"}\n",
                           i, side, i, i % 7);
            rt_text_format(r, "{\"type\":\"env\",\"proc\":%d,\"t\":1,\"name\":\"X%d\","
                              "\"set\":%s}\n", i, i, side ? "true" : "false");
            rt_text_format(r, "{\"type\":\"net\",\"proc\":%d,\"t\":1,\"op\":\"connect\","
                              "\"proto\":\"tcp\",\"result\":\"%s\",\"addr\":\"10.0.%d.%d\","
                              "\"port\":80}\n",
                           i, side ? "ok" : "refused", i / 256, i % 256);
        }
        rt_text_put(r, "{\"type\":\"file\",\"proc\":1,\"t\":1,\"op\":\"write\",\"result\":\"ok\","
                       "\"path\":\"");
        for (int i = 0; i < 100000; i++) rt_text_format(r, "/d%d-a1B2c%d", i % 10, side);
        rt_text_put(r, "\"}\n");
    }
    CHECK(diff(&records[0], &records[1], false, &got));
    size_t lines = 0;
    for (size_t i = 0; i < got.length; i++) lines += got.data[i] == '\n';
    CHECK(lines <= 70);
    rt_text_free(&got);
    rt_text_free(&records[0]);
    rt_text_free(&records[1]);
}

int main(int argc, char **argv) {
    static const char *const names[] = {
        "same",     "settings", "variables", "programs", "shells", "libraries",
        "network",  "files",    "systems",   "old",      "short",  "many",
        "scripts",  "refused",  "values",    "packages", "arguments", "chosen", "amounts",
        "repeated-shells",
    };
    if (argc < 3) return 2;
    expected_directory = argv[1];
    update = argc > 3 && strcmp(argv[3], "--update") == 0;
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) test_pair(names[i]);
    test_itself(argv[2]);
    test_repeated_shells();
    test_large();
    return failures ? 1 : 0;
}
