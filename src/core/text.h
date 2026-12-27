/*
 * A string that grows. Running out of memory is remembered in `failed`, so that
 * callers can check once at the end instead of after every piece.
 */
#ifndef RUNTELL_TEXT_H
#define RUNTELL_TEXT_H

#include <stdbool.h>
#include <stddef.h>

typedef struct rt_text {
    char *data; /* NUL-terminated once anything was added, before that NULL */
    size_t length;
    size_t capacity;
    bool failed;
} rt_text;

/* Makes room for so many more characters. False if there is no memory. */
bool rt_text_reserve(rt_text *t, size_t more);

void rt_text_add(rt_text *t, const char *s, size_t length);
void rt_text_put(rt_text *t, const char *s);
void rt_text_putc(rt_text *t, char c);
#if defined(__GNUC__)
__attribute__((format(printf, 2, 3)))
#endif
void rt_text_format(rt_text *t, const char *format, ...);

/*
 * Adds a string from a record so that it is safe to print: whatever could move the
 * cursor, change colours or reorder the line becomes a visible escape.
 */
void rt_text_escape(rt_text *t, const char *s, size_t length);

/* Never NULL. */
const char *rt_text_string(const rt_text *t);

/* Empties the string but keeps the memory for reuse. */
void rt_text_clear(rt_text *t);
void rt_text_free(rt_text *t);

#endif
