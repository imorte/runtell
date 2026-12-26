#include "queue.h"

#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Everything in the queue goes out at once when it grows beyond this. */
#define QUEUE_LIMIT (8u << 20)

#define FINISHED 0xffffu

/* Followed by strings, each with its NUL. */
typedef struct head {
    uint32_t size; /* with the strings */
    uint32_t type;
    uint64_t proc;
    uint64_t time_us;
    int64_t number; /* parent, exit code or whether the file existed */
    uint32_t a;     /* operation, reason or signal; at the end: whether the tracer stays */
    uint32_t b;     /* result, what is lost, or whether argv is known; at the end: dropped */
} head;

/* ---- Writing ---- */

static bool reserve(rt_queue *q, size_t size) {
    if (q->capacity - q->end >= size) return true;
    if (q->start > 0) {
        memmove(q->data, q->data + q->start, q->end - q->start);
        q->end -= q->start;
        q->start = 0;
    }
    if (q->capacity - q->end >= size) return true;
    size_t capacity = q->capacity ? q->capacity : 64 * 1024;
    while (capacity - q->end < size) capacity *= 2;
    char *data = realloc(q->data, capacity);
    if (!data) return false;
    q->data = data;
    q->capacity = capacity;
    return true;
}

static size_t string_size(const char *s) {
    return s ? strlen(s) + 1 : 0;
}

static void put_string(rt_queue *q, const char *s) {
    size_t size = string_size(s);
    if (size) memcpy(q->data + q->end, s, size);
    q->end += size;
}

static bool put(rt_queue *q, head h, const char *first, const char *second,
                const char *const *list) {
    size_t size = sizeof h + string_size(first) + string_size(second);
    for (size_t i = 0; list && list[i]; i++) size += string_size(list[i]);
    if (size > UINT32_MAX || !reserve(q, size)) {
        q->dropped = true;
        return false;
    }
    h.size = (uint32_t)size;
    memcpy(q->data + q->end, &h, sizeof h);
    q->end += sizeof h;
    put_string(q, first);
    put_string(q, second);
    for (size_t i = 0; list && list[i]; i++) put_string(q, list[i]);
    return true;
}

uint64_t rt_queue_event(rt_queue *q, const rt_event *e) {
    if (q->broken) return 0;
    if (q->end - q->start > QUEUE_LIMIT) rt_queue_flush(q, UINT64_MAX, true);
    uint64_t position = q->taken + (q->end - q->start);
    head h = {0, (uint32_t)e->type, e->proc, e->time_us, 0, 0, 0};
    switch (e->type) {
    case RT_EVENT_PROCESS:
        h.number = (int64_t)e->u.process.parent;
        h.b = e->u.process.argv != NULL;
        if (!put(q, h, e->u.process.path, NULL, e->u.process.argv)) {
            h.b = false; /* what follows needs to know the program at least */
            put(q, h, e->u.process.path, NULL, NULL);
        }
        break;
    case RT_EVENT_EXIT:
        h.number = e->u.exit.code;
        h.a = (uint32_t)e->u.exit.signal;
        put(q, h, NULL, NULL, NULL);
        break;
    case RT_EVENT_FILE:
        h.a = (uint32_t)e->u.file.op;
        h.b = (uint32_t)e->u.file.result;
        h.number = e->u.file.existed;
        put(q, h, e->u.file.path, e->u.file.to, NULL);
        break;
    case RT_EVENT_GAP:
        h.a = (uint32_t)e->u.gap.reason;
        h.b = e->u.gap.lost;
        put(q, h, e->u.gap.what, NULL, NULL);
        break;
    case RT_EVENT_NET:
    case RT_EVENT_ENV:
        break; /* not observed yet */
    }
    return position;
}

bool rt_queue_make_load(rt_queue *q, uint64_t position) {
    if (q->broken || position < q->taken) return false;
    size_t offset = q->start + (size_t)(position - q->taken);
    if (offset > q->end || q->end - offset < sizeof(head)) return false;
    head h;
    memcpy(&h, q->data + offset, sizeof h);
    if (h.type != RT_EVENT_FILE || h.a != RT_FILE_READ) return false;
    h.a = RT_FILE_LOAD;
    memcpy(q->data + offset, &h, sizeof h);
    return true;
}

static void remove_written(rt_queue *q, size_t size) {
    while (size > 0) {
        if (q->torn == 0) {
            head h;
            memcpy(&h, q->data + q->start, sizeof h);
            q->torn = h.size;
        }
        size_t step = size < q->torn ? size : q->torn;
        q->start += step;
        q->torn -= step;
        q->taken += step;
        size -= step;
    }
}

void rt_queue_flush(rt_queue *q, uint64_t time_us, bool wait) {
    size_t ready = q->start + q->torn;
    if (time_us == UINT64_MAX) {
        ready = q->end;
    } else {
        while (q->end - ready >= sizeof(head)) {
            head h;
            memcpy(&h, q->data + ready, sizeof h);
            if (h.time_us >= time_us) break;
            ready += h.size;
        }
    }
    while (q->start < ready && !q->broken) {
        ssize_t n = write(q->fd, q->data + q->start, ready - q->start);
        if (n > 0) {
            remove_written(q, (size_t)n);
        } else if (errno == EAGAIN) {
            if (!wait) break;
            struct pollfd p = {q->fd, POLLOUT, 0};
            poll(&p, 1, -1);
        } else if (errno != EINTR) {
            q->broken = true;
        }
    }
    if (q->broken) {
        free(q->data);
        q->data = NULL;
        q->start = q->end = q->capacity = q->torn = 0;
    }
}

void rt_queue_finish(rt_queue *q, bool stays) {
    rt_queue_flush(q, UINT64_MAX, true);
    if (q->broken) return;
    head h = {sizeof h, FINISHED, 0, 0, 0, stays, q->dropped};
    struct pollfd p = {q->fd, POLLOUT, 0};
    while (write(q->fd, &h, sizeof h) < 0 && (errno == EAGAIN || errno == EINTR)) poll(&p, 1, -1);
}

/* ---- Reading ---- */

/* More than any event but one with many arguments. */
#define STREAM_SIZE (128u * 1024)

/*
 * The strings are inside `text` and end with a NUL: the tracer wrote them. False if a
 * program had to be reported without its arguments.
 */
static bool pass_on(const head *h, const char *text, size_t size, rt_sink sink) {
    const char *end = text + size;
    const char *first = size ? text : NULL;
    const char *rest = first ? first + strlen(first) + 1 : end;
    const char **argv = NULL;
    rt_event e = {.type = (rt_event_type)h->type, .proc = h->proc, .time_us = h->time_us};
    switch (e.type) {
    case RT_EVENT_PROCESS: {
        size_t n = 0;
        for (const char *p = rest; p < end; p += strlen(p) + 1) n++;
        if (h->b) argv = malloc((n + 1) * sizeof *argv);
        n = 0;
        for (const char *p = rest; argv && p < end; p += strlen(p) + 1) argv[n++] = p;
        if (argv) argv[n] = NULL;
        e.u.process.parent = (uint64_t)h->number;
        e.u.process.path = first;
        e.u.process.argv = argv;
        break;
    }
    case RT_EVENT_EXIT:
        e.u.exit.code = h->number;
        e.u.exit.signal = (int)h->a;
        break;
    case RT_EVENT_FILE:
        e.u.file.op = (rt_file_op)h->a;
        e.u.file.result = (rt_result)h->b;
        e.u.file.existed = (rt_existed)h->number;
        e.u.file.path = first;
        e.u.file.to = rest < end ? rest : NULL;
        break;
    default:
        e.u.gap.reason = (rt_gap_reason)h->a;
        e.u.gap.lost = h->b;
        e.u.gap.what = first;
        break;
    }
    sink.event(sink.context, &e);
    free(argv);
    return !h->b || argv || e.type != RT_EVENT_PROCESS;
}

bool rt_stream_begin(rt_stream *s) {
    memset(s, 0, sizeof *s);
    s->data = malloc(STREAM_SIZE);
    s->capacity = STREAM_SIZE;
    return s->data != NULL;
}

void rt_stream_end(rt_stream *s) {
    free(s->data);
    s->data = NULL;
}

/* Makes room for an event of this size. */
static bool grow(rt_stream *s, size_t size) {
    if (size <= s->capacity) return true;
    char *data = realloc(s->data, size);
    if (!data) return false;
    s->data = data;
    s->capacity = size;
    return true;
}

/* The start of an event that does not fit. Only the arguments of a program are so long. */
static void pass_on_start(rt_stream *s, head h, rt_sink sink) {
    char *path = s->data + sizeof h;
    size_t size = s->size - sizeof h;
    const char *end = memchr(path, '\0', size);
    h.b = false;
    if (h.type == RT_EVENT_PROCESS && end) pass_on(&h, path, (size_t)(end + 1 - path), sink);
    s->dropped = true;
    s->skip = h.size - s->size;
    s->size = 0;
}

bool rt_stream_read(rt_stream *s, int fd, rt_sink sink) {
    ssize_t n = read(fd, s->data + s->size, s->capacity - s->size);
    if (n < 0) return errno == EINTR || errno == EAGAIN;
    if (n == 0) return false;
    if (s->skip) { /* there is nothing else in the buffer */
        size_t skipped = s->skip < (size_t)n ? s->skip : (size_t)n;
        s->skip -= skipped;
        n -= (ssize_t)skipped;
        memmove(s->data, s->data + skipped, (size_t)n);
    }
    s->size += (size_t)n;

    size_t used = 0;
    while (s->size - used >= sizeof(head)) {
        head h;
        memcpy(&h, s->data + used, sizeof h);
        if (h.size > s->size - used) break;
        if (h.type == FINISHED) {
            s->finished = true;
            s->stays = h.a;
            s->dropped |= h.b;
        } else if (!pass_on(&h, s->data + used + sizeof h, h.size - sizeof h, sink)) {
            s->dropped = true;
        }
        used += h.size;
    }
    memmove(s->data, s->data + used, s->size - used);
    s->size -= used;
    if (s->size >= sizeof(head)) {
        head h;
        memcpy(&h, s->data, sizeof h);
        if (!grow(s, h.size) && s->size == s->capacity) pass_on_start(s, h, sink);
    }
    return !s->finished;
}
