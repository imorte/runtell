#include "gzip.h"

#include "miniz.h"

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define MAGIC_1 0x1F
#define MAGIC_2 0x8B
#define METHOD_DEFLATE 8
#define UNKNOWN_SYSTEM 255

enum { HAS_CHECKSUM = 2, HAS_EXTRA = 4, HAS_NAME = 8, HAS_COMMENT = 16, RESERVED = 0xE0 };

/* ---- Writing ---- */

/* As much work as level 6 of gzip. A higher one takes far longer and hardly saves anything. */
#define PROBES TDEFL_DEFAULT_MAX_PROBES

struct rt_gzip {
    FILE *out;
    mz_ulong checksum;
    uint32_t size;
    tdefl_compressor compressor;
};

static mz_bool put(const void *data, int length, void *context) {
    FILE *out = context;
    return fwrite(data, 1, (size_t)length, out) == (size_t)length;
}

static void put32(FILE *out, uint32_t value) {
    for (int i = 0; i < 4; i++) putc((int)(value >> (8 * i) & 0xFF), out);
}

rt_gzip *rt_gzip_begin(FILE *out) {
    /* No name and no time: the same record always gives the same file. */
    static const unsigned char header[10] = {MAGIC_1, MAGIC_2, METHOD_DEFLATE, 0, 0, 0, 0, 0, 0,
                                             UNKNOWN_SYSTEM};
    rt_gzip *g = malloc(sizeof *g);
    if (!g) return NULL;
    g->out = out;
    g->checksum = MZ_CRC32_INIT;
    g->size = 0;
    tdefl_init(&g->compressor, put, out, PROBES);
    fwrite(header, 1, sizeof header, out);
    return g;
}

void rt_gzip_write(rt_gzip *g, const char *data, size_t length) {
    g->checksum = mz_crc32(g->checksum, (const unsigned char *)data, length);
    g->size += (uint32_t)length;
    tdefl_compress_buffer(&g->compressor, data, length, TDEFL_NO_FLUSH);
}

void rt_gzip_end(rt_gzip *g) {
    tdefl_compress_buffer(&g->compressor, "", 0, TDEFL_FINISH);
    put32(g->out, (uint32_t)g->checksum);
    put32(g->out, g->size);
    free(g);
}

/* ---- Reading ---- */

typedef enum kind { UNKNOWN, PLAIN, COMPRESSED } kind;

struct rt_source {
    FILE *in;
    kind kind;
    bool ended;
    bool is_cut;

    unsigned char input[RT_GZIP_INPUT_SIZE];
    size_t at;
    size_t filled;
    uint64_t total_in;
    uint64_t total_out;

    /* A file can have several parts. That is what `cat a.gz b.gz` makes, and some tools. */
    bool in_part;
    mz_ulong checksum;
    uint32_t size;
    size_t window_at;
    tinfl_decompressor decompressor;
    unsigned char window[TINFL_LZ_DICT_SIZE]; /* what came out last, it can be referred to */
};

rt_source *rt_source_open(FILE *in) {
    rt_source *s = calloc(1, sizeof *s);
    if (s) s->in = in;
    return s;
}

void rt_source_free(rt_source *s) {
    free(s);
}

bool rt_source_is_cut(const rt_source *s) {
    return s->is_cut;
}

/* False at the end of the file. */
static bool fill(rt_source *s) {
    if (s->at < s->filled) return true;
    s->at = 0;
    s->filled = fread(s->input, 1, sizeof s->input, s->in);
    s->total_in += s->filled;
    return s->filled > 0;
}

static int next_byte(rt_source *s) {
    return fill(s) ? s->input[s->at++] : EOF;
}

static uint32_t next32(rt_source *s) {
    uint32_t value = 0;
    for (int i = 0; i < 4; i++) value |= (uint32_t)(next_byte(s) & 0xFF) << (8 * i);
    return value;
}

static rt_status damaged(rt_error *err) {
    return rt_fail(err, RT_ERR_FORMAT, 0, "the compressed data is damaged");
}

/* The file has ended where it must not. What came out so far is still good. */
static rt_status cut_short(rt_source *s) {
    s->ended = s->is_cut = true;
    return RT_OK;
}

/* The optional header checksum includes every byte before the checksum itself. */
static int header_byte(rt_source *s) {
    if (!fill(s)) return EOF;
    s->checksum = mz_crc32(s->checksum, s->input + s->at, 1);
    return s->input[s->at++];
}

static bool skip_string(rt_source *s) {
    int c;
    do c = header_byte(s);
    while (c != EOF && c != 0);
    return c != EOF;
}

static rt_status begin_part(rt_source *s, rt_error *err) {
    s->checksum = MZ_CRC32_INIT;
    const int first = header_byte(s), second = header_byte(s);
    if (first == MAGIC_1 && second == EOF) return cut_short(s);
    if (first != MAGIC_1 || second != MAGIC_2) {
        return rt_fail(err, RT_ERR_FORMAT, 0, "there is something after the compressed data");
    }
    const int method = header_byte(s), flags = header_byte(s);
    if (flags == EOF) return cut_short(s);
    if (method != METHOD_DEFLATE || (flags & RESERVED)) return damaged(err);
    for (int i = 0; i < 6; i++) { /* time, how it was compressed, and where */
        if (header_byte(s) == EOF) return cut_short(s);
    }
    if (flags & HAS_EXTRA) {
        const int low = header_byte(s), high = header_byte(s);
        if (high == EOF) return cut_short(s);
        for (int left = (high << 8) | low; left; left--) {
            if (header_byte(s) == EOF) return cut_short(s);
        }
    }
    if ((flags & HAS_NAME) && !skip_string(s)) return cut_short(s);
    if ((flags & HAS_COMMENT) && !skip_string(s)) return cut_short(s);
    if (flags & HAS_CHECKSUM) {
        const int low = next_byte(s), high = next_byte(s);
        if (high == EOF) return cut_short(s);
        if ((uint16_t)(high << 8 | low) != (uint16_t)s->checksum) return damaged(err);
    }
    if (!fill(s)) return cut_short(s);
    s->in_part = true;
    s->checksum = MZ_CRC32_INIT;
    s->size = 0;
    s->window_at = 0;
    tinfl_init(&s->decompressor);
    return RT_OK;
}

static rt_status end_part(rt_source *s, rt_error *err) {
    const uint32_t checksum = next32(s), size = next32(s);
    s->in_part = false;
    if (feof(s->in) && !s->filled) return cut_short(s);
    if (checksum != (uint32_t)s->checksum || size != s->size) return damaged(err);
    s->ended = !fill(s);
    return RT_OK;
}

static rt_status decompress(rt_source *s, const char **piece, size_t *length, rt_error *err) {
    size_t in = s->filled - s->at, out = sizeof s->window - s->window_at;
    unsigned char *to = s->window + s->window_at;
    const tinfl_status status = tinfl_decompress(&s->decompressor, s->input + s->at, &in, s->window,
                                                 to, &out, TINFL_FLAG_HAS_MORE_INPUT);
    s->at += in;
    s->window_at = (s->window_at + out) % sizeof s->window;
    s->checksum = mz_crc32(s->checksum, to, out);
    s->size += (uint32_t)out;
    s->total_out += out;
    *piece = (const char *)to;
    *length = out;
    if (s->total_out > RT_GZIP_ALWAYS_ALLOWED && s->total_out / RT_GZIP_MOST_TIMES > s->total_in) {
        return rt_fail(err, RT_ERR_FORMAT, 0,
                       "this gets more than %d times larger when it is unpacked, no record does",
                       RT_GZIP_MOST_TIMES);
    }
    if (status == TINFL_STATUS_DONE) return end_part(s, err);
    if (status == TINFL_STATUS_NEEDS_MORE_INPUT) return fill(s) ? RT_OK : cut_short(s);
    return status == TINFL_STATUS_HAS_MORE_OUTPUT ? RT_OK : damaged(err);
}

rt_status rt_source_read(rt_source *s, const char **piece, size_t *length, rt_error *err) {
    rt_status status = RT_OK;
    *piece = "";
    *length = 0;
    if (s->kind == UNKNOWN) {
        const bool magic = fill(s) && s->filled > 1 && s->input[0] == MAGIC_1 &&
                           s->input[1] == MAGIC_2;
        s->kind = magic ? COMPRESSED : PLAIN;
    }
    while (status == RT_OK && !s->ended && !*length) {
        if (s->kind == COMPRESSED) {
            status = s->in_part ? decompress(s, piece, length, err) : begin_part(s, err);
        } else if (fill(s)) {
            *piece = (const char *)s->input + s->at;
            *length = s->filled - s->at;
            s->at = s->filled;
        } else {
            s->ended = true;
        }
    }
    if (ferror(s->in)) {
        return rt_fail(err, RT_ERR_IO, 0, "cannot read the record: %s", strerror(errno));
    }
    return status;
}
