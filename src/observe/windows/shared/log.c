#include "log.h"

#include "segment_layout.h"

#include <string.h>

/*
 * The next segment is created before the current one is full. If that fails, there
 * is still room to say so.
 */
#define NEARLY_FULL (RT_SEGMENT_SIZE / 8 * 7)

/* Old segments stay mapped, because other threads may still be writing to them. */
#ifdef _WIN64
#define MAX_SEGMENTS 100000
#else
#define MAX_SEGMENTS 256
#endif

static wchar_t session_dir[RT_SESSION_MAX];
static void *volatile current;
static volatile LONG *creating; /* in the first segment, see rt_log_creating */
static volatile LONG segment_count;
static volatile LONG switching; /* a thread is creating the next segment */
static volatile LONG closed;    /* there will be no next segment */

uint64_t rt_log_now(void) {
    static uint64_t frequency; /* the same for all threads, so a race does no harm */
    LARGE_INTEGER v;
    if (!frequency) {
        QueryPerformanceFrequency(&v);
        frequency = (uint64_t)v.QuadPart;
    }
    QueryPerformanceCounter(&v);
    uint64_t ticks = (uint64_t)v.QuadPart;
    return ticks / frequency * 1000000 + ticks % frequency * 1000000 / frequency;
}

static size_t put_text(wchar_t *out, size_t at, const wchar_t *text) {
    while (*text) out[at++] = *text++;
    return at;
}

static size_t put_hex(wchar_t *out, size_t at, uint64_t v) {
    int digits = 1;
    while (digits < 16 && v >> (4 * digits)) digits++;
    while (digits-- > 0) out[at++] = L"0123456789abcdef"[(v >> (4 * digits)) & 15];
    return at;
}

static void describe(OBJECT_ATTRIBUTES *attributes, UNICODE_STRING *name, wchar_t *path,
                     size_t length) {
    name->Buffer = path;
    name->Length = name->MaximumLength = (USHORT)(length * sizeof(wchar_t));
    InitializeObjectAttributes(attributes, name, OBJ_CASE_INSENSITIVE, NULL, NULL);
}

HANDLE rt_log_create(const wchar_t *session, wchar_t kind, DWORD pid) {
    wchar_t path[RT_SESSION_MAX + 64];
    size_t base = put_text(path, 0, session);
    path[base++] = L'\\';
    path[base++] = kind;
    base = put_hex(path, base, pid);
    path[base++] = L'-';

    uint64_t time = rt_log_now();
    for (int attempt = 0; attempt < 100; attempt++) {
        OBJECT_ATTRIBUTES attributes;
        UNICODE_STRING name;
        IO_STATUS_BLOCK io;
        HANDLE file, section;
        LARGE_INTEGER size;
        size_t length = put_text(path, put_hex(path, base, time + (uint64_t)attempt), L".ev");
        describe(&attributes, &name, path, length);
        NTSTATUS status = rt_nt.create_file(
            &file, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, &attributes, &io, NULL,
            FILE_ATTRIBUTE_TEMPORARY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            FILE_CREATE, FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
        if (status == STATUS_OBJECT_NAME_COLLISION) continue;
        if (!NT_SUCCESS(status)) return NULL;
        size.QuadPart = RT_SEGMENT_SIZE;
        status = rt_nt.create_section(&section, SECTION_MAP_READ | SECTION_MAP_WRITE, NULL, &size,
                                      PAGE_READWRITE, SEC_COMMIT, file);
        rt_nt.close(file);
        return NT_SUCCESS(status) ? section : NULL;
    }
    return NULL;
}

static void *map(HANDLE section) {
    void *base = NULL;
    SIZE_T size = 0;
    NTSTATUS status = rt_nt.map_view(section, GetCurrentProcess(), &base, 0, 0, NULL, &size,
                                     RT_VIEW_SHARE, 0, PAGE_READWRITE);
    return NT_SUCCESS(status) && size >= RT_SEGMENT_SIZE ? base : NULL;
}

bool rt_log_start(const wchar_t *session, HANDLE section) {
    size_t length = wcslen(session);
    void *base = map(section);
    rt_nt.close(section);
    if (!base || length >= RT_SESSION_MAX) return false;
    memcpy(session_dir, session, (length + 1) * sizeof(wchar_t));
    segment_count = 1;
    switching = closed = 0;
    creating = (volatile LONG *)base + 1;
    current = base;
    return true;
}

void rt_log_stop(void) {
    if (current) rt_nt.unmap_view(GetCurrentProcess(), current);
    current = NULL;
}

bool rt_log_over(void) {
    wchar_t path[RT_SESSION_MAX + 16];
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING name;
    FILE_BASIC_INFO info;
    size_t length = put_text(path, put_text(path, 0, session_dir), RT_LIVE_FILE);
    describe(&attributes, &name, path, length);
    NTSTATUS status = rt_nt.query_attributes(&attributes, &info);
    /* Being refused is not an answer: the process may have fewer rights than Runtell. */
    return status == STATUS_OBJECT_NAME_NOT_FOUND || status == STATUS_OBJECT_PATH_NOT_FOUND ||
           status == STATUS_DELETE_PENDING;
}

static void fill_gap(rt_event *e, rt_gap_reason reason, unsigned lost) {
    memset(e, 0, sizeof *e);
    e->type = RT_EVENT_GAP;
    e->proc = GetCurrentProcessId();
    e->time_us = rt_log_now();
    e->u.gap.reason = reason;
    e->u.gap.lost = lost;
}

/* Puts a new segment in the place of `old`. Returns the one to write to now. */
static void *replace(void *old) {
    if (current != old) return current;
    if (closed) return old;
    bool over = rt_log_over();
    HANDLE section = NULL;
    void *fresh = NULL;
    if (!over && InterlockedIncrement(&segment_count) <= MAX_SEGMENTS) {
        section = rt_log_create(session_dir, RT_SEGMENT_MORE, GetCurrentProcessId());
    }
    if (section) {
        fresh = map(section);
        rt_nt.close(section);
    }
    if (!fresh) {
        if (InterlockedExchange(&closed, 1) == 0 && !over) {
            rt_event e;
            fill_gap(&e, RT_GAP_DROPPED, RT_LOST_ALL);
            rt_segment_append(old, &e);
        }
        return old;
    }
    void *seen = InterlockedCompareExchangePointer(&current, fresh, old);
    if (seen == old) return fresh;
    rt_nt.unmap_view(GetCurrentProcess(), fresh); /* another thread was faster */
    return seen;
}

/* The segment to write to, or NULL. Has the next one created before this one is full. */
static void *open_segment(void) {
    void *segment = current;
    if (segment && *(volatile uint32_t *)segment > NEARLY_FULL && !closed &&
        InterlockedExchange(&switching, 1) == 0) {
        segment = replace(segment);
        InterlockedExchange(&switching, 0);
    }
    return segment;
}

/*
 * If the segment is full all the same, do not wait for the thread that is creating the next
 * one: it may have been killed.
 */
#define ATTEMPTS 3

void rt_log_event(const rt_event *event) {
    void *segment = open_segment();
    if (!segment) return;
    for (int i = 0; i < ATTEMPTS && !rt_segment_append(segment, event); i++) {
        segment = replace(segment);
    }
}

void *rt_log_reserve(const rt_event *event) {
    void *segment = open_segment(), *place = NULL;
    for (int i = 0; i < ATTEMPTS && segment && !place; i++) {
        place = rt_segment_reserve(segment, event);
        if (!place) segment = replace(segment);
    }
    return place;
}

void rt_log_creating(LONG change) {
    InterlockedExchangeAdd(creating, change);
}

void rt_log_gap(rt_gap_reason reason, unsigned lost) {
    rt_event e;
    fill_gap(&e, reason, lost);
    rt_log_event(&e);
}

void rt_log_event_to(HANDLE section, const rt_event *event) {
    void *base = map(section);
    if (!base) return;
    rt_segment_append(base, event);
    rt_nt.unmap_view(GetCurrentProcess(), base);
}
