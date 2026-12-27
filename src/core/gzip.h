/*
 * Compressed records, as gzip makes them (RFC 1952). miniz knows what is inside; the header, the
 * checksum and the limits are here.
 */
#ifndef RUNTELL_GZIP_H
#define RUNTELL_GZIP_H

#include "runtell/error.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

/* ---- Writing ---- */

typedef struct rt_gzip rt_gzip;

/* NULL if there is no memory. Errors of `out` are left for ferror(). */
rt_gzip *rt_gzip_begin(FILE *out);
void rt_gzip_write(rt_gzip *g, const char *data, size_t length);

/* Writes the rest and frees `g`. */
void rt_gzip_end(rt_gzip *g);

/* ---- Reading ---- */

/* A file that may be compressed. That shows in its first bytes; its name does not matter. */
typedef struct rt_source rt_source;

/*
 * Records get 10 to 40 times smaller, and even with the same long path in every line not more than
 * 200 times. A small file that turns out to be huge could fill the memory, so from this size on it
 * may not be more than so many times larger. In tests everything is smaller, and is cut into as
 * many pieces as possible.
 */
#ifdef RT_SMALL_PIECES
#define RT_GZIP_ALWAYS_ALLOWED ((size_t)1024 * 1024)
#define RT_GZIP_INPUT_SIZE 3
#else
#define RT_GZIP_ALWAYS_ALLOWED ((size_t)256 * 1024 * 1024)
#define RT_GZIP_INPUT_SIZE ((size_t)64 * 1024)
#endif
#define RT_GZIP_MOST_TIMES 500

/* NULL if there is no memory. */
rt_source *rt_source_open(FILE *in);

/* Gives the next piece, which is valid until the next call. After the last one it is empty. */
rt_status rt_source_read(rt_source *s, const char **piece, size_t *length, rt_error *err);

/* After the last piece: whether the compressed data ended too early. */
bool rt_source_is_cut(const rt_source *s);
void rt_source_free(rt_source *s);

#endif
