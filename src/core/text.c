#include "text.h"

#include "utf8.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool reserve(rt_text *t, size_t more) {
    if (t->failed) return false;
    if (more < t->capacity - t->length) return true;
    if (more > SIZE_MAX / 4 || t->length > SIZE_MAX / 4) {
        t->failed = true;
        return false;
    }
    size_t capacity = (t->length + more + 1) * 2;
    if (capacity < 64) capacity = 64;
    char *data = realloc(t->data, capacity);
    if (!data) {
        t->failed = true;
        return false;
    }
    t->data = data;
    t->capacity = capacity;
    return true;
}

void rt_text_add(rt_text *t, const char *s, size_t length) {
    if (!reserve(t, length)) return;
    if (length) memcpy(t->data + t->length, s, length);
    t->length += length;
    t->data[t->length] = '\0';
}

void rt_text_put(rt_text *t, const char *s) {
    rt_text_add(t, s, strlen(s));
}

void rt_text_putc(rt_text *t, char c) {
    rt_text_add(t, &c, 1);
}

void rt_text_format(rt_text *t, const char *format, ...) {
    va_list args;
    va_start(args, format);
    int n = vsnprintf(NULL, 0, format, args);
    va_end(args);
    if (n < 0) t->failed = true;
    if (n < 0 || !reserve(t, (size_t)n)) return;
    va_start(args, format);
    vsnprintf(t->data + t->length, (size_t)n + 1, format, args);
    va_end(args);
    t->length += (size_t)n;
}

/* Characters that are invisible or change how the text around them is shown. */
static bool is_deceptive(unsigned long c) {
    return c < 0x20 || (c >= 0x7F && c <= 0x9F) || c == 0xAD || c == 0x61C || c == 0x200B ||
           c == 0x200E || c == 0x200F || (c >= 0x2028 && c <= 0x202E) ||
           (c >= 0x2060 && c <= 0x206F) || c == 0xFEFF || (c >= 0xE0000 && c <= 0xE007F);
}

void rt_text_escape(rt_text *t, const char *s, size_t length) {
    const char *end = s + length;
    const char *plain = s; /* start of what can be copied as it is */
    while (s < end) {
        size_t n = rt_utf8_length(s, end);
        unsigned long c = n ? rt_utf8_decode(s, n) : 0;
        if (n && !is_deceptive(c)) {
            s += n;
            continue;
        }
        rt_text_add(t, plain, (size_t)(s - plain));
        if (n == 0) rt_text_format(t, "\\x%02x", (unsigned char)*s);
        else if (c == '\n') rt_text_put(t, "\\n");
        else if (c == '\r') rt_text_put(t, "\\r");
        else if (c == '\t') rt_text_put(t, "\\t");
        else if (c < 0x80) rt_text_format(t, "\\x%02lx", c);
        else rt_text_format(t, "\\u{%lx}", c);
        s += n ? n : 1;
        plain = s;
    }
    rt_text_add(t, plain, (size_t)(s - plain));
}

const char *rt_text_string(const rt_text *t) {
    return t->data ? t->data : "";
}

void rt_text_clear(rt_text *t) {
    t->length = 0;
    if (t->data) t->data[0] = '\0';
}

void rt_text_free(rt_text *t) {
    free(t->data);
    memset(t, 0, sizeof *t);
}
