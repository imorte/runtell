#include "runtell/record.h"

#include "gzip.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #condition);                \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

#define HEADER                                                                                     \
    "{\"type\":\"header\",\"format\":2,\"tool\":\"t\",\"os\":\"linux\",\"arch\":\"arm64\","        \
    "\"started\":\"s\",\"cwd\":\"/\",\"argv\":[\"x\"],\"watched\":[\"files\"]}\n"
#define END0 "{\"type\":\"end\",\"events\":0,\"code\":0}\n"
#define ENV(rest) "{\"type\":\"env\",\"proc\":1,\"t\":0," rest "}\n"

typedef struct text {
    char *data;
    size_t length;
} text;

static text read_all(FILE *f) {
    text t = {malloc(1 << 20), 0};
    if (!t.data) abort();
    t.length = fread(t.data, 1, 1 << 20, f);
    return t;
}

static FILE *open_fixture(const char *dir, const char *name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "cannot open %s\n", path);
        exit(1);
    }
    return f;
}

static text load_fixture(const char *dir, const char *name) {
    FILE *f = open_fixture(dir, name);
    text t = read_all(f);
    fclose(f);
    return t;
}

static FILE *temporary_file(void) {
    FILE *f = tmpfile();
    if (!f) {
        perror("tmpfile");
        exit(1);
    }
    return f;
}

static text write_as(const rt_record *r, bool compressed) {
    rt_writer w;
    FILE *f = temporary_file();
    CHECK(rt_writer_begin(&w, f, compressed, &r->header, NULL) == RT_OK);
    for (size_t i = 0; i < r->count; i++) CHECK(rt_writer_event(&w, &r->events[i], NULL) == RT_OK);
    CHECK(rt_writer_end(&w, r->code, r->signal, NULL) == RT_OK);
    CHECK(rt_writer_close(&w, NULL) == RT_OK);
    rewind(f);
    text t = read_all(f);
    fclose(f);
    return t;
}

static text write_record(const rt_record *r) {
    return write_as(r, false);
}

/* What reading a file with these bytes gives. */
static rt_status read_bytes(const void *data, size_t length, rt_record *r, rt_error *err) {
    FILE *f = temporary_file();
    if (fwrite(data, 1, length, f) != length) abort();
    rewind(f);
    rt_status status = rt_record_read(f, r, err);
    fclose(f);
    return status;
}

/* The fixtures are written exactly as the writer would write them. */
static void test_round_trip(const char *dir, const char *name) {
    rt_record from_text, from_file;
    rt_error err = {RT_OK, 0, ""};
    text original = load_fixture(dir, name);
    if (rt_record_parse(original.data, original.length, &from_text, &err) != RT_OK) {
        fprintf(stderr, "%s:%zu: %s\n", name, err.line, err.message);
        failures++;
        free(original.data);
        return;
    }
    CHECK(from_text.complete);
    CHECK(from_text.skipped == 0);
    text again = write_record(&from_text);
    CHECK(again.length == original.length && memcmp(again.data, original.data, again.length) == 0);

    FILE *f = open_fixture(dir, name);
    CHECK(rt_record_read(f, &from_file, &err) == RT_OK);
    fclose(f);
    text from_file_text = write_record(&from_file);
    CHECK(from_file_text.length == original.length &&
          memcmp(from_file_text.data, original.data, original.length) == 0);

    free(from_file_text.data);
    free(again.data);
    free(original.data);
    rt_record_free(&from_file);
    rt_record_free(&from_text);
}

static void test_contents(const char *dir) {
    rt_record r;
    text t = load_fixture(dir, "gaps.rec");
    CHECK(rt_record_parse(t.data, t.length, &r, NULL) == RT_OK);
    CHECK(r.count == 11);
    if (r.count == 11) {
        CHECK(strcmp(r.header.os, "macos") == 0);
        CHECK(strcmp(r.header.argv[1], "--fast") == 0 && r.header.argv[2] == NULL);
        CHECK(r.events[1].u.gap.lost == (RT_LOST_FILES | RT_LOST_NET | RT_LOST_ENV));
        CHECK(strcmp(r.events[0].u.process.script, "$PROJECT/build.sh") == 0);
        CHECK(r.events[2].u.process.argv == NULL && r.events[2].u.process.env == NULL);
        CHECK(strcmp(r.events[6].u.file.path, "$PROJECT/bad\xff\xfe" "bytes\n.txt") == 0);
        CHECK(r.events[6].u.file.result == RT_RESULT_DENIED);
        CHECK(strcmp(r.events[7].u.file.to, "$PROJECT/out.js") == 0);
        CHECK(strcmp(r.signal, "SIGKILL") == 0);
        CHECK(r.header.watched ==
              (RT_LOST_FILES | RT_LOST_NET | RT_LOST_ENV | RT_LOST_CHILDREN));
    }
    rt_record_free(&r);
    free(t.data);

    t = load_fixture(dir, "newer.rec");
    CHECK(rt_record_parse(t.data, t.length, &r, NULL) == RT_OK);
    CHECK(r.count == 3 && r.skipped == 3 && r.complete);
    if (r.count == 3) {
        CHECK(r.events[2].type == RT_EVENT_GAP && r.events[2].u.gap.reason == RT_GAP_OTHER);
        CHECK(r.events[2].u.gap.lost == RT_LOST_FILES);
    }
    rt_record_free(&r);
    free(t.data);
}

static void expect(const char *input, rt_status status, size_t line) {
    rt_record r;
    rt_error err = {RT_OK, 0, ""};
    rt_status got = rt_record_parse(input, strlen(input), &r, &err);
    if (got != status || (status != RT_OK && err.line != line)) {
        fprintf(stderr, "status %d line %zu (%s), expected %d line %zu, for:\n%s\n", (int)got,
                err.line, err.message, (int)status, line, input);
        failures++;
    }
    if (got != RT_OK) CHECK(r.events == NULL && r.memory == NULL && err.message[0]);
    rt_record_free(&r);
}

static void test_bad_input(void) {
    expect(HEADER END0, RT_OK, 0);
    expect("", RT_ERR_FORMAT, 0);
    expect("hello\n", RT_ERR_FORMAT, 1);
    expect("{}\n", RT_ERR_FORMAT, 1);
    expect(END0, RT_ERR_FORMAT, 1);
    expect("{\"type\":\"header\",\"format\":3}\n", RT_ERR_VERSION, 1);
    expect("{\"type\":\"header\",\"format\":1}\n", RT_ERR_VERSION, 1);
    expect("{\"type\":\"header\",\"format\":0}\n", RT_ERR_FORMAT, 1);
    expect(HEADER HEADER, RT_ERR_FORMAT, 2);
    expect(HEADER END0 END0, RT_ERR_FORMAT, 3);
    expect(HEADER "\n", RT_ERR_FORMAT, 2);

    expect(HEADER ENV("\"name\":\"A\",\"set\":true"), RT_OK, 0);
    expect(HEADER ENV("\"name\":\"A\""), RT_ERR_FORMAT, 2);
    expect(HEADER ENV("\"name\":1,\"set\":true"), RT_ERR_FORMAT, 2);
    expect(HEADER ENV("\"name\":\"A\",\"set\":true,\"set\":true"), RT_ERR_FORMAT, 2);
    expect(HEADER ENV("\"name\":\"A\\u0000B\",\"set\":true"), RT_ERR_FORMAT, 2);
    expect(HEADER ENV("\"name\":\"\\ud83d\\ude42\",\"set\":true"), RT_OK, 0);
    expect(HEADER ENV("\"name\":\"\\ud83d\",\"set\":true"), RT_ERR_FORMAT, 2);
    expect(HEADER ENV("\"name\":\"\xff\",\"set\":true"), RT_ERR_FORMAT, 2);
    expect(HEADER ENV("\"name\":\"\t\",\"set\":true"), RT_ERR_FORMAT, 2);
    expect(HEADER ENV("\"name\":\"A\",\"set\":true,\"x\":01"), RT_ERR_FORMAT, 2);
    expect(HEADER ENV("\"name\":\"A\",\"set\":true,\"x\":[1,{\"y\":[]}]"), RT_OK, 0);
    expect(HEADER "{\"type\":\"env\",\"proc\":0,\"t\":0,\"name\":\"A\",\"set\":true}\n",
           RT_ERR_FORMAT, 2);
    expect(HEADER "{\"type\":\"file\",\"proc\":1,\"t\":0,\"op\":\"rename\",\"result\":\"ok\","
                  "\"path\":\"a\"}\n",
           RT_ERR_FORMAT, 2);
#define WRITE(rest)                                                                                \
    "{\"type\":\"file\",\"proc\":1,\"t\":0,\"op\":\"write\",\"result\":\"ok\",\"path\":\"a\"" rest "}\n"
    expect(HEADER WRITE(",\"existed\":true"), RT_OK, 0);
    expect(HEADER WRITE(",\"existed\":1"), RT_ERR_FORMAT, 2);
}

/* What newer versions add must not get in the way, and no event may have too little. */
static void test_new_fields(void) {
#define NET(rest) "{\"type\":\"net\",\"proc\":1,\"t\":0," rest "}\n"
#define START(rest)                                                                                \
    "{\"type\":\"process\",\"proc\":1,\"t\":0,\"parent\":0,\"path\":\"/a\"" rest "}\n"
    expect(HEADER NET("\"op\":\"resolve\",\"result\":\"ok\",\"host\":\"a\""), RT_OK, 0);
    expect(HEADER NET("\"op\":\"resolve\",\"result\":\"ok\""), RT_ERR_FORMAT, 2);
    expect(HEADER NET("\"op\":\"resolve\",\"result\":\"ok\",\"host\":\"a\",\"addrs\":\"b\""),
           RT_ERR_FORMAT, 2);
    expect(HEADER NET("\"op\":\"connect\",\"result\":\"ok\",\"proto\":\"tcp\""), RT_OK, 0);
    expect(HEADER NET("\"op\":\"connect\",\"result\":\"ok\""), RT_ERR_FORMAT, 2);
    expect(HEADER START(",\"env\":[],\"script\":\"/b\""), RT_OK, 0);
    expect(HEADER START(",\"env\":true"), RT_ERR_FORMAT, 2);
    expect(HEADER START(",\"same_env\":1"), RT_ERR_FORMAT, 2);
    expect("{\"type\":\"header\",\"format\":2,\"tool\":\"t\",\"os\":\"linux\",\"arch\":\"arm64\","
           "\"started\":\"s\",\"cwd\":\"/\",\"argv\":[\"x\"]}\n",
           RT_ERR_FORMAT, 1);

    /* Neither of the two is something this version knows. */
    static const char newer[] =
        HEADER "{\"type\":\"file\",\"proc\":1,\"t\":0,\"op\":\"read\",\"result\":\"refused\","
               "\"path\":\"/a\"}\n" NET("\"op\":\"accept\",\"result\":\"ok\"");
    rt_record r;
    CHECK(rt_record_parse(newer, sizeof newer - 1, &r, NULL) == RT_OK);
    CHECK(r.count == 0 && r.skipped == 2);
    rt_record_free(&r);
}

/* What could change the look of a terminal is written as an escape and read back the same. */
static void test_escapes(void) {
    static const char raw[] = "a\x1b\x7f\xc2\x9b\xe2\x80\xae\xe2\x81\xa6\xef\xbb\xbf"
                              "\xe3\x85\xa4\xf3\xa0\x81\x81\xff\xc3\xa9\xf0\x9f\x99\x82\xe2\x80\x8d\\\"";
    static const char written[] =
        "\"a\\u001b\\u007f\\u009b\\u202e\\u2066\\ufeff"
        "\\u3164\\udb40\\udc41\\udcff\xc3\xa9\xf0\x9f\x99\x82\xe2\x80\x8d\\\\\\\"\"";
    const char *const argv[] = {raw, NULL};
    rt_record r, again;
    memset(&r, 0, sizeof r);
    r.header.tool = r.header.os = r.header.arch = r.header.started = "x";
    r.header.cwd = raw;
    r.header.argv = argv;
    text t = write_record(&r);
    t.data[t.length] = '\0';
    CHECK(strstr(t.data, written) != NULL);
    for (size_t i = 0; i < t.length; i++) CHECK(t.data[i] == '\n' || (unsigned char)t.data[i] >= ' ');
    CHECK(rt_record_parse(t.data, t.length, &again, NULL) == RT_OK);
    CHECK(strcmp(again.header.cwd, raw) == 0 && strcmp(again.header.argv[0], raw) == 0);
    rt_record_free(&again);
    free(t.data);
}

/* Both lines are valid JSON; the deep one must be refused, not recursed into. */
static void test_nesting(void) {
    static const size_t depths[] = {20, 1500};
    for (size_t i = 0; i < 2; i++) {
        char input[4096] = HEADER "{\"type\":\"x\",\"y\":";
        char *p = input + strlen(input);
        memset(p, '[', depths[i]);
        memset(p + depths[i], ']', depths[i]);
        strcpy(p + 2 * depths[i], "}\n");
        expect(input, i == 0 ? RT_OK : RT_ERR_FORMAT, 2);
    }
}

static void test_cut_short(const char *dir) {
    text t = load_fixture(dir, "ok.rec");
    size_t header = (size_t)((char *)memchr(t.data, '\n', t.length) - t.data);
    /* However much of the file survives, what is there can be read. */
    for (size_t length = header; length < t.length; length++) {
        rt_record r;
        CHECK(rt_record_parse(t.data, length, &r, NULL) == RT_OK);
        CHECK(r.complete == (length == t.length - 1)); /* only the last newline is gone */
        rt_record_free(&r);
    }
    free(t.data);

    rt_record r;
    const char *lost = HEADER "{\"type\":\"end\",\"events\":3,\"code\":0}\n";
    CHECK(rt_record_parse(lost, strlen(lost), &r, NULL) == RT_OK);
    CHECK(!r.complete);
    rt_record_free(&r);
}

/* Damages good records at random. Run with sanitizers to make this worth it. */
static void test_damaged(const char *dir, const char *name) {
    static const char interesting[] = "\"\\{}[]:,u0-e\n\xff";
    unsigned long long seed = 20261225;
    text t = load_fixture(dir, name);
    char *copy = malloc(t.length);
    if (!copy) abort();
    for (int round = 0; round < 3000; round++) {
        rt_record r;
        memcpy(copy, t.data, t.length);
        for (int i = 0; i < 1 + round % 4; i++) {
            seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
            size_t at = (size_t)(seed >> 33) % t.length;
            unsigned pick = (unsigned)(seed >> 20) & 0xff;
            copy[at] = pick & 1 ? interesting[(pick >> 1) % (sizeof interesting - 1)] : (char)pick;
        }
        rt_record_parse(copy, t.length, &r, NULL);
        rt_record_free(&r);
    }
    free(copy);
    free(t.data);
}

/* ---- Compressed ---- */

static text compress(const char *data, size_t length) {
    FILE *f = temporary_file();
    rt_gzip *g = rt_gzip_begin(f);
    if (!g) abort();
    rt_gzip_write(g, data, length);
    rt_gzip_end(g);
    rewind(f);
    text t = read_all(f);
    fclose(f);
    return t;
}

static void add(text *t, const void *data, size_t length) {
    memcpy(t->data + t->length, data, length);
    t->length += length;
}

static bool is_same_record(const rt_record *r, const text *plain) {
    text again = write_record(r);
    bool same = r->complete && again.length == plain->length &&
                memcmp(again.data, plain->data, plain->length) == 0;
    free(again.data);
    return same;
}

/* Whether reading this gives the record in `plain`. */
static bool is_record(const text *compressed, const text *plain) {
    rt_record r;
    rt_error err = {RT_OK, 0, ""};
    if (read_bytes(compressed->data, compressed->length, &r, &err) != RT_OK) {
        fprintf(stderr, "%s\n", err.message);
        return false;
    }
    bool same = is_same_record(&r, plain);
    rt_record_free(&r);
    return same;
}

static void test_compressed(const char *dir, const char *name) {
    rt_record r;
    text plain = load_fixture(dir, name);
    CHECK(rt_record_parse(plain.data, plain.length, &r, NULL) == RT_OK);
    text first = write_as(&r, true), second = write_as(&r, true);
    CHECK(first.length < plain.length);
    CHECK(first.length == second.length && memcmp(first.data, second.data, first.length) == 0);
    CHECK(is_record(&first, &plain));
    rt_record_free(&r);
    free(second.data);
    free(first.data);
    free(plain.data);
}

/* Other programs write more into the header, and several parts one after the other. */
static void test_other_gzip(const char *dir) {
    static const char header[] = "\x1f\x8b\x08\x1f\x01\x02\x03\x04\x02\x03"
                                 "\x05\x00" "extra" "ok.rec\0" "a comment\0" "\x12\x34";
    text plain = load_fixture(dir, "ok.rec"), all = {malloc(1 << 20), 0};
    if (!all.data) abort();
    /* The parts begin and end anywhere, also in the middle of a line. */
    for (size_t cut = 0; cut <= plain.length; cut += 97) {
        text a = compress(plain.data, cut), b = compress(plain.data + cut, plain.length - cut);
        all.length = 0;
        add(&all, header, sizeof header - 1);
        add(&all, a.data + 10, a.length - 10);
        add(&all, b.data, b.length);
        CHECK(is_record(&all, &plain));
        free(a.data);
        free(b.data);
    }
    rt_record r;
    rt_error err = {RT_OK, 0, ""};
    add(&all, "more", 4);
    CHECK(read_bytes(all.data, all.length, &r, &err) == RT_ERR_FORMAT);
    CHECK(strcmp(err.message, "there is something after the compressed data") == 0);
    free(all.data);
    free(plain.data);
}

static void test_damaged_gzip(const char *dir) {
    text plain = load_fixture(dir, "ok.rec"), t = compress(plain.data, plain.length);
    rt_record r;
    /* However much is there, it can be read, but it is never taken for all. */
    for (size_t length = 0; length < t.length; length++) {
        rt_status status = read_bytes(t.data, length, &r, NULL);
        CHECK(status == RT_OK ? !r.complete : status == RT_ERR_FORMAT);
        if (length > t.length / 2) CHECK(status == RT_OK && r.count > 0);
        rt_record_free(&r);
    }
    /* A few bits do not matter, such as the time in the header. All others are noticed. */
    for (size_t at = 0; at < t.length; at++) {
        for (int bit = 0; bit < 8; bit++) {
            t.data[at] = (char)(t.data[at] ^ 1 << bit);
            rt_status status = read_bytes(t.data, t.length, &r, NULL);
            CHECK(status == RT_ERR_FORMAT || !r.complete || is_same_record(&r, &plain));
            rt_record_free(&r);
            t.data[at] = (char)(t.data[at] ^ 1 << bit);
        }
    }
    CHECK(is_record(&t, &plain));
    free(t.data);
    free(plain.data);
}

/* A small file must not fill the memory. */
static void test_bomb(void) {
    static const char nothing[1 << 20] = {0};
    text part = compress(nothing, sizeof nothing);
    for (int more = 0; more < 2; more++) {
        FILE *f = temporary_file();
        for (size_t i = 0; i < RT_GZIP_ALWAYS_ALLOWED / sizeof nothing + (more ? 1 : 0); i++) {
            if (fwrite(part.data, 1, part.length, f) != part.length) abort();
        }
        rewind(f);
        rt_source *source = rt_source_open(f);
        if (!source) abort();
        rt_error err = {RT_OK, 0, ""};
        rt_status status = RT_OK;
        size_t total = 0;
        for (size_t length = 1; status == RT_OK && length; total += length) {
            const char *piece;
            status = rt_source_read(source, &piece, &length, &err);
        }
        CHECK(status == (more ? RT_ERR_FORMAT : RT_OK));
        CHECK(more ? strstr(err.message, "500 times") != NULL : total == RT_GZIP_ALWAYS_ALLOWED);
        rt_source_free(source);
        fclose(f);
    }
    free(part.data);
}

static void test_names(void) {
    rt_file_op op;
    rt_lost lost;
    for (int i = RT_FILE_READ; i <= RT_FILE_RENAME; i++) {
        CHECK(rt_file_op_from_name(rt_file_op_name((rt_file_op)i), &op) && op == (rt_file_op)i);
    }
    CHECK(strcmp(rt_file_op_name(RT_FILE_RENAME), "rename") == 0);
    CHECK(strcmp(rt_event_type_name(RT_EVENT_GAP), "gap") == 0);
    CHECK(strcmp(rt_result_name(RT_RESULT_ERROR), "error") == 0);
    CHECK(strcmp(rt_net_op_name(RT_NET_LISTEN), "listen") == 0);
    CHECK(strcmp(rt_net_proto_name(RT_PROTO_OTHER), "other") == 0);
    CHECK(strcmp(rt_gap_reason_name(RT_GAP_OTHER), "other") == 0);
    CHECK(strcmp(rt_result_name(RT_RESULT_PENDING), "pending") == 0);
    CHECK(rt_result_fits(RT_EVENT_NET, RT_RESULT_REFUSED));
    CHECK(!rt_result_fits(RT_EVENT_FILE, RT_RESULT_REFUSED));
    CHECK(!rt_result_fits(RT_EVENT_NET, (rt_result)99));
    CHECK(rt_env_value_is_harmless("CI", 2) && rt_env_value_is_harmless("NODE_ENV=x", 8));
    CHECK(!rt_env_value_is_harmless("CITY", 4) && !rt_env_value_is_harmless("C", 1));
    CHECK(!rt_env_value_is_harmless("ci", 2) && !rt_env_value_is_harmless("", 0));
    CHECK(rt_signal_name(0) == NULL && strcmp(rt_signal_name(SIGTERM), "SIGTERM") == 0);
    CHECK(rt_lost_from_name("children", &lost) && lost == RT_LOST_CHILDREN);
    CHECK(rt_file_op_name((rt_file_op)99) == NULL);
    CHECK(!rt_file_op_from_name("chmod", &op));
}

int main(int argc, char **argv) {
    static const char *const fixtures[] = {"ok.rec", "fail.rec", "gaps.rec"};
    if (argc != 2) {
        fprintf(stderr, "usage: test_record <fixtures directory>\n");
        return 2;
    }
    test_names();
    for (size_t i = 0; i < sizeof fixtures / sizeof *fixtures; i++) {
        test_round_trip(argv[1], fixtures[i]);
        test_compressed(argv[1], fixtures[i]);
        test_damaged(argv[1], fixtures[i]);
    }
    test_contents(argv[1]);
    test_bad_input();
    test_new_fields();
    test_escapes();
    test_nesting();
    test_cut_short(argv[1]);
    test_other_gzip(argv[1]);
    test_damaged_gzip(argv[1]);
    test_bomb();
    if (failures) fprintf(stderr, "%d checks failed\n", failures);
    return failures ? 1 : 0;
}
