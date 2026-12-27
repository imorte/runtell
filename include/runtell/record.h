/*
 * A record is everything one run produced, stored as JSON Lines.
 * The format itself is described in docs/format.md.
 */
#ifndef RUNTELL_RECORD_H
#define RUNTELL_RECORD_H

#include "runtell/error.h"
#include "runtell/event.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#define RT_FORMAT_VERSION 2

typedef struct rt_header {
    int format;              /* RT_FORMAT_VERSION; the writer ignores this field */
    const char *tool;        /* Runtell version that made the record */
    const char *os;          /* "macos", "linux" or "windows" */
    const char *arch;        /* "arm64" or "x86_64" */
    const char *started;     /* UTC, ISO 8601 */
    unsigned watched;        /* rt_lost bits, see rt_observer */
    const char *cwd;
    const char *const *argv; /* NULL-terminated, at least one element */
} rt_header;

/* What a file was like that programs have read or run, right after the command had ended. */
typedef struct rt_content {
    const char *path; /* as in the events */
    uint64_t size;
    const char *hash; /* hexadecimal digits, or NULL: it can hold secrets, or was too much */
} rt_content;

/* ---- Writing ---- */

struct rt_writer_buffer;

typedef struct rt_writer {
    struct rt_writer_buffer *buffer;
    uint64_t events;
} rt_writer;

/*
 * `out` must be open in binary mode and stays owned by the caller. After this rt_writer_close has
 * to follow, also if something fails.
 */
rt_status rt_writer_begin(rt_writer *w, FILE *out, bool compressed, const rt_header *header,
                          rt_error *err);
rt_status rt_writer_event(rt_writer *w, const rt_event *event, rt_error *err);

/* After the last event. */
rt_status rt_writer_content(rt_writer *w, const rt_content *content, rt_error *err);

/* Without this last line the record counts as cut short. */
rt_status rt_writer_end(rt_writer *w, int64_t code, const char *signal, rt_error *err);

/* Nothing is sure to be in the file before this. Flushes `out`. */
rt_status rt_writer_close(rt_writer *w, rt_error *err);

/* ---- Reading ---- */

struct rt_arena_chunk;

typedef struct rt_record {
    rt_header header;
    rt_event *events;
    size_t count;

    rt_content *contents;
    size_t content_count;

    /* Events of a type or kind this version does not know. They were left out. */
    size_t skipped;

    /* False if the record was cut short; then there is no code and no signal. */
    bool complete;
    int64_t code;
    const char *signal; /* like rt_event.u.exit.signal */

    struct rt_arena_chunk *memory; /* owns every string above */
} rt_record;

/*
 * On success the caller frees `out` with rt_record_free. On failure `out` is
 * already empty; freeing it again does no harm. A file can be compressed, a text cannot.
 */
rt_status rt_record_read(FILE *in, rt_record *out, rt_error *err);
rt_status rt_record_parse(const char *text, size_t length, rt_record *out, rt_error *err);
void rt_record_free(rt_record *record);

#endif
