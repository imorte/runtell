#include "runtell/record.h"

#include "arena.h"
#include "json.h"
#include "writer.h"

#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

/*
 * A longer line is not something Runtell wrote. The longest ones hold the arguments of a program:
 * Linux allows 6 MiB of them, and a byte that is not UTF-8 takes six characters.
 */
#define MAX_LINE ((size_t)64 * 1024 * 1024)

/* ---- Writing ---- */

static void put_string(rt_text *out, const char *key, const char *value) {
    if (!value) return;
    rt_text_format(out, ",\"%s\":", key);
    rt_json_write_string(out, value);
}

static void put_strings(rt_text *out, const char *key, const char *const *list) {
    if (!list) return;
    rt_text_format(out, ",\"%s\":[", key);
    for (size_t i = 0; list[i]; i++) {
        if (i) rt_text_putc(out, ',');
        rt_json_write_string(out, list[i]);
    }
    rt_text_putc(out, ']');
}

static void put_parts(rt_text *out, const char *key, unsigned parts) {
    const char *names[6];
    size_t n = 0;
    for (unsigned bit = 1; bit <= RT_LOST_ARGUMENTS; bit <<= 1) {
        if (parts & bit) names[n++] = rt_lost_name((rt_lost)bit);
    }
    names[n] = NULL;
    put_strings(out, key, names);
}

/* Lines are written many at a time. */
#define ENOUGH ((size_t)64 * 1024)

static rt_status write_text(rt_writer *w, rt_error *err) {
    struct rt_writer_buffer *b = w->buffer;
    if (b->text.failed) return rt_fail(err, RT_ERR_NOMEM, 0, "%s", rt_json_no_memory);
    if (b->gzip) rt_gzip_write(b->gzip, rt_text_string(&b->text), b->text.length);
    else fwrite(rt_text_string(&b->text), 1, b->text.length, b->out);
    rt_text_clear(&b->text);
    if (!ferror(b->out)) return RT_OK;
    return rt_fail(err, RT_ERR_IO, 0, "cannot write the record: %s", strerror(errno));
}

static rt_status finish_line(rt_writer *w, rt_error *err) {
    rt_text *text = &w->buffer->text;
    rt_text_put(text, "}\n");
    return text->failed || text->length >= ENOUGH ? write_text(w, err) : RT_OK;
}

rt_status rt_writer_begin(rt_writer *w, FILE *file, bool compressed, const rt_header *h,
                          rt_error *err) {
    w->events = 0;
    w->buffer = calloc(1, sizeof *w->buffer);
    if (w->buffer) w->buffer->out = file;
    if (w->buffer && compressed) w->buffer->gzip = rt_gzip_begin(file);
    /* Room for a long line, too: later there may be no memory, and the events count all the same. */
    if (!w->buffer || (compressed && !w->buffer->gzip) ||
        !rt_text_reserve(&w->buffer->text, 2 * ENOUGH)) {
        return rt_fail(err, RT_ERR_NOMEM, 0, "%s", rt_json_no_memory);
    }
    rt_text *out = &w->buffer->text;
    rt_text_format(out, "{\"type\":\"header\",\"format\":%d", RT_FORMAT_VERSION);
    put_string(out, "tool", h->tool);
    put_string(out, "os", h->os);
    put_string(out, "arch", h->arch);
    put_string(out, "started", h->started);
    put_string(out, "cwd", h->cwd);
    put_strings(out, "argv", h->argv);
    put_parts(out, "watched", h->watched);
    return finish_line(w, err);
}

rt_status rt_writer_event(rt_writer *w, const rt_event *e, rt_error *err) {
    rt_text *out = &w->buffer->text;
    rt_text_format(out, "{\"type\":\"%s\",\"proc\":%" PRIu64 ",\"t\":%" PRIu64,
                   rt_event_type_name(e->type), e->proc, e->time_us);
    switch (e->type) {
    case RT_EVENT_PROCESS:
        rt_text_format(out, ",\"parent\":%" PRIu64, e->u.process.parent);
        put_string(out, "path", e->u.process.path);
        put_strings(out, "argv", e->u.process.argv);
        put_string(out, "script", e->u.process.script);
        put_strings(out, "env", e->u.process.env);
        if (e->u.process.same_env) rt_text_put(out, ",\"same_env\":true");
        break;
    case RT_EVENT_EXIT:
        rt_text_format(out, ",\"code\":%" PRId64, e->u.exit.code);
        put_string(out, "signal", e->u.exit.signal);
        break;
    case RT_EVENT_FILE:
        put_string(out, "op", rt_file_op_name(e->u.file.op));
        put_string(out, "result", rt_result_name(e->u.file.result));
        put_string(out, "path", e->u.file.path);
        put_string(out, "to", e->u.file.to);
        if (e->u.file.existed != RT_EXISTED_UNKNOWN) {
            rt_text_format(out, ",\"existed\":%s",
                           e->u.file.existed == RT_EXISTED_YES ? "true" : "false");
        }
        break;
    case RT_EVENT_NET:
        put_string(out, "op", rt_net_op_name(e->u.net.op));
        if (e->u.net.op != RT_NET_RESOLVE) {
            put_string(out, "proto", rt_net_proto_name(e->u.net.proto));
        }
        put_string(out, "result", rt_result_name(e->u.net.result));
        put_string(out, "host", e->u.net.host);
        put_string(out, "addr", e->u.net.addr);
        put_strings(out, "addrs", e->u.net.addrs);
        if (e->u.net.port) rt_text_format(out, ",\"port\":%d", e->u.net.port);
        break;
    case RT_EVENT_ENV:
        put_string(out, "name", e->u.env.name);
        rt_text_format(out, ",\"set\":%s", e->u.env.is_set ? "true" : "false");
        put_string(out, "value", e->u.env.value);
        break;
    case RT_EVENT_GAP:
        put_string(out, "reason", rt_gap_reason_name(e->u.gap.reason));
        put_parts(out, "lost", e->u.gap.lost);
        put_string(out, "what", e->u.gap.what);
        break;
    }
    w->events++;
    return finish_line(w, err);
}

rt_status rt_writer_content(rt_writer *w, const rt_content *content, rt_error *err) {
    rt_text *out = &w->buffer->text;
    rt_text_put(out, "{\"type\":\"content\"");
    put_string(out, "path", content->path);
    rt_text_format(out, ",\"size\":%" PRIu64, content->size);
    put_string(out, "hash", content->hash);
    w->events++;
    return finish_line(w, err);
}

rt_status rt_writer_end(rt_writer *w, int64_t code, const char *signal, rt_error *err) {
    rt_text *out = &w->buffer->text;
    rt_text_format(out, "{\"type\":\"end\",\"events\":%" PRIu64 ",\"code\":%" PRId64, w->events,
                   code);
    put_string(out, "signal", signal);
    return finish_line(w, err);
}

rt_status rt_writer_close(rt_writer *w, rt_error *err) {
    struct rt_writer_buffer *b = w->buffer;
    if (!b) return RT_OK;
    rt_status status = write_text(w, err);
    if (b->gzip) rt_gzip_end(b->gzip);
    if (status == RT_OK && (fflush(b->out) != 0 || ferror(b->out))) {
        status = rt_fail(err, RT_ERR_IO, 0, "cannot write the record: %s", strerror(errno));
    }
    rt_text_free(&b->text);
    free(b);
    w->buffer = NULL;
    return status;
}

/* ---- Reading ---- */

typedef struct reader {
    rt_record *record;
    rt_arena arena;
    size_t capacity;
    size_t content_capacity;
    size_t line;
    bool has_header;
    bool has_end;
    rt_error *err;

    /* The object being decoded and the first thing found wrong with it. */
    rt_json_object object;
    const char *bad_field;
} reader;

static const rt_json_value *field(reader *r, const char *key, rt_json_kind kind, bool required) {
    const rt_json_value *v = rt_json_get(&r->object, key);
    if (v && v->kind == kind) return v;
    if ((v || required) && !r->bad_field) r->bad_field = key;
    return NULL;
}

static const char *string_field(reader *r, const char *key, bool required) {
    const rt_json_value *v = field(r, key, RT_JSON_STRING, required);
    return v ? v->string : NULL;
}

static const char *const *strings_field(reader *r, const char *key, bool required) {
    const rt_json_value *v = field(r, key, RT_JSON_STRINGS, required);
    return v ? v->strings : NULL;
}

static bool bool_field(reader *r, const char *key, bool required) {
    const rt_json_value *v = field(r, key, RT_JSON_BOOL, required);
    return v && v->boolean;
}

static int64_t int_field(reader *r, const char *key, bool required, int64_t min, int64_t max) {
    const rt_json_value *v = field(r, key, RT_JSON_INT, required);
    if (!v) return min > 0 ? min : 0;
    if (v->integer < min || v->integer > max) {
        if (!r->bad_field) r->bad_field = key;
        return min;
    }
    return v->integer;
}

static rt_status check_fields(reader *r) {
    if (!r->bad_field) return RT_OK;
    return rt_fail(r->err, RT_ERR_FORMAT, r->line, "field \"%s\" is missing or wrong", r->bad_field);
}

/* False if there is a part this version does not know. */
static bool parts_field(reader *r, const char *key, unsigned *parts) {
    const char *const *names = strings_field(r, key, true);
    bool known = true;
    for (size_t i = 0; names && names[i]; i++) {
        rt_lost bit;
        if (rt_lost_from_name(names[i], &bit)) *parts |= (unsigned)bit;
        else known = false;
    }
    return known;
}

static rt_status read_header(reader *r) {
    rt_header *h = &r->record->header;
    const rt_json_value *format = field(r, "format", RT_JSON_INT, true);
    if (format && format->integer > RT_FORMAT_VERSION) {
        return rt_fail(r->err, RT_ERR_VERSION, r->line,
                       "the record was made by a newer Runtell (format %" PRId64 ", this one reads %d)",
                       format->integer, RT_FORMAT_VERSION);
    }
    if (format && format->integer == 1) {
        return rt_fail(r->err, RT_ERR_VERSION, r->line,
                       "the record was made by Runtell 0.1, whose format is not read any more");
    }
    h->format = (int)int_field(r, "format", true, RT_FORMAT_VERSION, RT_FORMAT_VERSION);
    h->tool = string_field(r, "tool", true);
    h->os = string_field(r, "os", true);
    h->arch = string_field(r, "arch", true);
    h->started = string_field(r, "started", true);
    h->cwd = string_field(r, "cwd", true);
    h->argv = strings_field(r, "argv", true);
    if (h->argv && !h->argv[0]) r->bad_field = "argv";
    parts_field(r, "watched", &h->watched);
    r->has_header = true;
    return check_fields(r);
}

/*
 * Names this version does not know come from a newer Runtell with the same format
 * number. Such events are skipped and counted, not treated as damage, whatever other
 * fields they have or do not have.
 */
#define KNOWN(r, key, from_name, out) \
    known_name(string_field(r, key, true), from_name(name_or_empty(r, key), out), &known)

static const char *name_or_empty(reader *r, const char *key) {
    const char *name = string_field(r, key, true);
    return name ? name : "";
}

static void known_name(const char *name, bool found, bool *known) {
    if (name && !found) *known = false;
}

/* `list` has room for one more afterwards. */
static bool reserve(void **list, size_t count, size_t *capacity, size_t size) {
    if (count < *capacity) return true;
    size_t bigger = *capacity ? *capacity * 2 : 256;
    void *new_list = bigger <= SIZE_MAX / size ? realloc(*list, bigger * size) : NULL;
    if (!new_list) return false;
    *list = new_list;
    *capacity = bigger;
    return true;
}

static rt_status read_content(reader *r) {
    rt_record *record = r->record;
    rt_content content;
    content.path = string_field(r, "path", true);
    content.size = (uint64_t)int_field(r, "size", true, 0, INT64_MAX);
    content.hash = string_field(r, "hash", false);
    rt_status status = check_fields(r);
    if (status != RT_OK) return status;
    void *list = record->contents;
    if (!reserve(&list, record->content_count, &r->content_capacity, sizeof content)) {
        return rt_fail(r->err, RT_ERR_NOMEM, r->line, "%s", rt_json_no_memory);
    }
    record->contents = list;
    record->contents[record->content_count++] = content;
    return RT_OK;
}

static rt_status read_event(reader *r, const char *type_name) {
    rt_event e;
    bool known = true;
    memset(&e, 0, sizeof e);
    if (!rt_event_type_from_name(type_name, &e.type)) {
        r->record->skipped++;
        return RT_OK;
    }
    e.proc = (uint64_t)int_field(r, "proc", true, 1, INT64_MAX);
    e.time_us = (uint64_t)int_field(r, "t", true, 0, INT64_MAX);

    switch (e.type) {
    case RT_EVENT_PROCESS:
        e.u.process.parent = (uint64_t)int_field(r, "parent", true, 0, INT64_MAX);
        e.u.process.path = string_field(r, "path", true);
        e.u.process.argv = strings_field(r, "argv", false);
        e.u.process.script = string_field(r, "script", false);
        e.u.process.env = strings_field(r, "env", false);
        e.u.process.same_env = bool_field(r, "same_env", false) && !e.u.process.env;
        break;
    case RT_EVENT_EXIT:
        e.u.exit.code = int_field(r, "code", true, INT64_MIN, INT64_MAX);
        e.u.exit.signal = string_field(r, "signal", false);
        break;
    case RT_EVENT_FILE: {
        const rt_json_value *existed = field(r, "existed", RT_JSON_BOOL, false);
        KNOWN(r, "op", rt_file_op_from_name, &e.u.file.op);
        KNOWN(r, "result", rt_result_from_name, &e.u.file.result);
        if (!rt_result_fits(e.type, e.u.file.result)) known = false;
        e.u.file.path = string_field(r, "path", true);
        e.u.file.to = string_field(r, "to", known && e.u.file.op == RT_FILE_RENAME);
        if (existed) e.u.file.existed = existed->boolean ? RT_EXISTED_YES : RT_EXISTED_NO;
        break;
    }
    case RT_EVENT_NET:
        KNOWN(r, "op", rt_net_op_from_name, &e.u.net.op);
        if (known && e.u.net.op != RT_NET_RESOLVE) {
            KNOWN(r, "proto", rt_net_proto_from_name, &e.u.net.proto);
        }
        KNOWN(r, "result", rt_result_from_name, &e.u.net.result);
        e.u.net.host = string_field(r, "host", known && e.u.net.op == RT_NET_RESOLVE);
        e.u.net.addr = string_field(r, "addr", false);
        e.u.net.addrs = strings_field(r, "addrs", false);
        e.u.net.port = (int)int_field(r, "port", false, 0, 65535);
        break;
    case RT_EVENT_ENV:
        e.u.env.name = string_field(r, "name", true);
        e.u.env.is_set = bool_field(r, "set", true);
        e.u.env.value = string_field(r, "value", false);
        break;
    case RT_EVENT_GAP:
        /* That something is missing counts more than why, so this is kept if at all possible. */
        string_field(r, "reason", true);
        if (!rt_gap_reason_from_name(name_or_empty(r, "reason"), &e.u.gap.reason)) {
            e.u.gap.reason = RT_GAP_OTHER;
        }
        known = parts_field(r, "lost", &e.u.gap.lost) || e.u.gap.lost;
        if (known && !e.u.gap.lost && !r->bad_field) r->bad_field = "lost";
        e.u.gap.what = string_field(r, "what", false);
        break;
    }

    if (!known) {
        r->record->skipped++;
        return RT_OK;
    }
    rt_status status = check_fields(r);
    if (status != RT_OK) return status;
    void *events = r->record->events;
    if (!reserve(&events, r->record->count, &r->capacity, sizeof e)) {
        return rt_fail(r->err, RT_ERR_NOMEM, r->line, "%s", rt_json_no_memory);
    }
    r->record->events = events;
    r->record->events[r->record->count++] = e;
    return RT_OK;
}

static rt_status read_end(reader *r) {
    rt_record *record = r->record;
    int64_t events = int_field(r, "events", true, 0, INT64_MAX);
    record->code = int_field(r, "code", true, INT64_MIN, INT64_MAX);
    record->signal = string_field(r, "signal", false);
    record->complete = (uint64_t)events ==
                       (uint64_t)record->count + record->content_count + record->skipped;
    r->has_end = true;
    return check_fields(r);
}

static rt_status read_line(reader *r, const char *text, size_t length) {
    r->line++;
    if (r->has_end) return rt_fail(r->err, RT_ERR_FORMAT, r->line, "there is text after the end");

    const char *problem = rt_json_parse(text, length, &r->arena, &r->object);
    if (problem == rt_json_no_memory) return rt_fail(r->err, RT_ERR_NOMEM, r->line, "%s", problem);
    if (problem) return rt_fail(r->err, RT_ERR_FORMAT, r->line, "%s", problem);

    r->bad_field = NULL;
    const char *type = string_field(r, "type", true);
    if (!type) return check_fields(r);
    bool is_header = strcmp(type, "header") == 0;
    if (is_header == r->has_header) {
        return rt_fail(r->err, RT_ERR_FORMAT, r->line,
                       is_header ? "there is a second header" : "this is not a Runtell record");
    }
    if (is_header) return read_header(r);
    if (strcmp(type, "end") == 0) return read_end(r);
    if (strcmp(type, "content") == 0) return read_content(r);
    return read_event(r, type);
}

static void reader_begin(reader *r, rt_record *out, rt_error *err) {
    memset(out, 0, sizeof *out);
    memset(r, 0, sizeof *r);
    r->record = out;
    r->err = err;
}

static rt_status reader_finish(reader *r, rt_status status) {
    if (status == RT_OK && !r->has_header) {
        status = rt_fail(r->err, RT_ERR_FORMAT, 0, "the record is empty");
    }
    r->record->memory = r->arena.head;
    if (status != RT_OK) rt_record_free(r->record);
    return status;
}

/*
 * A last line without a newline was cut off while being written. If it cannot be
 * read, the rest of the record is still good.
 */
static rt_status read_last_line(reader *r, const char *text, size_t length) {
    rt_error ignored;
    rt_error *err = r->err;
    if (length == 0) return RT_OK;
    if (!r->has_header) return read_line(r, text, length);
    r->err = &ignored;
    rt_status status = read_line(r, text, length);
    r->err = err;
    if (status == RT_ERR_NOMEM) return rt_fail(err, status, r->line, "%s", rt_json_no_memory);
    if (status != RT_OK) r->record->complete = false;
    return RT_OK;
}

rt_status rt_record_parse(const char *text, size_t length, rt_record *out, rt_error *err) {
    reader r;
    rt_status status = RT_OK;
    const char *end = text + length;
    reader_begin(&r, out, err);
    while (status == RT_OK && text < end) {
        const char *newline = memchr(text, '\n', (size_t)(end - text));
        const size_t size = (size_t)((newline ? newline : end) - text);
        if (size > MAX_LINE) {
            status = rt_fail(err, RT_ERR_FORMAT, r.line + 1, "the line is too long");
            break;
        }
        if (!newline) {
            status = read_last_line(&r, text, size);
            break;
        }
        status = read_line(&r, text, size);
        text = newline + 1;
    }
    return reader_finish(&r, status);
}

/* `rest` is the beginning of a line whose end was not in the pieces so far. */
static rt_status read_piece(reader *r, rt_text *rest, const char *piece, size_t length) {
    const char *end = piece + length;
    rt_status status = RT_OK;
    while (status == RT_OK && piece < end) {
        const char *newline = memchr(piece, '\n', (size_t)(end - piece));
        const size_t more = (size_t)((newline ? newline : end) - piece);
        if (more > MAX_LINE - rest->length) {
            return rt_fail(r->err, RT_ERR_FORMAT, r->line + 1, "the line is too long");
        }
        if (newline && !rest->length) {
            status = read_line(r, piece, more);
        } else {
            rt_text_add(rest, piece, more);
            if (rest->failed) {
                return rt_fail(r->err, RT_ERR_NOMEM, r->line + 1, "%s", rt_json_no_memory);
            }
            if (newline) {
                status = read_line(r, rest->data, rest->length);
                rt_text_clear(rest);
            }
        }
        piece += more + (newline != NULL);
    }
    return status;
}

rt_status rt_record_read(FILE *in, rt_record *out, rt_error *err) {
    reader r;
    rt_text rest = {0};
    rt_status status = RT_OK;
    rt_source *source = rt_source_open(in);
    reader_begin(&r, out, err);
    if (!source) return rt_fail(err, RT_ERR_NOMEM, 0, "%s", rt_json_no_memory);
    for (size_t length = 1; status == RT_OK && length;) {
        const char *piece;
        status = rt_source_read(source, &piece, &length, err);
        if (status == RT_OK) status = read_piece(&r, &rest, piece, length);
    }
    if (status == RT_OK) status = read_last_line(&r, rt_text_string(&rest), rest.length);
    if (rt_source_is_cut(source)) out->complete = false;
    rt_text_free(&rest);
    rt_source_free(source);
    return reader_finish(&r, status);
}

void rt_record_free(rt_record *record) {
    rt_arena arena = {record->memory};
    rt_arena_free(&arena);
    free(record->events);
    free(record->contents);
    memset(record, 0, sizeof *record);
}
