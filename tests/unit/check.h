#ifndef RUNTELL_CHECK_H
#define RUNTELL_CHECK_H

#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #condition);                \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

/* `about` says which case it is. */
static inline void check_text(int line, const char *about, const char *got, const char *expected) {
    if (strcmp(got, expected) == 0) return;
    fprintf(stderr, "line %d: %s\n  got      %s\n  expected %s\n", line, about, got, expected);
    failures++;
}

#define CHECK_TEXT(got, expected) check_text(__LINE__, #got, got, expected)

#endif
