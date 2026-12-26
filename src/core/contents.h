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
#include "text.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * How to take the fingerprint of a file. Settings and the files of a project are read
 * completely. Of programs and libraries some parts are enough: two versions differ in more than
 * one place.
 */
typedef enum rt_content_way {
    RT_CONTENT_SKIP,
    RT_CONTENT_SIZE_ONLY, /* it holds secrets */
    RT_CONTENT_PARTS,
    RT_CONTENT_WHOLE
} rt_content_way;

/* `runs`: it is a program or a library. */
rt_content_way rt_content_way_of(const char *path, bool runs);

typedef struct rt_content_file {
    const char *path; /* as in the record */
    const char *raw;  /* as the system knows it */
    rt_content_way way;
    bool changed; /* by the command: what it is like now says nothing about the start */
} rt_content_file;

typedef struct rt_content_files {
    rt_map by_path; /* -> index in `list`, or more than that: not worth a fingerprint */
    rt_content_file *list; /* in order of appearance */
    size_t count;
    size_t capacity;
} rt_content_files;

/* `arena` is for the copy of `raw`; `path` must live as long. False if out of memory. */
bool rt_content_files_add(rt_content_files *files, rt_arena *arena, const char *path,
                          const char *raw, bool runs);

/* The command has written, renamed or deleted this file. */
bool rt_content_files_changed(rt_content_files *files, const char *path);
void rt_content_files_free(rt_content_files *files);

/*
 * Python reads `__pycache__/x.cpython-312.pyc` instead of `x.py` if it can. Appends the path of
 * the source. False if this is not such a file.
 */
bool rt_content_source(const char *path, rt_text *out);

/* ---- The fingerprint itself ---- */

/*
 * The first 16 bits of SHA-256, as hexadecimal digits. That is enough to notice nearly every
 * change, and too little to be sure about a guess of what is in the file.
 */
#define RT_CONTENT_DIGITS 4

/*
 * Of a file that is not read completely: this many pieces, the first and the last among them.
 * The first one has the build number that every system puts into programs.
 */
#define RT_CONTENT_PIECES 8
#define RT_CONTENT_PIECE ((size_t)8 * 1024)

/* Nothing larger is read completely. */
#define RT_CONTENT_LARGE ((uint64_t)16 * 1024 * 1024)

/*
 * Reads a file of this size with `read_at`, which returns false if it cannot fill the buffer.
 * A file that is read completely gets the same fingerprint with line ends of Windows and Unix.
 * False if the fingerprint could not be taken.
 */
typedef bool (*rt_content_reader)(void *file, uint64_t at, void *buffer, size_t size);
bool rt_content_fingerprint(rt_content_reader read_at, void *file, uint64_t size, bool whole,
                            char hash[RT_CONTENT_DIGITS + 1]);

/* How much of a file that is. */
uint64_t rt_content_amount(uint64_t size, bool whole);

#endif
