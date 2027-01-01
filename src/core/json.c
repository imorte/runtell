#include "json.h"

#include "map.h"
#include "utf8.h"

#include <string.h>

#define MAX_DEPTH 32

const char rt_json_no_memory[] = "out of memory";

/* ---- Writing ---- */

void rt_json_write_string(rt_text *out, const char *s) {
    const char *end = s + strlen(s);
    const char *plain = s; /* from here on everything can be copied as it is */
    rt_text_putc(out, '"');
    while (s < end) {
        unsigned char c = (unsigned char)*s;
        size_t n = rt_utf8_length(s, end);
        unsigned long point = n > 1 ? rt_utf8_decode(s, n) : c;
        if (n && c != '"' && c != '\\' && !rt_utf8_is_deceptive(point)) {
            s += n;
            continue;
        }
        rt_text_add(out, plain, (size_t)(s - plain));
        if (n == 0) {
            rt_text_format(out, "\\udc%02x", c);
            n = 1;
        } else if (point > 0xFFFF) {
            point -= 0x10000;
            rt_text_format(out, "\\u%04lx\\u%04lx", 0xD800 + (point >> 10),
                           0xDC00 + (point & 0x3FF));
        } else if (c == '"' || c == '\\') {
            rt_text_putc(out, '\\');
            rt_text_putc(out, (char)c);
        } else if (c == '\n') {
            rt_text_put(out, "\\n");
        } else if (c == '\r') {
            rt_text_put(out, "\\r");
        } else if (c == '\t') {
            rt_text_put(out, "\\t");
        } else {
            rt_text_format(out, "\\u%04lx", point); /* a record can also end up on a terminal */
        }
        s += n;
        plain = s;
    }
    rt_text_add(out, plain, (size_t)(end - plain));
    rt_text_putc(out, '"');
}

/* ---- Reading ---- */

typedef struct parser {
    const char *p;
    const char *end;
    rt_arena *arena;
    const char **short_strings; /* see rt_json_object */
    const char *problem; /* first problem found, or NULL */
} parser;

static bool fail(parser *j, const char *problem) {
    if (!j->problem) j->problem = problem;
    return false;
}

static void skip_space(parser *j) {
    while (j->p < j->end && (*j->p == ' ' || *j->p == '\t' || *j->p == '\r')) j->p++;
}

static bool take(parser *j, char c) {
    skip_space(j);
    if (j->p < j->end && *j->p == c) {
        j->p++;
        return true;
    }
    return false;
}

static bool read_hex4(parser *j, unsigned *out) {
    unsigned v = 0;
    if (j->end - j->p < 4) return fail(j, "bad \\u escape");
    for (int i = 0; i < 4; i++) {
        char c = *j->p++;
        unsigned digit;
        if (c >= '0' && c <= '9') digit = (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') digit = (unsigned)(c - 'a') + 10;
        else if (c >= 'A' && c <= 'F') digit = (unsigned)(c - 'A') + 10;
        else return fail(j, "bad \\u escape");
        v = v * 16 + digit;
    }
    *out = v;
    return true;
}

static char *put_utf8(char *w, unsigned cp) {
    if (cp < 0x80) {
        *w++ = (char)cp;
    } else if (cp < 0x800) {
        *w++ = (char)(0xC0 | (cp >> 6));
        *w++ = (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        *w++ = (char)(0xE0 | (cp >> 12));
        *w++ = (char)(0x80 | ((cp >> 6) & 0x3F));
        *w++ = (char)(0x80 | (cp & 0x3F));
    } else {
        *w++ = (char)(0xF0 | (cp >> 18));
        *w++ = (char)(0x80 | ((cp >> 12) & 0x3F));
        *w++ = (char)(0x80 | ((cp >> 6) & 0x3F));
        *w++ = (char)(0x80 | (cp & 0x3F));
    }
    return w;
}

/* The part of an escape after "\u". */
static bool read_unicode_escape(parser *j, char **w) {
    unsigned cp, low;
    if (!read_hex4(j, &cp)) return false;
    if (cp == 0) return fail(j, "string contains a zero byte");
    if (cp >= 0xD800 && cp <= 0xDBFF) {
        if (j->end - j->p < 2 || j->p[0] != '\\' || j->p[1] != 'u') return fail(j, "bad surrogate");
        j->p += 2;
        if (!read_hex4(j, &low)) return false;
        if (low < 0xDC00 || low > 0xDFFF) return fail(j, "bad surrogate");
        *w = put_utf8(*w, 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00));
    } else if (cp >= 0xDC80 && cp <= 0xDCFF) {
        *(*w)++ = (char)(cp - 0xDC00); /* a raw byte, see json.h */
    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
        return fail(j, "bad surrogate");
    } else {
        *w = put_utf8(*w, cp);
    }
    return true;
}

/* A short string without escapes, if it was read before. Its place is `*slot`. */
static const char *find_short(const parser *j, size_t length, const char ***slot) {
    if (length >= RT_JSON_SHORT || memchr(j->p, '\\', length)) return NULL;
    *slot = &j->short_strings[rt_hash(0, j->p, length) % 64];
    const char *old = **slot;
    return old && strlen(old) == length && memcmp(old, j->p, length) == 0 ? old : NULL;
}

static bool read_string(parser *j, const char **out) {
    const char **slot = NULL;
    if (!take(j, '"')) return fail(j, "expected a string");

    /* Decoding never makes a string longer, so the raw length is enough. */
    size_t raw = 0, left = (size_t)(j->end - j->p);
    while (raw < left && j->p[raw] != '"') raw += (j->p[raw] == '\\') ? 2 : 1;
    if (raw >= left) return fail(j, "string is not closed");
    *out = find_short(j, raw, &slot);
    if (*out) {
        j->p += raw + 1;
        return true;
    }
    char *result = rt_arena_alloc(j->arena, raw + 1);
    if (!result) return fail(j, rt_json_no_memory);

    char *w = result;
    while (*j->p != '"') {
        unsigned char c = (unsigned char)*j->p;
        if (c < 0x20) return fail(j, "control character in a string");
        if (c != '\\') {
            size_t n = rt_utf8_length(j->p, j->end);
            if (n == 0) return fail(j, "string is not valid UTF-8");
            memcpy(w, j->p, n);
            w += n;
            j->p += n;
            continue;
        }
        j->p++;
        switch (*j->p++) {
        case '"': *w++ = '"'; break;
        case '\\': *w++ = '\\'; break;
        case '/': *w++ = '/'; break;
        case 'b': *w++ = '\b'; break;
        case 'f': *w++ = '\f'; break;
        case 'n': *w++ = '\n'; break;
        case 'r': *w++ = '\r'; break;
        case 't': *w++ = '\t'; break;
        case 'u':
            if (!read_unicode_escape(j, &w)) return false;
            break;
        default: return fail(j, "unknown escape in a string");
        }
    }
    j->p++;
    *w = '\0';
    *out = result;
    if (slot) *slot = result;
    return true;
}

static bool is_digit(const parser *j) {
    return j->p < j->end && *j->p >= '0' && *j->p <= '9';
}

/* Fractions, exponents and numbers beyond 64 bits are valid but of no use. */
static bool read_number(parser *j, rt_json_value *out) {
    bool negative = false, useful = true;
    uint64_t v = 0;
    if (*j->p == '-') {
        negative = true;
        j->p++;
    }
    if (!is_digit(j)) return fail(j, "expected a value");
    if (*j->p == '0') {
        j->p++;
        if (is_digit(j)) return fail(j, "bad number");
    }
    const uint64_t limit = (uint64_t)INT64_MAX + (negative ? 1u : 0u);
    for (; is_digit(j); j->p++) {
        unsigned digit = (unsigned)(*j->p - '0');
        if (v > (limit - digit) / 10) useful = false;
        else v = v * 10 + digit;
    }
    if (j->p < j->end && *j->p == '.') {
        useful = false;
        j->p++;
        if (!is_digit(j)) return fail(j, "bad number");
        while (is_digit(j)) j->p++;
    }
    if (j->p < j->end && (*j->p == 'e' || *j->p == 'E')) {
        useful = false;
        j->p++;
        if (j->p < j->end && (*j->p == '+' || *j->p == '-')) j->p++;
        if (!is_digit(j)) return fail(j, "bad number");
        while (is_digit(j)) j->p++;
    }
    out->kind = useful ? RT_JSON_INT : RT_JSON_OTHER;
    if (v > INT64_MAX) out->integer = INT64_MIN;
    else out->integer = negative ? -(int64_t)v : (int64_t)v;
    return true;
}

static bool read_word(parser *j, const char *word) {
    size_t n = strlen(word);
    if ((size_t)(j->end - j->p) < n || memcmp(j->p, word, n) != 0) return fail(j, "unexpected text");
    j->p += n;
    return true;
}

static bool read_value(parser *j, int depth, rt_json_value *out);

static bool read_array(parser *j, int depth, rt_json_value *out) {
    const char **list = NULL;
    size_t count = 0, capacity = 0;
    bool only_strings = true;

    j->p++; /* [ */
    bool more = !take(j, ']');
    while (more) {
        rt_json_value item;
        if (!read_value(j, depth + 1, &item)) return false;
        if (item.kind != RT_JSON_STRING) only_strings = false;
        if (only_strings) {
            if (count == capacity) {
                size_t bigger = capacity ? capacity * 2 : 8;
                const char **copy = rt_arena_alloc(j->arena, (bigger + 1) * sizeof *copy);
                if (!copy) return fail(j, rt_json_no_memory);
                if (count) memcpy(copy, list, count * sizeof *copy);
                list = copy;
                capacity = bigger;
            }
            list[count++] = item.string;
        }
        more = take(j, ',');
        if (!more && !take(j, ']')) return fail(j, "expected , or ] in an array");
    }
    if (!only_strings) {
        out->kind = RT_JSON_OTHER;
        return true;
    }
    if (!list) {
        list = rt_arena_alloc(j->arena, sizeof *list);
        if (!list) return fail(j, rt_json_no_memory);
    }
    list[count] = NULL;
    out->kind = RT_JSON_STRINGS;
    out->strings = list;
    return true;
}

static bool skip_object(parser *j, int depth) {
    j->p++; /* { */
    if (take(j, '}')) return true;
    do {
        const char *key;
        rt_json_value ignored;
        if (!read_string(j, &key)) return false;
        if (!take(j, ':')) return fail(j, "expected : after a key");
        if (!read_value(j, depth + 1, &ignored)) return false;
    } while (take(j, ','));
    return take(j, '}') || fail(j, "expected , or } in an object");
}

static bool read_value(parser *j, int depth, rt_json_value *out) {
    memset(out, 0, sizeof *out);
    if (depth > MAX_DEPTH) return fail(j, "nested too deeply");
    skip_space(j);
    if (j->p >= j->end) return fail(j, "line ends too early");
    switch (*j->p) {
    case '"': out->kind = RT_JSON_STRING; return read_string(j, &out->string);
    case '[': return read_array(j, depth, out);
    case '{': out->kind = RT_JSON_OTHER; return skip_object(j, depth);
    case 't':
        out->kind = RT_JSON_BOOL;
        out->boolean = true;
        return read_word(j, "true");
    case 'f': out->kind = RT_JSON_BOOL; return read_word(j, "false");
    case 'n': out->kind = RT_JSON_OTHER; return read_word(j, "null");
    default: return read_number(j, out);
    }
}

const char *rt_json_parse(const char *text, size_t length, rt_arena *arena, rt_json_object *out) {
    parser j = {text, text + length, arena, out->short_strings, NULL};
    out->count = 0;
    if (!take(&j, '{')) return "expected an object";
    bool more = !take(&j, '}');
    while (more) {
        const char *key;
        if (out->count == RT_JSON_MAX_FIELDS) return "too many fields";
        if (!read_string(&j, &key)) return j.problem;
        if (rt_json_get(out, key)) return "the same field appears twice";
        if (!take(&j, ':')) return "expected : after a key";
        if (!read_value(&j, 1, &out->fields[out->count].value)) return j.problem;
        out->fields[out->count++].key = key;
        more = take(&j, ',');
        if (!more && !take(&j, '}')) return "expected , or } in an object";
    }
    skip_space(&j);
    return j.p == j.end ? NULL : "text after the object";
}

const rt_json_value *rt_json_get(const rt_json_object *object, const char *key) {
    for (size_t i = 0; i < object->count; i++) {
        if (strcmp(object->fields[i].key, key) == 0) return &object->fields[i].value;
    }
    return NULL;
}
