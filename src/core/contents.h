/*
 * Which files are worth a fingerprint, so that two records can tell whether a file with the
 * same path was the same file: programs, libraries, settings and what belongs to the project.
 *
 * Decides by names alone. Reading the files is up to the caller.
 */
#ifndef RUNTELL_CONTENTS_H
#define RUNTELL_CONTENTS_H

#include "arena.h"
#include "map.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum rt_content_use {
    RT_CONTENT_READ,
    RT_CONTENT_RUN,    /* a program or a library */
    RT_CONTENT_CHANGED /* by the command: what it is like now says nothing about the start */
} rt_content_use;

typedef struct rt_content_file {
    const char *path; /* as in the record */
    const char *raw;  /* as the system knows it */
    bool runs;
    bool changed;
} rt_content_file;

typedef struct rt_content_files {
    rt_map by_path;
    rt_content_file *list; /* in order of appearance */
    size_t count;
    size_t capacity;
} rt_content_files;

/* `arena` is for the copy of `raw`; `path` must live as long. False if out of memory. */
bool rt_content_files_add(rt_content_files *files, rt_arena *arena, const char *path,
                          const char *raw, rt_content_use use);
void rt_content_files_free(rt_content_files *files);

/*
 * How to take the fingerprint of a file. Settings and the files of a project are read
 * completely. Of large programs and libraries some parts are enough: two versions differ in
 * more than one place.
 */
typedef enum rt_content_way {
    RT_CONTENT_SKIP,
    RT_CONTENT_SIZE_ONLY, /* it holds secrets, and passwords could be tried against a hash */
    RT_CONTENT_PARTS,
    RT_CONTENT_WHOLE
} rt_content_way;

rt_content_way rt_content_way_of(const rt_content_file *file);

/* ---- The fingerprint itself ---- */

/* Of a file that is not read completely: this many pieces, the first and the last among them. */
#define RT_CONTENT_PIECES 16
#define RT_CONTENT_PIECE ((size_t)16 * 1024)

/* Nothing larger is read completely. */
#define RT_CONTENT_LARGE ((uint64_t)16 * 1024 * 1024)

/*
 * Reads a file of this size with `read_at`, which returns false if it cannot fill the buffer.
 * False if the fingerprint could not be taken.
 */
typedef bool (*rt_content_reader)(void *file, uint64_t at, void *buffer, size_t size);
bool rt_content_fingerprint(rt_content_reader read_at, void *file, uint64_t size, bool whole,
                            uint64_t *hash);

#define RT_CONTENT_HASH_START 0xcbf29ce484222325u
uint64_t rt_content_hash(uint64_t hash, const void *data, size_t size);

#endif
