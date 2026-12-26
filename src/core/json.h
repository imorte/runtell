/*
 * Just enough JSON for the record format: one flat object per line.
 *
 * File names may be any bytes, JSON strings may not. A byte that is not part of
 * valid UTF-8 is written as \udc80..\udcff and turned back into the same byte
 * when read (Python calls this "surrogateescape").
 */
#ifndef RUNTELL_JSON_H
#define RUNTELL_JSON_H

#include "arena.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef enum rt_json_kind {
    RT_JSON_BOOL,
    RT_JSON_INT,
    RT_JSON_STRING,
    RT_JSON_STRINGS, /* array that holds only strings, possibly none */
    RT_JSON_OTHER    /* valid JSON we have no use for */
} rt_json_kind;

typedef struct rt_json_value {
    rt_json_kind kind;
    bool boolean;
    int64_t integer;
    const char *string;
    const char *const *strings; /* NULL-terminated */
} rt_json_value;

#define RT_JSON_MAX_FIELDS 32
#define RT_JSON_SHORT 16 /* length of a short string with its final zero */

/* Zero it before the first line, and use the same one for all lines of a record. */
typedef struct rt_json_object {
    const char *short_strings[64]; /* the same few keys and names are in every line */
    size_t count;
    struct {
        const char *key;
        rt_json_value value;
    } fields[RT_JSON_MAX_FIELDS];
} rt_json_object;

/*
 * Returns NULL on success, otherwise what is wrong with the text. Running out of
 * memory returns rt_json_no_memory (compare the pointer).
 */
extern const char rt_json_no_memory[];
const char *rt_json_parse(const char *text, size_t length, rt_arena *arena, rt_json_object *out);

/* NULL if there is no such key. */
const rt_json_value *rt_json_get(const rt_json_object *object, const char *key);

/* Writes a quoted string. Errors are left for ferror(). */
void rt_json_write_string(FILE *out, const char *s);

#endif
