#include "queue.h"

#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Everything in the queue goes out at once when it grows beyond this. */
#define QUEUE_LIMIT (8u << 20)

#define FINISHED 0xffffu

/* Followed by strings, each with its NUL: `first` and `second` if they are there, two lists. */
typedef struct head {
    uint32_t size; /* with the strings */
    uint32_t type;
    uint64_t proc;
    uint64_t time_us;
    int64_t number;   /* parent, exit code, port or whether the file existed */
    uint32_t a;       /* operation, reason or whether it is set; at the end: the tracer stays */
    uint32_t b;       /* result or what is lost; at the end: dropped */
    uint32_t c;       /* protocol, or whether the environment is the same */
    uint32_t present; /* HAS_ bits */
    uint32_t counts[2]; /* strings in the lists */
} head;

enum { HAS_FIRST = 1, HAS_SECOND = 2, HAS_LIST = 4, HAS_OTHER_LIST = 8 };

/* What an event has besides numbers. Any of it can be NULL. */
typedef struct strings {
    const char *first;
    const char *second;
    const char *const *lists[2];
} strings;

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

static bool put(rt_queue *q, head h, const strings *s) {
    size_t size = sizeof h + string_size(s->first) + string_size(s->second);
    h.present = (s->first ? HAS_FIRST : 0) | (s->second ? HAS_SECOND : 0);
    for (size_t k = 0; k < 2; k++) {
        const char *const *list = s->lists[k];
        if (list) h.present |= k ? HAS_OTHER_LIST : HAS_LIST;
        for (; list && list[h.counts[k]]; h.counts[k]++) size += string_size(list[h.counts[k]]);
    }
    if (size > UINT32_MAX || !reserve(q, size)) {
        q->dropped = true;
        return false;
    }
    h.size = (uint32_t)size;
    memcpy(q->data + q->end, &h, sizeof h);
    q->end += sizeof h;
    put_string(q, s->first);
    put_string(q, s->second);
    for (size_t k = 0; k < 2; k++) {
        for (size_t i = 0; i < h.counts[k]; i++) put_string(q, s->lists[k][i]);
    }
    return true;
}

uint64_t rt_queue_event(rt_queue *q, const rt_event *e) {
    if (q->broken) return 0;
    if (q->end - q->start > QUEUE_LIMIT) rt_queue_flush(q, UINT64_MAX, true);
    uint64_t position = q->taken + (q->end - q->start);
    head h = {.type = (uint32_t)e->type, .proc = e->proc, .time_us = e->time_us};
    strings s = {0};
    switch (e->type) {
    case RT_EVENT_PROCESS:
        h.number = (int64_t)e->u.process.parent;
        h.c = e->u.process.same_env;
        s = (strings){e->u.process.path, e->u.process.script,
                      {e->u.process.argv, e->u.process.env}};
        break;
    case RT_EVENT_EXIT:
        h.number = e->u.exit.code;
        s.first = e->u.exit.signal;
        break;
    case RT_EVENT_FILE:
        h.a = (uint32_t)e->u.file.op;
        h.b = (uint32_t)e->u.file.result;
        h.number = e->u.file.existed;
        s.first = e->u.file.path;
        s.second = e->u.file.to;
        break;
    case RT_EVENT_NET:
        h.a = (uint32_t)e->u.net.op;
        h.b = (uint32_t)e->u.net.result;
        h.c = (uint32_t)e->u.net.proto;
        h.number = e->u.net.port;
        s = (strings){e->u.net.host, e->u.net.addr, {e->u.net.addrs, NULL}};
        break;
    case RT_EVENT_ENV:
        h.a = e->u.env.is_set;
        s.first = e->u.env.name;
        s.second = e->u.env.value;
        break;
    case RT_EVENT_GAP:
        h.a = (uint32_t)e->u.gap.reason;
        h.b = e->u.gap.lost;
        s.first = e->u.gap.what;
        break;
    }
    if (!put(q, h, &s) && e->type == RT_EVENT_PROCESS) {
        s = (strings){.first = s.first}; /* what follows needs to know the program at least */
        put(q, h, &s);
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
    head h = {.size = sizeof h, .type = FINISHED, .a = stays, .b = q->dropped};
    struct pollfd p = {q->fd, POLLOUT, 0};
    while (write(q->fd, &h, sizeof h) < 0 && (errno == EAGAIN || errno == EINTR)) poll(&p, 1, -1);
}

/* ---- Reading ---- */

/* More than any event but a program with many arguments or variables. */
#define STREAM_SIZE (128u * 1024)

static const char *take_string(const char **p, bool present) {
    const char *s = *p;
    if (!present) return NULL;
    *p += strlen(s) + 1;
    return s;
}

/* False when out of memory. */
static bool take_list(const char **p, bool present, uint32_t count, const char ***list) {
    if (!present) return true;
    *list = malloc(((size_t)count + 1) * sizeof **list);
    if (!*list) return false;
    for (uint32_t i = 0; i < count; i++) (*list)[i] = take_string(p, true);
    (*list)[count] = NULL;
    return true;
}

/* `p` leads to the strings, which are complete: the tracer wrote them. False if some are lost. */
static bool pass_on(const head *h, const char *p, rt_sink sink) {
    const char **lists[2] = {NULL, NULL};
    const char *first = take_string(&p, h->present & HAS_FIRST);
    const char *second = take_string(&p, h->present & HAS_SECOND);
    bool ok = take_list(&p, h->present & HAS_LIST, h->counts[0], &lists[0]) &&
              take_list(&p, h->present & HAS_OTHER_LIST, h->counts[1], &lists[1]);
    rt_event e = {.type = (rt_event_type)h->type, .proc = h->proc, .time_us = h->time_us};
    switch (e.type) {
    case RT_EVENT_PROCESS:
        e.u.process.parent = (uint64_t)h->number;
        e.u.process.path = first;
        e.u.process.script = second;
        e.u.process.argv = lists[0];
        e.u.process.env = lists[1];
        e.u.process.same_env = h->c;
        break;
    case RT_EVENT_EXIT:
        e.u.exit.code = h->number;
        e.u.exit.signal = first;
        break;
    case RT_EVENT_FILE:
        e.u.file.op = (rt_file_op)h->a;
        e.u.file.result = (rt_result)h->b;
        e.u.file.existed = (rt_existed)h->number;
        e.u.file.path = first;
        e.u.file.to = second;
        break;
    case RT_EVENT_NET:
        e.u.net.op = (rt_net_op)h->a;
        e.u.net.result = (rt_result)h->b;
        e.u.net.proto = (rt_net_proto)h->c;
        e.u.net.port = (int)h->number;
        e.u.net.host = first;
        e.u.net.addr = second;
        e.u.net.addrs = lists[0];
        break;
    case RT_EVENT_ENV:
        e.u.env.name = first;
        e.u.env.is_set = h->a;
        e.u.env.value = second;
        break;
    case RT_EVENT_GAP:
        e.u.gap.reason = (rt_gap_reason)h->a;
        e.u.gap.lost = h->b;
        e.u.gap.what = first;
        break;
    }
    sink.event(sink.context, &e);
    free(lists[0]);
    free(lists[1]);
    return ok;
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

/* The start of an event that does not fit. Only a program can have so many strings. */
static void pass_on_start(rt_stream *s, head h, rt_sink sink) {
    const char *path = s->data + sizeof h;
    h.present &= HAS_FIRST;
    if (h.type == RT_EVENT_PROCESS && memchr(path, '\0', s->size - sizeof h)) {
        pass_on(&h, path, sink);
    }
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
        } else if (!pass_on(&h, s->data + used + sizeof h, sink)) {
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
