/* Runs inside observed programs: no allocation, no stdio, no locks. */
#include "segment.h"
#include "segment_layout.h"

#include <string.h>

#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>

static uint32_t load(volatile uint32_t *p) {
    return (uint32_t)_InterlockedOr((volatile long *)p, 0);
}
static void store(volatile uint32_t *p, uint32_t v) {
    _InterlockedExchange((volatile long *)p, (long)v);
}
static bool replace(volatile uint32_t *p, uint32_t *expected, uint32_t v) {
    uint32_t seen =
        (uint32_t)_InterlockedCompareExchange((volatile long *)p, (long)v, (long)*expected);
    bool done = seen == *expected;
    *expected = seen;
    return done;
}
#else
static uint32_t load(volatile uint32_t *p) {
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
}
static void store(volatile uint32_t *p, uint32_t v) {
    __atomic_store_n(p, v, __ATOMIC_RELEASE);
}
static bool replace(volatile uint32_t *p, uint32_t *expected, uint32_t v) {
    return __atomic_compare_exchange_n(p, expected, v, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}
#endif

/*
 * Encoding runs twice: first with out == NULL to count, then to write. Another
 * thread may change the strings in between, so writing checks the space again.
 */
typedef struct encoder {
    char *out;
    size_t size;
    size_t limit;
    bool overflow;
} encoder;

static void put(encoder *e, const void *data, size_t n) {
    if (e->overflow || n > e->limit - e->size) {
        e->overflow = true;
        return;
    }
    if (e->out) memcpy(e->out + e->size, data, n);
    e->size += n;
}

static void put_u32(encoder *e, uint32_t v) {
    put(e, &v, sizeof v);
}

static void put_u64(encoder *e, uint64_t v) {
    put(e, &v, sizeof v);
}

/* Length with the final zero, or 0 for NULL, then the bytes. */
static void put_string(encoder *e, const char *s) {
    size_t length;
    if (!s) {
        put_u32(e, 0);
        return;
    }
    length = strlen(s);
    if (length >= RT_SEGMENT_SIZE) {
        e->overflow = true;
        return;
    }
    put_u32(e, (uint32_t)length + 1);
    put(e, s, length);
    put(e, "", 1);
}

/* Number of strings plus one, or 0 for NULL, then the strings. */
static void put_strings(encoder *e, const char *const *list) {
    uint32_t count = 0;
    if (!list) {
        put_u32(e, 0);
        return;
    }
    while (list[count] && count < RT_SEGMENT_SIZE) count++;
    put_u32(e, count + 1);
    for (uint32_t i = 0; i < count && !e->overflow; i++) put_string(e, list[i]);
}

/* What is left out of the start of a program so that the rest fits. */
typedef enum shortening { COMPLETE, WITHOUT_ARGV, WITHOUT_LISTS, SHORTENINGS } shortening;

static void encode(encoder *e, const rt_event *ev, shortening leave_out) {
    put_u32(e, (uint32_t)ev->type);
    put_u64(e, ev->proc);
    put_u64(e, ev->time_us);
    switch (ev->type) {
    case RT_EVENT_PROCESS:
        put_u64(e, ev->u.process.parent);
        put_string(e, ev->u.process.path);
        put_strings(e, leave_out < WITHOUT_ARGV ? ev->u.process.argv : NULL);
        put_string(e, ev->u.process.script);
        put_strings(e, leave_out < WITHOUT_LISTS ? ev->u.process.env : NULL);
        put_u32(e, ev->u.process.same_env ? 1 : 0);
        break;
    case RT_EVENT_EXIT:
        put_u64(e, (uint64_t)ev->u.exit.code);
        put_string(e, ev->u.exit.signal);
        break;
    case RT_EVENT_FILE:
        put_u32(e, (uint32_t)ev->u.file.op);
        put_u32(e, (uint32_t)ev->u.file.result);
        put_u32(e, (uint32_t)ev->u.file.existed);
        put_string(e, ev->u.file.path);
        put_string(e, ev->u.file.to);
        break;
    case RT_EVENT_NET:
        put_u32(e, (uint32_t)ev->u.net.op);
        put_u32(e, (uint32_t)ev->u.net.proto);
        put_u32(e, (uint32_t)ev->u.net.result);
        put_u32(e, (uint32_t)ev->u.net.port);
        put_string(e, ev->u.net.host);
        put_string(e, ev->u.net.addr);
        put_strings(e, ev->u.net.addrs);
        break;
    case RT_EVENT_ENV:
        put_u32(e, ev->u.env.is_set ? 1 : 0);
        put_string(e, ev->u.env.name);
        put_string(e, ev->u.env.value);
        break;
    case RT_EVENT_GAP:
        put_u32(e, (uint32_t)ev->u.gap.reason);
        put_u32(e, ev->u.gap.lost);
        put_string(e, ev->u.gap.what);
        break;
    }
}

static size_t record_size(const rt_event *event, shortening leave_out) {
    encoder e = {NULL, 0, RT_SEGMENT_SIZE - RT_SEGMENT_HEADER - RT_RECORD_HEADER, false};
    encode(&e, event, leave_out);
    return e.overflow ? 0 : (RT_RECORD_HEADER + e.size + 7) / 8 * 8;
}

/* Returns where the record is, or NULL if it does not fit. */
static char *add_record(void *segment, const rt_event *event, uint32_t state) {
    char *base = segment;
    volatile uint32_t *used = (volatile uint32_t *)segment;
    size_t size = 0;
    int leave_out = COMPLETE;
    while (leave_out < SHORTENINGS && !(size = record_size(event, (shortening)leave_out))) {
        leave_out++;
    }
    if (size == 0) return NULL;

    uint32_t at = load(used), start;
    do {
        start = at ? at : RT_SEGMENT_HEADER; /* a new segment is all zeros */
        if (size > RT_SEGMENT_SIZE - start) return NULL;
    } while (!replace(used, &at, start + (uint32_t)size));

    volatile uint32_t *record = (volatile uint32_t *)(base + start);
    store(&record[0], (uint32_t)size);
    encoder e = {base + start + RT_RECORD_HEADER, 0, size - RT_RECORD_HEADER, false};
    encode(&e, event, (shortening)leave_out);
    if (!e.overflow) store(&record[1], state);
    return base + start;
}

bool rt_segment_append(void *segment, const rt_event *event) {
    return add_record(segment, event, RT_RECORD_READY) != NULL;
}

void *rt_segment_reserve(void *segment, const rt_event *event) {
    return add_record(segment, event, RT_RECORD_OFF);
}

void rt_segment_switch_on(void *place, uint64_t time_us) {
    memcpy((char *)place + RT_RECORD_TIME, &time_us, sizeof time_us);
    store((volatile uint32_t *)place + 1, RT_RECORD_READY);
}

void rt_segment_switch_off(void *place) {
    store((volatile uint32_t *)place + 1, RT_RECORD_OFF);
}
