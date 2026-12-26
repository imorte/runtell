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

/* On Windows upper and lower case are the same, and so are `/` and `\\`. */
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

/* ---- Paths inside arguments ---- */

/* Stands before or after a path in an argument: `--dir=/a:/b`, `"/a"`, `(/a)`. */
static bool is_around_path(char c) {
    return c == '\0' || strchr(" \t\r\n\"'`:;,=()<>|&", c) != NULL;
}

/* The name of a directory goes on: `/home/me2`, `/home/me.old`. */
static bool goes_on(const char *s) {
    unsigned char c = (unsigned char)*s;
    if (c == '.') return !is_around_path(s[1]); /* the end of a sentence */
    return is_letter(*s) || (c >= '0' && c <= '9') || c >= 0x80 || (c && strchr("_-+@~%", c));
}

/* More than this in a row is not a way to write one separator. */
#define MAX_SLASHES 8

/* Skips `/`, `\` on Windows, and also `\/` and `\\` as in JSON. Returns NULL if there is none. */
static const char *skip_separator(const rt_paths *paths, const char *s) {
    const char *p = s;
    while (p - s < MAX_SLASHES && (*p == '/' || *p == '\\')) p++;
    if (p == s || (paths->style != RT_PATHS_WINDOWS && p[-1] != '/')) return NULL;
    return p;
}

/*
 * `C:/` can also be `/c/` (Git Bash), `/mnt/c/` (WSL) or `/cygdrive/c/`. Returns what is
 * behind the letter, or NULL.
 */
static const char *skip_drive(const rt_paths *paths, const char *s, char letter) {
    static const char *const places[] = {"mnt/", "cygdrive/"};
    if (is_letter(*s)) return same_char(paths, *s, letter) && s[1] == ':' ? s + 2 : NULL;
    if (!is_separator(paths, *s)) return NULL;
    s++;
    for (size_t i = 0; i < sizeof places / sizeof *places; i++) {
        if (has_prefix(paths, s, places[i])) s += strlen(places[i]);
    }
    return same_char(paths, *s, letter) && is_separator(paths, s[1]) ? s + 1 : NULL;
}

/* Returns the end of the directory `root` if it is what `s` starts with, or NULL. */
static const char *skip_root(const rt_paths *paths, const char *s, const char *root) {
    if (root[0] != '/' && root[1] == ':') {
        s = skip_drive(paths, s, root[0]);
        root += 2;
    }
    for (; s && *root; root++) {
        if (*root == '/' && root[1] == '/') continue; /* //server/share */
        if (*root == '/') s = skip_separator(paths, s);
        else if (*s && same_char(paths, *s, *root)) s++;
        else return NULL;
    }
    return s && !goes_on(s) ? s : NULL;
}

/* The longest root at the start of `s`, or -1. */
static int find_root(const rt_paths *paths, const char *s, const char **end) {
    int best = -1;
    for (size_t i = 0; i < paths->count; i++) {
        size_t length = paths->roots[i].length;
        if (best >= 0 && (length < paths->roots[best].length ||
                          (length == paths->roots[best].length &&
                           paths->roots[i].place >= paths->roots[best].place))) {
            continue;
        }
        const char *after = skip_root(paths, s, paths->roots[i].path);
        if (!after) continue;
        *end = after;
        best = (int)i;
    }
    return best;
}

/* Is `at` behind the letters of an option, as in `-I/usr`, `-isystem/usr` or `/IC:\x`? */
static bool is_behind_option(const char *argument, const char *at) {
    const char *p = at;
    while (p > argument && at - p < 16 && is_letter(p[-1])) p--;
    if (p == at || p == argument) return false;
    if (p[-1] != '-' && !(p[-1] == '/' && is_letter(*at))) return false;
    p--;
    return p == argument || is_around_path(p[-1]);
}

/* Is `at` behind `://`, where a URL has no host? */
static bool is_behind_scheme(const char *argument, const char *at) {
    const char *p = at;
    int slashes = 0;
    while (p > argument && at - p < MAX_SLASHES && (p[-1] == '/' || p[-1] == '\\')) {
        if (*--p == '/') slashes++;
    }
    return slashes == 2 && p > argument && p[-1] == ':';
}

/* Can a path start at `at`? In `-I/usr` it can, in the middle of `/mnt/usr` it cannot. */
static bool starts_path(const rt_paths *paths, const char *argument, const char *at) {
    bool drive = is_letter(at[0]) && at[1] == ':' && paths->style == RT_PATHS_WINDOWS;
    if (*at != '/' && *at != '\\' && !drive) return false;
    if (at == argument) return true;
    if (at[-1] == ':' && at[0] == '/' && at[1] == '/') return false; /* not yet: file:///usr */
    if (is_around_path(at[-1]) || strchr("[{#!@", at[-1])) return true;
    if (drive && !is_letter(at[-1]) && !(at[-1] >= '0' && at[-1] <= '9')) return true;
    if (at - argument > 1 && at[-2] == '\\' && strchr("nrt", at[-1])) return true; /* "a\n/b" */
    return is_behind_option(argument, at) || is_behind_scheme(argument, at);
}

void rt_paths_clean_argument(const rt_paths *paths, const char *argument, rt_text *out) {
    const char *p = argument;
    const char *plain = p; /* start of what stays as it is */
    while (*p) {
        const char *end = NULL;
        int root = -1;
        if (starts_path(paths, argument, p)) {
            root = find_root(paths, p + private_prefix(paths, p), &end);
        }
        if (root < 0) {
            p++;
            continue;
        }
        rt_text_add(out, plain, (size_t)(p - plain));
        rt_text_put(out, place_names[paths->roots[root].place]);
        for (p = end; paths->style == RT_PATHS_WINDOWS && !is_around_path(*p);) {
            bool separator = is_separator(paths, *p);
            rt_text_putc(out, separator ? '/' : *p++);
            if (separator) p = skip_separator(paths, p);
        }
        plain = p;
    }
    rt_text_add(out, plain, (size_t)(p - plain));
}

/* ---- Whole paths ---- */

void rt_paths_clean(const rt_paths *paths, const char *path, rt_text *out) {
    rt_text whole = {0};
    int best = -1;
    normalize(paths, path, &whole);
    const char *p = rt_text_string(&whole);
    for (size_t i = 0; i < paths->count; i++) {
        size_t length = paths->roots[i].length;
        if (!has_prefix(paths, p, paths->roots[i].path)) continue;
        if (p[length] && p[length] != '/') continue;
        if (best < 0 || length > paths->roots[best].length ||
            (length == paths->roots[best].length &&
             paths->roots[i].place < paths->roots[best].place)) {
            best = (int)i;
        }
    }
    if (best >= 0) {
        rt_text_put(out, place_names[paths->roots[best].place]);
        p += paths->roots[best].length;
    }
    /* Programs try arguments as file names: /work/file:/home/me/x */
    rt_paths_clean_argument(paths, p, out);
    if (whole.failed) out->failed = true;
    rt_text_free(&whole);
}

void rt_paths_free(rt_paths *paths) {
    for (size_t i = 0; i < paths->count; i++) free(paths->roots[i].path);
    paths->count = 0;
}
