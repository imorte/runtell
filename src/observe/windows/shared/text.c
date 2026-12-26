#include "text.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

size_t rt_utf8(char *out, const wchar_t *text, size_t count) {
    char *p = out;
    for (size_t i = 0; i < count; i++) {
        unsigned c = text[i];
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < count && text[i + 1] >= 0xdc00 &&
            text[i + 1] < 0xe000) {
            c = 0x10000 + ((c - 0xd800) << 10) + (text[++i] - 0xdc00u);
        }
        if (c < 0x80) {
            *p++ = (char)c;
        } else if (c < 0x800) {
            *p++ = (char)(0xc0 | c >> 6);
            *p++ = (char)(0x80 | (c & 0x3f));
        } else if (c < 0x10000) {
            *p++ = (char)(0xe0 | c >> 12);
            *p++ = (char)(0x80 | (c >> 6 & 0x3f));
            *p++ = (char)(0x80 | (c & 0x3f));
        } else {
            *p++ = (char)(0xf0 | c >> 18);
            *p++ = (char)(0x80 | (c >> 12 & 0x3f));
            *p++ = (char)(0x80 | (c >> 6 & 0x3f));
            *p++ = (char)(0x80 | (c & 0x3f));
        }
    }
    *p = '\0';
    return (size_t)(p - out);
}

size_t rt_utf8_name(char *out, const wchar_t *name, size_t count) {
    size_t length = rt_utf8(out, name, count);
    for (size_t i = 0; i < length; i++) {
        if (out[i] >= 'a' && out[i] <= 'z') out[i] = (char)(out[i] - 32);
    }
    return length;
}

bool rt_starts_with(const wchar_t *text, size_t count, const wchar_t *prefix) {
    size_t i = 0;
    for (; prefix[i]; i++) {
        if (i >= count) return false;
        wchar_t a = text[i], b = prefix[i];
        if (a >= L'A' && a <= L'Z') a = (wchar_t)(a + 32);
        if (b >= L'A' && b <= L'Z') b = (wchar_t)(b + 32);
        if (a != b) return false;
    }
    return true;
}

static bool is_blank(wchar_t c) {
    return c == L' ' || c == L'\t';
}

/*
 * Copies one argument from `line` to `out` without its quotes and returns the number
 * of units written. The program name has simpler rules than the rest: a backslash
 * means nothing special in it.
 */
static size_t take_program(const wchar_t *line, size_t count, size_t *at, wchar_t *out) {
    size_t i = 0, n = 0;
    if (count && line[0] == L'"') {
        for (i = 1; i < count && line[i] != L'"'; i++) out[n++] = line[i];
        if (i < count) i++;
    } else {
        for (; i < count && !is_blank(line[i]); i++) out[n++] = line[i];
    }
    *at = i;
    return n;
}

static size_t take_argument(const wchar_t *line, size_t count, size_t *at, wchar_t *out) {
    size_t i = *at, n = 0, backslashes = 0;
    int quotes = 0; /* 1 means inside quotes */
    while (i < count && (quotes || !is_blank(line[i]))) {
        if (line[i] == L'\\') {
            out[n++] = line[i++];
            backslashes++;
            continue;
        }
        if (line[i] != L'"') {
            out[n++] = line[i++];
            backslashes = 0;
            continue;
        }
        /* 2n backslashes and a quote: n backslashes. 2n+1: n and a literal quote. */
        n -= (backslashes + 1) / 2;
        if (backslashes % 2) {
            out[n++] = L'"';
        } else {
            quotes++;
        }
        i++;
        backslashes = 0;
        /* Every third quote in a row is a literal one. */
        for (; i < count && line[i] == L'"'; i++) {
            if (++quotes == 3) {
                out[n++] = L'"';
                quotes = 0;
            }
        }
        if (quotes == 2) quotes = 0;
    }
    *at = i;
    return n;
}

static bool introduces_command(const wchar_t *argument, size_t length) {
    return length == 2 && (rt_starts_with(argument, length, L"/c") ||
                           rt_starts_with(argument, length, L"/k"));
}

/* cmd.exe removes the first and the last quote if there is nothing outside of them. */
static size_t take_rest(const wchar_t *line, size_t count, size_t *at, wchar_t *out) {
    size_t from = *at, to = count;
    while (to > from && is_blank(line[to - 1])) to--;
    if (to - from >= 2 && line[from] == L'"' && line[to - 1] == L'"') {
        from++;
        to--;
    }
    for (size_t i = from; i < to; i++) out[i - from] = line[i];
    *at = count;
    return to - from;
}

const char **rt_split_arguments(const wchar_t *line, size_t count, bool shell) {
    /* An argument takes at least one unit and is followed by at least one blank. */
    size_t most = count / 2 + 2;
    size_t text = (most + 1) * sizeof(char *);
    size_t scratch = text + RT_UTF8_SIZE(count) + most;
    scratch = (scratch + 1) / 2 * 2;
    char *block = VirtualAlloc(NULL, scratch + (count + 1) * sizeof(wchar_t),
                               MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!block) return NULL;

    const char **arguments = (const char **)(void *)block;
    wchar_t *plain = (wchar_t *)(void *)(block + scratch);
    char *out = block + text;
    size_t at = 0, n = 0;
    size_t length = take_program(line, count, &at, plain);
    for (;;) {
        arguments[n++] = out;
        out += rt_utf8(out, plain, length) + 1;
        while (at < count && is_blank(line[at])) at++;
        if (at == count) break;
        if (shell && introduces_command(plain, length)) {
            length = take_rest(line, count, &at, plain);
        } else {
            length = take_argument(line, count, &at, plain);
        }
    }
    arguments[n] = NULL;
    return arguments;
}

void rt_free_arguments(const char **arguments) {
    if (arguments) VirtualFree((void *)arguments, 0, MEM_RELEASE);
}
