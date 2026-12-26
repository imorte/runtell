#include "contents.h"

#include "classify.h"

#include <stdlib.h>
#include <string.h>

/* More files than this in one record would take longer than the command itself. */
#define MOST_FILES 20000

bool rt_content_files_add(rt_content_files *files, rt_arena *arena, const char *path,
                          const char *raw, rt_content_use use) {
    uint64_t key = rt_hash(0, path, strlen(path));
    size_t *index = rt_map_find(&files->by_path, key);
    if (!index) {
        if (files->count == MOST_FILES) return true;
        if (files->count == files->capacity) {
            size_t bigger = files->capacity ? files->capacity * 2 : 64;
            rt_content_file *list = realloc(files->list, bigger * sizeof *list);
            if (!list) return false;
            files->list = list;
            files->capacity = bigger;
        }
        size_t size = strlen(raw) + 1;
        char *copy = rt_arena_alloc(arena, size);
        index = copy ? rt_map_add(&files->by_path, key, files->count) : NULL;
        if (!index) return false;
        memcpy(copy, raw, size);
        rt_content_file new_one = {path, copy, false, false};
        files->list[files->count++] = new_one;
    }
    rt_content_file *file = &files->list[*index];
    if (use == RT_CONTENT_RUN) file->runs = true;
    if (use == RT_CONTENT_CHANGED) file->changed = true;
    return true;
}

void rt_content_files_free(rt_content_files *files) {
    rt_map_free(&files->by_path);
    free(files->list);
    memset(files, 0, sizeof *files);
}

/* Node.js reads this one of every package it uses, and it has the version. */
static bool is_package(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash && strcmp(slash, "/package.json") == 0;
}

rt_content_way rt_content_way_of(const rt_content_file *file) {
    if (file->changed) return RT_CONTENT_SKIP;
    rt_class class = rt_classify(file->path);
    if (class == RT_CLASS_DEVICE) return RT_CONTENT_SKIP;
    if (rt_holds_secrets(file->path)) return RT_CONTENT_SIZE_ONLY;
    if (file->runs) return RT_CONTENT_PARTS;
    if (class == RT_CLASS_CONFIG) return RT_CONTENT_WHOLE;
    if (class == RT_CLASS_MANAGED && is_package(file->path)) return RT_CONTENT_WHOLE;
    if (class == RT_CLASS_OTHER && strncmp(file->path, "$PROJECT/", 9) == 0) {
        return RT_CONTENT_WHOLE;
    }
    return RT_CONTENT_SKIP;
}

/*
 * Like FNV-1a, but eight bytes at a time. Part of the record format: it must give the same on
 * every system and in every version. Nobody has a reason to make two files with the same hash.
 */
uint64_t rt_content_hash(uint64_t hash, const void *data, size_t size) {
    const unsigned char *bytes = data;
    for (size_t i = 0; i < size; i += 8) {
        uint64_t word = 0;
        size_t n = size - i < 8 ? size - i : 8;
        for (size_t k = 0; k < n; k++) word |= (uint64_t)bytes[i + k] << (8 * k);
        hash = (hash ^ word) * 0x100000001b3u;
        hash ^= hash >> 32;
    }
    return hash;
}

bool rt_content_fingerprint(rt_content_reader read_at, void *file, uint64_t size, bool whole,
                            uint64_t *hash) {
    unsigned char *buffer = malloc(RT_CONTENT_PIECE);
    bool ok = buffer != NULL;
    *hash = RT_CONTENT_HASH_START;
    if ((whole && size <= RT_CONTENT_LARGE) || size <= RT_CONTENT_PIECES * RT_CONTENT_PIECE) {
        for (uint64_t at = 0; ok && at < size; at += RT_CONTENT_PIECE) {
            size_t n = size - at < RT_CONTENT_PIECE ? (size_t)(size - at) : RT_CONTENT_PIECE;
            ok = read_at(file, at, buffer, n);
            if (ok) *hash = rt_content_hash(*hash, buffer, n);
        }
    } else {
        uint64_t step = (size - RT_CONTENT_PIECE) / (RT_CONTENT_PIECES - 1);
        for (uint64_t i = 0; ok && i < RT_CONTENT_PIECES; i++) {
            uint64_t at = i == RT_CONTENT_PIECES - 1 ? size - RT_CONTENT_PIECE : i * step;
            ok = read_at(file, at, buffer, RT_CONTENT_PIECE);
            if (ok) *hash = rt_content_hash(*hash, buffer, RT_CONTENT_PIECE);
        }
    }
    free(buffer);
    return ok;
}
