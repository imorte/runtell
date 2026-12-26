/* For tests that compare what is printed about a record with a text in a file. */
#ifndef RUNTELL_TEST_EXPECTED_H
#define RUNTELL_TEST_EXPECTED_H

#include "check.h"
#include "text.h"

#include <stdlib.h>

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
        fprintf(stderr, "%s: unsafe characters\n", name);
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

static size_t random_below(size_t limit) {
    static unsigned long long seed = 20261225;
    seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
    return (size_t)(seed >> 33) % limit;
}

#endif
