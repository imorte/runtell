#include "paths.h"

#include <stdlib.h>
#include <string.h>

static const char *const place_names[] = {"$PROJECT", "~", "$TMP"};

static bool is_letter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static char to_lower(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

static char to_upper(char c) {
    return c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c;
}

static bool is_separator(const rt_paths *paths, char c) {
    return c == '/' || (c == '\\' && paths->style == RT_PATHS_WINDOWS);
}

static bool same_char(const rt_paths *paths, char a, char b) {
    if (paths->style != RT_PATHS_WINDOWS) return a == b;
    return to_lower(a) == to_lower(b) || (is_separator(paths, a) && is_separator(paths, b));
}

/* Compares with a prefix that is written with `/` and in lower case. */
static bool has_prefix(const rt_paths *paths, const char *s, const char *prefix) {
    for (; *prefix; s++, prefix++) {
        if (!same_char(paths, *s, *prefix)) return false;
    }
    return true;
}

/*
 * On macOS /var, /etc and /tmp are links into /private, and programs report either
 * name. Returns how much to skip to get the short one.
 */
static size_t private_prefix(const rt_paths *paths, const char *path) {
    static const char *const links[] = {"/private/var", "/private/etc", "/private/tmp"};
    if (paths->style != RT_PATHS_MACOS) return 0;
    for (size_t i = 0; i < sizeof links / sizeof *links; i++) {
        size_t n = strlen(links[i]);
        if (strncmp(path, links[i], n) == 0 && (path[n] == '/' || path[n] == '\0')) {
            return strlen("/private");
        }
    }
    return 0;
}

/*
 * Writes the part of the path that `..` cannot climb over and returns what is left
 * of the path, or NULL if the path is not absolute.
 */
static const char *start_of_path(const rt_paths *paths, const char *path, rt_text *out) {
    if (paths->style != RT_PATHS_WINDOWS) {
        return path[0] == '/' ? path + private_prefix(paths, path) : NULL;
    }
    if (has_prefix(paths, path, "//?/unc/")) {
        rt_text_putc(out, '/');
        return path + strlen("//?/unc");
    }
    if (has_prefix(paths, path, "//?/") || has_prefix(paths, path, "/\?\?/")) path += 4;
    if (is_letter(path[0]) && path[1] == ':' && (is_separator(paths, path[2]) || !path[2])) {
        rt_text_putc(out, to_upper(path[0]));
        rt_text_putc(out, ':');
        return path + 2;
    }
    if (!is_separator(paths, path[0])) return NULL;
    if (is_separator(paths, path[1])) rt_text_putc(out, '/'); /* //server/share */
    return path;
}

static void normalize(const rt_paths *paths, const char *path, rt_text *out) {
    size_t begin = out->length;
    const char *p = start_of_path(paths, path, out);
    if (!p) {
        for (; *path; path++) rt_text_putc(out, is_separator(paths, *path) ? '/' : *path);
        return;
    }
    size_t floor = out->length;
    while (*p) {
        while (is_separator(paths, *p)) p++;
        const char *name = p;
        while (*p && !is_separator(paths, *p)) p++;
        size_t n = (size_t)(p - name);
        /* \\.\ is how Windows names devices, not a reference to this directory. */
        bool device = n == 1 && *name == '.' && out->length == floor && floor - begin == 1;
        if (n == 0 || (n == 1 && *name == '.' && !device)) continue;
        if (n == 2 && name[0] == '.' && name[1] == '.') {
            while (out->length > floor && out->data[out->length - 1] != '/') out->length--;
            if (out->length > floor) out->length--;
            if (out->data) out->data[out->length] = '\0';
            continue;
        }
        rt_text_putc(out, '/');
        rt_text_add(out, name, n);
    }
    if (out->length == floor) rt_text_putc(out, '/');
}

void rt_paths_add(rt_paths *paths, rt_place place, const char *directory) {
    rt_text clean = {0};
    rt_text prefix = {0};
    if (!directory || paths->count == RT_PATHS_MAX_ROOTS) return;
    bool absolute = start_of_path(paths, directory, &prefix) != NULL;
    rt_text_free(&prefix);
    if (!absolute) return;
    normalize(paths, directory, &clean);
    /* "/" and "C:/" end with a slash, nothing else does. */
    if (clean.failed || clean.length == 0 || clean.data[clean.length - 1] == '/') {
        rt_text_free(&clean);
        return;
    }
    paths->roots[paths->count].path = clean.data;
    paths->roots[paths->count].length = clean.length;
    paths->roots[paths->count].place = place;
    paths->count++;
}

/* Ends a path inside an argument: `--dir=/a:/b`, `"/a"`, `(/a)`. */
static bool ends_path(char c) {
    return c == '\0' || strchr(" \t\r\n\"'`:;,=()<>|&", c) != NULL;
}

/* The longest root at the start of `s`, or -1. */
static int find_root(const rt_paths *paths, const char *s, bool in_argument) {
    int best = -1;
    for (size_t i = 0; i < paths->count; i++) {
        size_t n = 0;
        size_t length = paths->roots[i].length;
        while (n < length && s[n] && same_char(paths, s[n], paths->roots[i].path[n])) n++;
        if (n < length) continue;
        if (s[n] && !is_separator(paths, s[n]) && !(in_argument && ends_path(s[n]))) continue;
        if (best < 0 || length > paths->roots[best].length ||
            (length == paths->roots[best].length &&
             paths->roots[i].place < paths->roots[best].place)) {
            best = (int)i;
        }
    }
    return best;
}

void rt_paths_clean(const rt_paths *paths, const char *path, rt_text *out) {
    rt_text whole = {0};
    normalize(paths, path, &whole);
    const char *p = rt_text_string(&whole);
    int root = find_root(paths, p, false);
    if (root >= 0) {
        rt_text_put(out, place_names[paths->roots[root].place]);
        p += paths->roots[root].length;
    }
    rt_text_put(out, p);
    if (whole.failed) out->failed = true;
    rt_text_free(&whole);
}

/* Can a path start at `at`? `-I/usr` counts, the middle of `/mnt/usr` does not. */
static bool starts_path(const char *argument, const char *at) {
    size_t before = (size_t)(at - argument);
    if (before == 0) return true;
    if (before == 2 && argument[0] == '-' && is_letter(argument[1])) return true;
    return strchr(" \t\r\n\"'`:;,=()<>|&@", at[-1]) != NULL;
}

void rt_paths_clean_argument(const rt_paths *paths, const char *argument, rt_text *out) {
    const char *p = argument;
    while (*p) {
        const char *start = p;
        int root = -1;
        if (starts_path(argument, p)) {
            start += private_prefix(paths, p);
            root = find_root(paths, start, true);
        }
        if (root < 0) {
            rt_text_putc(out, *p++);
            continue;
        }
        rt_text_put(out, place_names[paths->roots[root].place]);
        p = start + paths->roots[root].length;
        for (; !ends_path(*p); p++) rt_text_putc(out, is_separator(paths, *p) ? '/' : *p);
    }
    if (p == argument) rt_text_put(out, "");
}

void rt_paths_free(rt_paths *paths) {
    for (size_t i = 0; i < paths->count; i++) free(paths->roots[i].path);
    paths->count = 0;
}
