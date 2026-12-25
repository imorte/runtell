/*
 * The observed program can scribble over a segment, so nothing in it is trusted.
 */
#include "segment.h"
#include "segment_layout.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dirent.h>
#endif

typedef struct item {
    uint64_t time_us;
    size_t order; /* keeps events with the same time in the order they were read */
    const char *payload;
    size_t size;
} item;

typedef struct replay {
    item *items;
    size_t count;
    size_t capacity;
    char **buffers;
    size_t buffer_count;
    bool lost;
} replay;

/* ---- Decoding ---- */

typedef struct decoder {
    const char *p;
    size_t left;
    bool bad;
} decoder;

static const char *take(decoder *d, size_t n) {
    const char *p = d->p;
    if (d->bad || n > d->left) {
        d->bad = true;
        return NULL;
    }
    d->p += n;
    d->left -= n;
    return p;
}

static uint32_t take_u32(decoder *d) {
    uint32_t v = 0;
    const char *p = take(d, sizeof v);
    if (p) memcpy(&v, p, sizeof v);
    return v;
}

static uint64_t take_u64(decoder *d) {
    uint64_t v = 0;
    const char *p = take(d, sizeof v);
    if (p) memcpy(&v, p, sizeof v);
    return v;
}

static const char *take_string(decoder *d, bool required) {
    uint32_t n = take_u32(d);
    const char *s = n ? take(d, n) : NULL;
    if (s && memchr(s, '\0', n) != s + n - 1) d->bad = true;
    if (!s && required) d->bad = true;
    return s;
}

/* Allocates the list, not the strings. */
static const char **take_strings(decoder *d) {
    uint32_t n = take_u32(d);
    if (n == 0 || d->bad) return NULL;
    n--;
    if (n > d->left / sizeof(uint32_t)) { /* every string has a length field */
        d->bad = true;
        return NULL;
    }
    const char **list = malloc(((size_t)n + 1) * sizeof *list);
    if (!list) {
        d->bad = true;
        return NULL;
    }
    for (uint32_t i = 0; i < n; i++) list[i] = take_string(d, true);
    list[n] = NULL;
    return list;
}

/* On success the caller frees *argv, which may be NULL. */
static bool decode(const item *it, rt_event *ev, const char ***argv) {
    decoder d = {it->payload, it->size, false};
    bool known = true;
    memset(ev, 0, sizeof *ev);
    *argv = NULL;
    ev->type = (rt_event_type)take_u32(&d);
    ev->proc = take_u64(&d);
    ev->time_us = take_u64(&d);
    if (d.bad || !rt_event_type_name(ev->type) || ev->proc == 0) return false;
    switch (ev->type) {
    case RT_EVENT_PROCESS:
        ev->u.process.parent = take_u64(&d);
        ev->u.process.path = take_string(&d, true);
        *argv = take_strings(&d);
        ev->u.process.argv = *argv;
        break;
    case RT_EVENT_EXIT:
        ev->u.exit.code = (int64_t)take_u64(&d);
        ev->u.exit.signal = (int)take_u32(&d);
        break;
    case RT_EVENT_FILE:
        ev->u.file.op = (rt_file_op)take_u32(&d);
        ev->u.file.result = (rt_result)take_u32(&d);
        ev->u.file.path = take_string(&d, true);
        ev->u.file.to = take_string(&d, ev->u.file.op == RT_FILE_RENAME);
        known = rt_file_op_name(ev->u.file.op) && rt_result_name(ev->u.file.result);
        break;
    case RT_EVENT_NET:
        ev->u.net.op = (rt_net_op)take_u32(&d);
        ev->u.net.proto = (rt_net_proto)take_u32(&d);
        ev->u.net.result = (rt_result)take_u32(&d);
        ev->u.net.port = (int)take_u32(&d);
        ev->u.net.host = take_string(&d, false);
        ev->u.net.addr = take_string(&d, false);
        known = rt_net_op_name(ev->u.net.op) && rt_net_proto_name(ev->u.net.proto) &&
                rt_result_name(ev->u.net.result) && ev->u.net.port >= 0 && ev->u.net.port <= 65535;
        break;
    case RT_EVENT_ENV:
        ev->u.env.is_set = take_u32(&d) != 0;
        ev->u.env.name = take_string(&d, true);
        ev->u.env.value = take_string(&d, false);
        break;
    case RT_EVENT_GAP:
        ev->u.gap.reason = (rt_gap_reason)take_u32(&d);
        ev->u.gap.lost = take_u32(&d);
        ev->u.gap.what = take_string(&d, false);
        known = rt_gap_reason_name(ev->u.gap.reason) && ev->u.gap.lost != 0 &&
                ev->u.gap.lost < 2u * RT_LOST_CHILDREN;
        break;
    }
    if (d.bad || !known) {
        free((void *)*argv);
        *argv = NULL;
        return false;
    }
    return true;
}

/* ---- Collecting ---- */

static bool add_item(replay *r, const char *payload, size_t size) {
    if (size < sizeof(uint32_t) + 2 * sizeof(uint64_t)) {
        r->lost = true;
        return true;
    }
    if (r->count == r->capacity) {
        size_t bigger = r->capacity ? r->capacity * 2 : 1024;
        item *items = realloc(r->items, bigger * sizeof *items);
        if (!items) return false;
        r->items = items;
        r->capacity = bigger;
    }
    item *it = &r->items[r->count];
    memcpy(&it->time_us, payload + sizeof(uint32_t) + sizeof(uint64_t), sizeof it->time_us);
    it->order = r->count++;
    it->payload = payload;
    it->size = size;
    return true;
}

static bool add_segment(replay *r, const char *data, uint32_t used) {
    uint32_t at = RT_SEGMENT_HEADER;
    while (at < used) {
        uint32_t head[2] = {0, 0}; /* size, ready */
        if (used - at >= RT_RECORD_HEADER) memcpy(head, data + at, sizeof head);
        if (head[0] < RT_RECORD_HEADER || head[0] % 8 || head[0] > used - at) {
            r->lost = true; /* no way to find the next record */
            return true;
        }
        if (head[1] != RT_RECORD_READY) {
            r->lost = true;
        } else if (!add_item(r, data + at + RT_RECORD_HEADER, head[0] - RT_RECORD_HEADER)) {
            return false;
        }
        at += head[0];
    }
    return true;
}

/* Reads only the used part: a segment is mostly empty for a short program. */
static rt_status read_segment(replay *r, FILE *f, const char *name, rt_error *err) {
    uint32_t used = 0;
    if (fread(&used, sizeof used, 1, f) != 1) used = 0;
    if (used == 0) {
        if (ferror(f)) return rt_fail(err, RT_ERR_IO, 0, "cannot read %s", name);
        return RT_OK; /* mapped but never written */
    }
    if (used < RT_SEGMENT_HEADER || used > RT_SEGMENT_SIZE) {
        r->lost = true;
        return RT_OK;
    }
    char **buffers = realloc(r->buffers, (r->buffer_count + 1) * sizeof *buffers);
    if (buffers) r->buffers = buffers;
    char *data = buffers ? malloc(used) : NULL;
    if (!data) return rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
    r->buffers[r->buffer_count++] = data;
    rewind(f);
    if (fread(data, 1, used, f) != used) return rt_fail(err, RT_ERR_IO, 0, "cannot read %s", name);
    if (!add_segment(r, data, used)) return rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
    return RT_OK;
}

static bool is_segment(const char *name) {
    size_t n = strlen(name), s = strlen(RT_SEGMENT_SUFFIX);
    return n > s && strcmp(name + n - s, RT_SEGMENT_SUFFIX) == 0;
}

static rt_status read_named(replay *r, const char *dir, const char *name, rt_error *err) {
    if (!is_segment(name)) return RT_OK;
    size_t size = strlen(dir) + strlen(name) + 2;
    char *path = malloc(size);
    if (!path) return rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
    snprintf(path, size, "%s/%s", dir, name);
#ifdef _WIN32
    wchar_t wide[MAX_PATH * 4];
    FILE *f = MultiByteToWideChar(CP_UTF8, 0, path, -1, wide, MAX_PATH * 4) ? _wfopen(wide, L"rb")
                                                                             : NULL;
#else
    FILE *f = fopen(path, "rb");
#endif
    rt_status status = f ? read_segment(r, f, name, err)
                         : rt_fail(err, RT_ERR_IO, 0, "cannot open %s: %s", name, strerror(errno));
    if (f) fclose(f);
    free(path);
    return status;
}

static rt_status read_directory(replay *r, const char *dir, rt_error *err) {
    rt_status status = RT_OK;
#ifdef _WIN32
    wchar_t pattern[MAX_PATH * 4];
    WIN32_FIND_DATAW found;
    int n = MultiByteToWideChar(CP_UTF8, 0, dir, -1, pattern, MAX_PATH * 4 - 2);
    if (n == 0) return rt_fail(err, RT_ERR_IO, 0, "cannot open %s", dir);
    wcscpy(pattern + n - 1, L"\\*");
    HANDLE h = FindFirstFileW(pattern, &found);
    if (h == INVALID_HANDLE_VALUE) return rt_fail(err, RT_ERR_IO, 0, "cannot open %s", dir);
    do {
        char name[MAX_PATH * 4];
        if (WideCharToMultiByte(CP_UTF8, 0, found.cFileName, -1, name, sizeof name, NULL, NULL)) {
            status = read_named(r, dir, name, err);
        }
    } while (status == RT_OK && FindNextFileW(h, &found));
    FindClose(h);
#else
    DIR *d = opendir(dir);
    if (!d) return rt_fail(err, RT_ERR_IO, 0, "cannot open %s: %s", dir, strerror(errno));
    struct dirent *entry;
    while (status == RT_OK && (entry = readdir(d))) status = read_named(r, dir, entry->d_name, err);
    closedir(d);
#endif
    return status;
}

static int by_time(const void *a, const void *b) {
    const item *x = a, *y = b;
    if (x->time_us != y->time_us) return x->time_us < y->time_us ? -1 : 1;
    return x->order < y->order ? -1 : x->order > y->order;
}

rt_status rt_segments_replay(const char *session_dir, uint64_t start_us, uint64_t root_proc,
                             rt_sink sink, rt_error *err) {
    replay r;
    uint64_t last = 0;
    memset(&r, 0, sizeof r);
    rt_status status = read_directory(&r, session_dir, err);
    if (status == RT_OK) {
        if (r.count) qsort(r.items, r.count, sizeof *r.items, by_time);
        for (size_t i = 0; i < r.count; i++) {
            rt_event ev;
            const char **argv;
            if (!decode(&r.items[i], &ev, &argv)) {
                r.lost = true;
                continue;
            }
            ev.time_us = ev.time_us > start_us ? ev.time_us - start_us : 0;
            last = ev.time_us;
            sink.event(sink.context, &ev);
            free((void *)argv);
        }
        if (r.lost) {
            rt_event gap;
            memset(&gap, 0, sizeof gap);
            gap.type = RT_EVENT_GAP;
            gap.proc = root_proc;
            gap.time_us = last;
            gap.u.gap.reason = RT_GAP_DROPPED;
            gap.u.gap.lost = RT_LOST_FILES | RT_LOST_NET | RT_LOST_ENV | RT_LOST_CHILDREN;
            sink.event(sink.context, &gap);
        }
    }
    for (size_t i = 0; i < r.buffer_count; i++) free(r.buffers[i]);
    free(r.buffers);
    free(r.items);
    return status;
}
