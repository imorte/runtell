/*
 * Events on their way from the tracer to Runtell. They wait here for a moment:
 * whether a file is read or loaded as a library shows only after it was opened.
 */
#ifndef RUNTELL_LINUX_QUEUE_H
#define RUNTELL_LINUX_QUEUE_H

#include "runtell/observer.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct rt_queue {
    int fd; /* a pipe */
    char *data;
    size_t start;
    size_t end;
    size_t capacity;
    size_t torn;    /* bytes at the start that belong to a partly written event */
    uint64_t taken; /* bytes that have left the queue so far */
    bool broken;    /* nobody reads any more */
    bool dropped;   /* an event was lost, memory ran out */
} rt_queue;

/* Returns the position of the event in the stream, for rt_queue_make_load. */
uint64_t rt_queue_event(rt_queue *q, const rt_event *event);

/* Turns a `read` into a `load`. False if the event has already left. */
bool rt_queue_make_load(rt_queue *q, uint64_t position);

/*
 * Passes on the events that happened before `time_us`. If the pipe is full they stay
 * in the queue, unless `wait` is set.
 */
void rt_queue_flush(rt_queue *q, uint64_t time_us, bool wait);

/*
 * The last thing in the stream: the tracer has nothing more to say. `stays` tells
 * that it will not end now, because some programs are still running. Needs no memory.
 */
void rt_queue_finish(rt_queue *q, bool stays);

/* ---- The other end ---- */

typedef struct rt_stream {
    char *data;
    size_t size;
    size_t capacity;
    size_t skip;   /* bytes to ignore, the rest of an event that did not fit */
    bool finished; /* rt_queue_finish was called at the other end */
    bool stays;    /* with this */
    bool dropped;  /* an event was lost here or at the other end */
} rt_stream;

/* False when out of memory. Later there may be less of it, and events are lost. */
bool rt_stream_begin(rt_stream *s);

/* Reads once and passes on every event that is complete. False at the end. */
bool rt_stream_read(rt_stream *s, int fd, rt_sink sink);
void rt_stream_end(rt_stream *s);

#endif
