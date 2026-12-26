#include "contents.h"

#include "classify.h"
#include "sha256.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Which files ---- */

/* More files than this in one record would take longer than the command itself. */
#define MOST_FILES 100000
#define NOT_LISTED SIZE_MAX

static bool ends_with(const char *s, const char *end) {
    size_t length = strlen(s), n = strlen(end);
    return length >= n && strcmp(s + length - n, end) == 0;
}

/* One that is read of every package that is used, and that has the version or changes with it. */
static bool stands_for_package(const char *path) {
    return ends_with(path, "/package.json") || ends_with(path, "/__init__.py");
}

rt_content_way rt_content_way_of(const char *path, bool runs) {
    rt_class class = rt_classify(path);
    if (class == RT_CLASS_DEVICE) return RT_CONTENT_SKIP;
    if (runs) return rt_is_env_file(path) ? RT_CONTENT_SIZE_ONLY : RT_CONTENT_PARTS;
    bool worth = class == RT_CLASS_CONFIG ||
                 (class == RT_CLASS_MANAGED && stands_for_package(path)) ||
                 (class == RT_CLASS_OTHER && strncmp(path, "$PROJECT/", 9) == 0);
    if (rt_holds_secrets(path)) {
        return worth || class == RT_CLASS_MANAGED ? RT_CONTENT_SIZE_ONLY : RT_CONTENT_SKIP;
    }
    return worth ? RT_CONTENT_WHOLE : RT_CONTENT_SKIP;
}

static uint64_t key_of(const char *path) {
    return rt_hash(0, path, strlen(path));
}

bool rt_content_files_add(rt_content_files *files, rt_arena *arena, const char *path,
                          const char *raw, bool runs) {
    uint64_t key = key_of(path);
    rt_content_way way = rt_content_way_of(path, runs);
    size_t *index = rt_map_find(&files->by_path, key);
    if (index) {
        /* It may have been read first and run later. */
        if (*index < files->count && runs) files->list[*index].way = way;
        return true;
    }
    if (way == RT_CONTENT_SKIP || files->count == MOST_FILES) return true;
    if (files->count == files->capacity) {
        size_t bigger = files->capacity ? files->capacity * 2 : 64;
        rt_content_file *list = realloc(files->list, bigger * sizeof *list);
        if (!list) return false;
        files->list = list;
        files->capacity = bigger;
    }
    size_t size = strlen(raw) + 1;
    char *copy = rt_arena_alloc(arena, size);
    if (!copy || !rt_map_add(&files->by_path, key, files->count)) return false;
    memcpy(copy, raw, size);
    rt_content_file new_one = {path, copy, way, false};
    files->list[files->count++] = new_one;
    return true;
}

bool rt_content_files_changed(rt_content_files *files, const char *path) {
    size_t *index = rt_map_add(&files->by_path, key_of(path), NOT_LISTED);
    if (index && *index < files->count) files->list[*index].changed = true;
    return index != NULL;
}

void rt_content_files_free(rt_content_files *files) {
    rt_map_free(&files->by_path);
    free(files->list);
    memset(files, 0, sizeof *files);
}

bool rt_content_source(const char *path, rt_text *out) {
    static const char cache[] = "__pycache__";
    const char *name = path + strlen(path);
    if (!ends_with(path, ".pyc")) return false;
    while (name > path && name[-1] != '/' && name[-1] != '\\') name--;
    size_t before = (size_t)(name - path), n = sizeof cache - 1;
    if (before < n + 1 || strncmp(name - 1 - n, cache, n) != 0) return false;
    size_t length = strcspn(name, ".");
    if (!length) return false;
    rt_text_add(out, path, before - n - 1);
    rt_text_add(out, name, length);
    rt_text_put(out, ".py");
    return true;
}

/* ---- The fingerprint itself ---- */

uint64_t rt_content_amount(uint64_t size, bool whole) {
    const uint64_t parts = RT_CONTENT_PIECES * RT_CONTENT_PIECE;
    return (whole && size <= RT_CONTENT_LARGE) || size <= parts ? size : parts;
}

/* Leaves out each `\r` before a `\n`. `buffer` has room for one more byte in front of `data`. */
static void add_text(rt_sha256 *sha, unsigned char *buffer, size_t size, bool *waiting) {
    const unsigned char *data = buffer + 1;
    size_t n = 0;
    if (*waiting && data[0] != '\n') buffer[n++] = '\r';
    *waiting = false;
    for (size_t i = 0; i < size; i++) {
        if (data[i] == '\r' && i + 1 == size) *waiting = true;
        else if (data[i] != '\r' || data[i + 1] != '\n') buffer[n++] = data[i];
    }
    rt_sha256_add(sha, buffer, n);
}

bool rt_content_fingerprint(rt_content_reader read_at, void *file, uint64_t size, bool whole,
                            char hash[RT_CONTENT_DIGITS + 1]) {
    unsigned char *buffer = malloc(RT_CONTENT_PIECE + 1);
    unsigned char digest[RT_SHA256_SIZE];
    rt_sha256 sha;
    bool ok = buffer != NULL;
    rt_sha256_begin(&sha);
    if (rt_content_amount(size, whole) == size) {
        bool waiting = false;
        for (uint64_t at = 0; ok && at < size; at += RT_CONTENT_PIECE) {
            size_t n = size - at < RT_CONTENT_PIECE ? (size_t)(size - at) : RT_CONTENT_PIECE;
            ok = read_at(file, at, buffer + 1, n);
            if (ok) add_text(&sha, buffer, n, &waiting);
        }
        if (waiting) rt_sha256_add(&sha, "\r", 1);
    } else {
        uint64_t step = (size - RT_CONTENT_PIECE) / (RT_CONTENT_PIECES - 1);
        for (uint64_t i = 0; ok && i < RT_CONTENT_PIECES; i++) {
            uint64_t at = i == RT_CONTENT_PIECES - 1 ? size - RT_CONTENT_PIECE : i * step;
            ok = read_at(file, at, buffer, RT_CONTENT_PIECE);
            if (ok) rt_sha256_add(&sha, buffer, RT_CONTENT_PIECE);
        }
    }
    free(buffer);
    rt_sha256_end(&sha, digest);
    snprintf(hash, RT_CONTENT_DIGITS + 1, "%02x%02x", digest[0], digest[1]);
    return ok;
}
