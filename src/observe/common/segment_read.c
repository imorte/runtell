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
#include <fcntl.h>
#include <io.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

typedef struct item {
    uint64_t time_us;
    struct item *next; /* linked after the last realloc */
    const char *payload;
    size_t size;
} item;

typedef struct replay {
    item *items;
    size_t count;
    size_t capacity;
    char **buffers;
    size_t buffer_count, buffer_capacity;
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

typedef struct lists {
    const char **first, **second; /* may be NULL */
} lists;

static void free_lists(lists *l) {
    free((void *)l->first);
    free((void *)l->second);
    l->first = l->second = NULL;
}

/* On success the caller frees the lists. */
static bool decode(const item *it, rt_event *ev, lists *l) {
    decoder d = {it->payload, it->size, false};
    bool known = true;
    memset(ev, 0, sizeof *ev);
    l->first = l->second = NULL;
    ev->type = (rt_event_type)take_u32(&d);
    ev->proc = take_u64(&d);
    ev->time_us = take_u64(&d);
    if (d.bad || !rt_event_type_name(ev->type) || ev->proc == 0) return false;
    switch (ev->type) {
    case RT_EVENT_PROCESS:
        ev->u.process.parent = take_u64(&d);
        ev->u.process.path = take_string(&d, true);
        ev->u.process.argv = l->first = take_strings(&d);
        ev->u.process.script = take_string(&d, false);
        ev->u.process.env = l->second = take_strings(&d);
        ev->u.process.same_env = take_u32(&d) != 0;
        break;
    case RT_EVENT_EXIT:
        ev->u.exit.code = (int64_t)take_u64(&d);
        ev->u.exit.signal = take_string(&d, false);
        break;
    case RT_EVENT_FILE: {
        ev->u.file.op = (rt_file_op)take_u32(&d);
        ev->u.file.result = (rt_result)take_u32(&d);
        uint32_t existed = take_u32(&d);
        ev->u.file.path = take_string(&d, true);
        ev->u.file.to = take_string(&d, ev->u.file.op == RT_FILE_RENAME);
        known = rt_file_op_name(ev->u.file.op) && rt_result_fits(ev->type, ev->u.file.result) &&
                existed <= RT_EXISTED_YES;
        ev->u.file.existed = (rt_existed)existed;
        break;
    }
    case RT_EVENT_NET:
        ev->u.net.op = (rt_net_op)take_u32(&d);
        ev->u.net.proto = (rt_net_proto)take_u32(&d);
        ev->u.net.result = (rt_result)take_u32(&d);
        ev->u.net.port = (int)take_u32(&d);
        ev->u.net.host = take_string(&d, false);
        ev->u.net.addr = take_string(&d, false);
        ev->u.net.addrs = l->first = take_strings(&d);
        known = rt_net_op_name(ev->u.net.op) && rt_net_proto_name(ev->u.net.proto) &&
                rt_result_name(ev->u.net.result) && ev->u.net.port >= 0 &&
                ev->u.net.port <= 65535 && (ev->u.net.host || ev->u.net.op != RT_NET_RESOLVE);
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
                ev->u.gap.lost < 2u * RT_LOST_ARGUMENTS;
        break;
    }
    if (d.bad || !known) {
        free_lists(l);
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
        if (bigger > SIZE_MAX / sizeof *r->items) return false;
        item *items = realloc(r->items, bigger * sizeof *items);
        if (!items) return false;
        r->items = items;
        r->capacity = bigger;
    }
    item *it = &r->items[r->count++];
    memcpy(&it->time_us, payload + sizeof(uint32_t) + sizeof(uint64_t), sizeof it->time_us);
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
            if (head[1] != RT_RECORD_OFF) r->lost = true;
        } else if (!add_item(r, data + at + RT_RECORD_HEADER, head[0] - RT_RECORD_HEADER)) {
            return false;
        }
        at += head[0];
    }
    return true;
}

/* Reads only the used part: a segment is mostly empty for a short program. */
static bool read_segment(replay *r, FILE *f) {
    uint32_t used = 0;
    if (fread(&used, sizeof used, 1, f) != 1) used = 0;
    if (used == 0) {
        if (ferror(f)) r->lost = true;
        return true; /* mapped but never written */
    }
    if (used < RT_SEGMENT_HEADER || used > RT_SEGMENT_SIZE) {
        r->lost = true;
        return true;
    }
    if (r->buffer_count == r->buffer_capacity) {
        size_t bigger = r->buffer_capacity ? r->buffer_capacity * 2 : 16;
        if (bigger > SIZE_MAX / sizeof *r->buffers) return false;
        char **buffers = realloc(r->buffers, bigger * sizeof *buffers);
        if (!buffers) return false;
        r->buffers = buffers;
        r->buffer_capacity = bigger;
    }
    char *data = malloc(used);
    if (!data) return false;
    r->buffers[r->buffer_count++] = data;
    rewind(f);
    if (fread(data, 1, used, f) != used) {
        r->lost = true;
        return true;
    }
    return add_segment(r, data, used);
}

static bool is_segment(const char *name) {
    size_t n = strlen(name), s = strlen(RT_SEGMENT_SUFFIX);
    return n > s && strcmp(name + n - s, RT_SEGMENT_SUFFIX) == 0;
}

/*
 * The command can put anything there: a pipe that nobody writes to would block us for ever,
 * and a link could lead to another file.
 */
#ifdef _WIN32
static FILE *open_regular(const char *path) {
    wchar_t wide[MAX_PATH * 4];
    BY_HANDLE_FILE_INFORMATION info;
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wide, MAX_PATH * 4)) return NULL;
    HANDLE h = CreateFileW(wide, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    bool regular = GetFileType(h) == FILE_TYPE_DISK && GetFileInformationByHandle(h, &info) &&
                   !(info.dwFileAttributes &
                     (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY));
    int fd = regular ? _open_osfhandle((intptr_t)h, _O_RDONLY | _O_BINARY) : -1;
    FILE *f = fd >= 0 ? _fdopen(fd, "rb") : NULL;
    if (!f && fd >= 0) _close(fd);
    else if (!f) CloseHandle(h);
    return f;
}
#else
static FILE *open_regular(const char *path) {
    struct stat info;
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return NULL;
    FILE *f = fstat(fd, &info) == 0 && S_ISREG(info.st_mode) ? fdopen(fd, "rb") : NULL;
    if (!f) close(fd);
    return f;
}
#endif

static bool read_named(replay *r, const char *dir, const char *name) {
    if (!is_segment(name)) return true;
    size_t size = strlen(dir) + strlen(name) + 2;
    char *path = malloc(size);
    if (!path) return false;
    snprintf(path, size, "%s/%s", dir, name);
    FILE *f = open_regular(path);
    bool ok = true;
    if (f) {
        ok = read_segment(r, f);
        fclose(f);
    } else {
        r->lost = true;
    }
    free(path);
    return ok;
}

/* One file that cannot be read must not cost the others: it only counts as lost. */
static bool read_directory(replay *r, const char *dir) {
    bool ok = true;
#ifdef _WIN32
    wchar_t pattern[MAX_PATH * 4];
    WIN32_FIND_DATAW found;
    HANDLE h = INVALID_HANDLE_VALUE;
    int n = MultiByteToWideChar(CP_UTF8, 0, dir, -1, pattern, MAX_PATH * 4 - 2);
    if (n > 0) {
        wcscpy(pattern + n - 1, L"\\*");
        h = FindFirstFileW(pattern, &found);
    }
    if (h == INVALID_HANDLE_VALUE) {
        r->lost = true;
        return true;
    }
    do {
        char name[MAX_PATH * 4];
        if (WideCharToMultiByte(CP_UTF8, 0, found.cFileName, -1, name, sizeof name, NULL, NULL)) {
            ok = read_named(r, dir, name);
        }
    } while (ok && FindNextFileW(h, &found));
    if (ok && GetLastError() != ERROR_NO_MORE_FILES) r->lost = true;
    FindClose(h);
#else
    DIR *d = opendir(dir);
    if (!d) {
        r->lost = true;
        return true;
    }
    while (ok) {
        errno = 0; /* the only way to tell the end from an error */
        struct dirent *entry = readdir(d);
        if (!entry) {
            if (errno) r->lost = true;
            break;
        }
        ok = read_named(r, dir, entry->d_name);
    }
    closedir(d);
#endif
    return ok;
}

/*
 * Put a nonempty list in time order before 'after'. Segments often arrive out of order
 * but most of the events inside one are already sorted. Split on the highest byte that
 * differs, at most eight times. Appending to each bucket keeps ties in read order and
 * needs no second array of events, even when memory ran out while reading.
 */
static item *by_time(item *first, item *after) {
    uint64_t different = 0;
    bool ordered = true;
    item *last = first;
    while (last->next) {
        if (last->time_us > last->next->time_us) ordered = false;
        different |= last->time_us ^ last->next->time_us;
        last = last->next;
    }
    if (ordered) {
        last->next = after;
        return first;
    }

    unsigned shift = 0;
    while (different > 255) {
        different >>= 8;
        shift += 8;
    }
    item *heads[256] = {0}, *tails[256];
    while (first) {
        unsigned bucket = (unsigned)(first->time_us >> shift) & 255;
        if (heads[bucket]) tails[bucket]->next = first;
        else heads[bucket] = first;
        tails[bucket] = first;
        first = first->next;
    }
    for (int i = 255; i >= 0; i--) {
        if (!heads[i]) continue;
        tails[i]->next = NULL;
        after = by_time(heads[i], after);
    }
    return after;
}

rt_status rt_segments_replay(const char *session_dir, uint64_t start_us, uint64_t root_proc,
                             rt_sink sink, rt_error *err) {
    replay r;
    uint64_t last = 0;
    memset(&r, 0, sizeof r);
    bool ok = read_directory(&r, session_dir);
    if (!ok) r.lost = true;
    item *first = NULL;
    for (size_t i = r.count; i-- > 0;) {
        r.items[i].next = first;
        first = &r.items[i];
    }
    if (first) first = by_time(first, NULL);
    for (item *it = first; it; it = it->next) {
        rt_event ev;
        lists strings;
        if (!decode(it, &ev, &strings)) {
            r.lost = true;
            continue;
        }
        ev.time_us = ev.time_us > start_us ? ev.time_us - start_us : 0;
        last = ev.time_us;
        sink.event(sink.context, &ev);
        free_lists(&strings);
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
    for (size_t i = 0; i < r.buffer_count; i++) free(r.buffers[i]);
    free(r.buffers);
    free(r.items);
    return ok ? RT_OK : rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
}
