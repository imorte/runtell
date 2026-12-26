#include "clean.h"

#include "secrets.h"

#include <stdlib.h>
#include <string.h>

/* ---- Strings ---- */

/* The same few paths appear again and again, so each string is stored once. */
typedef struct rt_string_set {
    const char **slots;
    size_t count;
    size_t capacity;
} rt_string_set;

static const char **find_string(const char **slots, size_t capacity, const char *s) {
    size_t i = (size_t)rt_hash(0, s, strlen(s)) & (capacity - 1);
    while (slots[i] && strcmp(slots[i], s) != 0) i = (i + 1) & (capacity - 1);
    return &slots[i];
}

static bool grow_strings(rt_string_set *set) {
    size_t capacity = set->capacity ? set->capacity * 2 : 256;
    const char **slots = calloc(capacity, sizeof *slots);
    if (!slots) return false;
    for (size_t i = 0; i < set->capacity; i++) {
        if (set->slots[i]) *find_string(slots, capacity, set->slots[i]) = set->slots[i];
    }
    free((void *)set->slots);
    set->slots = slots;
    set->capacity = capacity;
    return true;
}

static void *allocate(rt_cleaner *c, size_t size) {
    void *p = c->failed ? NULL : rt_arena_alloc(&c->arena, size);
    if (!p) c->failed = true;
    return p;
}

/* Returns a string that lives as long as the record. */
static const char *keep(rt_cleaner *c, const char *s) {
    rt_string_set *set = c->strings;
    if (c->failed) return "";
    if (set->count >= set->capacity / 2 && !grow_strings(set)) {
        c->failed = true;
        return "";
    }
    const char **slot = find_string(set->slots, set->capacity, s);
    if (*slot) return *slot;
    size_t size = strlen(s) + 1;
    char *copy = allocate(c, size);
    if (!copy) return "";
    memcpy(copy, s, size);
    *slot = copy;
    set->count++;
    return copy;
}

static const char *keep_scratch(rt_cleaner *c) {
    if (c->scratch.failed) c->failed = true;
    const char *kept = keep(c, rt_text_string(&c->scratch));
    rt_text_clear(&c->scratch);
    return kept;
}

static const char *clean_string(rt_cleaner *c, const char *s) {
    if (!s) return NULL;
    rt_mask_string(s, &c->scratch);
    return keep_scratch(c);
}

/* Masks last: a secret in the name of the home directory is gone by then. */
static const char *clean_path(rt_cleaner *c, const char *path) {
    rt_text clean = {0};
    if (!path) return NULL;
    rt_paths_clean(c->paths, path, &clean);
    if (clean.failed) c->failed = true;
    const char *kept = clean_string(c, rt_text_string(&clean));
    rt_text_free(&clean);
    return kept;
}

static const char *const *clean_arguments(rt_cleaner *c, const char *const *argv) {
    size_t count = 0;
    rt_mask_state mask = {0};
    rt_text masked = {0};
    if (!argv) return NULL;
    while (argv[count]) count++;
    const char **list = allocate(c, (count + 1) * sizeof *list);
    if (!list) return NULL;
    for (size_t i = 0; i < count; i++) {
        rt_text_clear(&masked);
        rt_mask_argument(&mask, argv[i], &masked);
        rt_paths_clean_argument(c->paths, rt_text_string(&masked), &c->scratch);
        list[i] = keep_scratch(c);
    }
    list[count] = NULL;
    if (masked.failed) c->failed = true;
    rt_text_free(&masked);
    return list;
}

static const char *const *clean_strings(rt_cleaner *c, const char *const *strings) {
    size_t count = 0;
    if (!strings) return NULL;
    while (strings[count]) count++;
    const char **list = allocate(c, (count + 1) * sizeof *list);
    if (!list) return NULL;
    for (size_t i = 0; i < count; i++) list[i] = clean_string(c, strings[i]);
    list[count] = NULL;
    return list;
}

/* ---- Environment ---- */

/* What a program was started with. */
typedef struct rt_environment {
    const char *const *list; /* sorted; NULL if unknown */
    size_t count;
} rt_environment;

/*
 * `NAME=value` if the value may be kept, otherwise `NAME`. Observers should not even pass on
 * other values, so this is the second lock on the same door.
 */
static const char *clean_variable(rt_cleaner *c, const char *variable) {
    const char *equals = strchr(variable, '=');
    size_t length = equals ? (size_t)(equals - variable) : strlen(variable);
    if (equals && rt_env_value_is_harmless(variable, length)) return clean_string(c, variable);
    rt_text name = {0};
    rt_text_add(&name, variable, length);
    if (name.failed) c->failed = true;
    const char *kept = clean_string(c, rt_text_string(&name));
    rt_text_free(&name);
    return kept;
}

static int by_text(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* Sorted, because the order says nothing and differs between runs. */
static rt_environment clean_environment(rt_cleaner *c, const char *const *variables) {
    rt_environment none = {NULL, 0};
    size_t count = 0, kept = 0;
    while (variables[count]) count++;
    const char **list = allocate(c, (count + 1) * sizeof *list);
    if (!list) return none;
    for (size_t i = 0; i < count; i++) {
        char start = variables[i][0]; /* Windows has variables like `=C:`, its own business */
        if (start && start != '=') list[kept++] = clean_variable(c, variables[i]);
    }
    if (kept) qsort((void *)list, kept, sizeof *list, by_text);
    count = 0;
    for (size_t i = 0; i < kept; i++) {
        if (!count || strcmp(list[count - 1], list[i]) != 0) list[count++] = list[i];
    }
    list[count] = NULL;
    rt_environment result = {list, count};
    return result;
}

/* Each string is stored only once, so there is no need to look into them. */
static bool is_same_environment(rt_environment a, rt_environment b) {
    return a.list && b.list && a.count == b.count &&
           (a.count == 0 || memcmp((const void *)a.list, (const void *)b.list,
                                   a.count * sizeof *a.list) == 0);
}

/* ---- Processes ---- */

typedef struct rt_known_process {
    uint64_t number;
    rt_environment environment; /* of the program that it runs now */
    bool started; /* the start of a program in it was seen */
    bool exited;
} rt_known_process;

/*
 * The process with this system id. `starts` says that a program just started in it:
 * if the last process with the id has exited, this is a new one. Events that arrive
 * late, after the exit, still belong to the old one.
 */
static rt_known_process *process_of(rt_cleaner *c, uint64_t id, bool starts) {
    static rt_known_process none;
    size_t *slot = c->failed ? NULL : rt_map_add(&c->processes, id, SIZE_MAX);
    if (!slot) {
        c->failed = true;
        return &none;
    }
    if (*slot != SIZE_MAX && !(starts && c->numbers[*slot].exited)) return &c->numbers[*slot];
    if (c->process_count == c->process_capacity) {
        size_t bigger = c->process_capacity ? c->process_capacity * 2 : 64;
        rt_known_process *numbers = realloc(c->numbers, bigger * sizeof *numbers);
        if (!numbers) {
            c->failed = true;
            return &none;
        }
        c->numbers = numbers;
        c->process_capacity = bigger;
    }
    *slot = c->process_count++;
    rt_known_process *process = &c->numbers[*slot];
    memset(process, 0, sizeof *process);
    process->number = c->process_count;
    return process;
}

/*
 * A record would be mostly names of variables if every program had its own list. `before` is
 * the environment of the program before this one in the process, or else of the parent.
 */
static rt_environment set_environment(rt_cleaner *c, rt_event *e, rt_environment before) {
    rt_environment now = before;
    if (!e->u.process.env) return e->u.process.same_env ? before : (rt_environment){NULL, 0};
    now = clean_environment(c, e->u.process.env);
    e->u.process.same_env = is_same_environment(now, before);
    e->u.process.env = e->u.process.same_env ? NULL : now.list;
    return now;
}

static void on_start(rt_cleaner *c, rt_event *e, const rt_event *raw) {
    rt_environment environment = {NULL, 0};
    /* The parent first: it was there before its child. */
    if (raw->u.process.parent) {
        const rt_known_process *parent = process_of(c, raw->u.process.parent, false);
        e->u.process.parent = parent->number;
        environment = parent->environment;
    }
    rt_known_process *process = process_of(c, raw->proc, true);
    if (process->started) environment = process->environment;
    e->proc = process->number;
    e->u.process.path = clean_path(c, raw->u.process.path);
    e->u.process.argv = clean_arguments(c, raw->u.process.argv);
    e->u.process.script = clean_path(c, raw->u.process.script);
    environment = set_environment(c, e, environment);
    if (c->failed) return; /* then this is not a process of the table */
    process->environment = environment;
    process->started = true;
}

/* ---- Events ---- */

static bool is_inside(const char *path, const char *directory) {
    size_t n = directory ? strlen(directory) : 0;
    return n && strncmp(path, directory, n) == 0 && (path[n] == '/' || path[n] == '\0');
}

/* Our library loaded into the program and its files are not what the command did. */
static bool is_our_own(rt_cleaner *c, const rt_event *e) {
    if (e->type != RT_EVENT_FILE) return false;
    if (is_inside(e->u.file.path, c->session_dir)) return true;
    return e->u.file.op != RT_FILE_WRITE && e->u.file.op != RT_FILE_DELETE &&
           e->u.file.op != RT_FILE_RENAME && e->u.file.op != RT_FILE_MKDIR &&
           is_inside(e->u.file.path, c->library_dir);
}

static void add_event(rt_cleaner *c, const rt_event *e) {
    rt_record *record = c->record;
    if (record->count == c->event_capacity) {
        size_t bigger = c->event_capacity ? c->event_capacity * 2 : 1024;
        rt_event *events = NULL;
        if (bigger <= SIZE_MAX / sizeof *events) {
            events = realloc(record->events, bigger * sizeof *events);
        }
        if (!events) {
            c->failed = true;
            return;
        }
        record->events = events;
        c->event_capacity = bigger;
    }
    record->events[record->count++] = *e;
}

static void keep_file(rt_cleaner *c, const char *path, const char *raw, bool runs) {
    if (c->failed || !path || !raw) return;
    if (!rt_content_files_add(&c->files, &c->arena, path, raw, runs)) c->failed = true;
}

static void keep_source(rt_cleaner *c, const char *path, const char *raw) {
    rt_text source = {0};
    if (rt_content_source(path, &c->scratch)) {
        const char *kept = keep_scratch(c);
        if (rt_content_source(raw, &source)) keep_file(c, kept, rt_text_string(&source), false);
    }
    if (source.failed) c->failed = true;
    rt_text_free(&source);
}

static void keep_files(rt_cleaner *c, const rt_event *e, const rt_event *raw) {
    if (!c->keeps_files || c->failed) return;
    if (e->type == RT_EVENT_PROCESS) {
        keep_file(c, e->u.process.path, raw->u.process.path, true);
        keep_file(c, e->u.process.script, raw->u.process.script, true);
    }
    if (e->type != RT_EVENT_FILE || e->u.file.result != RT_RESULT_OK) return;
    const char *path = e->u.file.path, *to = e->u.file.to;
    switch (e->u.file.op) {
    case RT_FILE_READ:
        keep_file(c, path, raw->u.file.path, false);
        keep_source(c, path, raw->u.file.path);
        break;
    case RT_FILE_LOAD:
        keep_file(c, path, raw->u.file.path, true);
        break;
    case RT_FILE_WRITE:
    case RT_FILE_DELETE:
    case RT_FILE_RENAME:
        if (!rt_content_files_changed(&c->files, path)) c->failed = true;
        if (to && !rt_content_files_changed(&c->files, to)) c->failed = true;
        break;
    case RT_FILE_LIST:
    case RT_FILE_PROBE:
    case RT_FILE_MKDIR:
        break;
    }
}

void rt_cleaner_keep_files(rt_cleaner *c) {
    c->keeps_files = true;
}

void rt_cleaner_add_content(rt_cleaner *c, const char *path, uint64_t size, const char *hash) {
    rt_record *record = c->record;
    if (c->failed) return;
    /* As many as there are files is always enough. */
    if (!record->contents) record->contents = malloc(c->files.count * sizeof *record->contents);
    if (!record->contents) {
        c->failed = true;
        return;
    }
    rt_content content = {path, size, hash ? keep(c, hash) : NULL};
    if (!c->failed) record->contents[record->content_count++] = content;
}

static void on_event(void *context, const rt_event *raw) {
    rt_cleaner *c = context;
    rt_event e = *raw;
    if (c->failed) return;
    switch (e.type) {
    case RT_EVENT_PROCESS:
        on_start(c, &e, raw);
        break;
    case RT_EVENT_EXIT: {
        rt_known_process *process = process_of(c, raw->proc, false);
        process->exited = true;
        e.proc = process->number;
        e.u.exit.signal = clean_string(c, raw->u.exit.signal);
        break;
    }
    case RT_EVENT_FILE:
        e.u.file.path = clean_path(c, raw->u.file.path);
        e.u.file.to = clean_path(c, raw->u.file.to);
        if (c->failed || is_our_own(c, &e)) return;
        break;
    case RT_EVENT_NET:
        e.u.net.host = clean_string(c, raw->u.net.host);
        if (raw->u.net.proto == RT_PROTO_UNIX) e.u.net.addr = clean_path(c, raw->u.net.addr);
        else e.u.net.addr = clean_string(c, raw->u.net.addr);
        e.u.net.addrs = clean_strings(c, raw->u.net.addrs);
        break;
    case RT_EVENT_ENV:
        /* No variable has such a name, and what follows the = can be a value. */
        if (strchr(raw->u.env.name, '=')) return;
        e.u.env.name = clean_string(c, raw->u.env.name);
        e.u.env.value = rt_env_value_is_harmless(raw->u.env.name, strlen(raw->u.env.name))
                            ? clean_string(c, raw->u.env.value)
                            : NULL;
        break;
    case RT_EVENT_GAP:
        e.u.gap.lost &= c->record->header.watched;
        if (!e.u.gap.lost) return;
        e.u.gap.what = clean_path(c, raw->u.gap.what);
        break;
    }
    if (e.type != RT_EVENT_PROCESS && e.type != RT_EVENT_EXIT) {
        e.proc = process_of(c, raw->proc, false)->number;
    }
    keep_files(c, &e, raw);
    if (!c->failed) add_event(c, &e);
}

/* ---- Interface ---- */

static void free_helpers(rt_cleaner *c) {
    if (c->strings) free((void *)c->strings->slots);
    free(c->strings);
    free(c->numbers);
    rt_map_free(&c->processes);
    rt_content_files_free(&c->files);
    rt_text_free(&c->scratch);
    c->record->memory = c->arena.head;
}

rt_status rt_cleaner_begin(rt_cleaner *c, rt_record *out, const rt_header *header,
                           const rt_paths *paths, const char *session_dir,
                           const char *library_dir, rt_error *err) {
    memset(c, 0, sizeof *c);
    memset(out, 0, sizeof *out);
    c->record = out;
    c->paths = paths;
    c->strings = calloc(1, sizeof *c->strings);
    if (!c->strings) c->failed = true;
    c->session_dir = clean_path(c, session_dir);
    c->library_dir = clean_path(c, library_dir);
    out->header.format = RT_FORMAT_VERSION;
    out->header.tool = keep(c, header->tool);
    out->header.os = keep(c, header->os);
    out->header.arch = keep(c, header->arch);
    out->header.started = keep(c, header->started);
    out->header.cwd = clean_path(c, header->cwd);
    out->header.argv = clean_arguments(c, header->argv);
    out->header.watched = header->watched;
    if (!c->failed) return RT_OK;
    free_helpers(c);
    rt_record_free(out);
    return rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
}

rt_sink rt_cleaner_sink(rt_cleaner *c) {
    rt_sink sink = {on_event, c};
    return sink;
}

rt_status rt_cleaner_end(rt_cleaner *c, const rt_run_result *result, rt_error *err) {
    rt_record *record = c->record;
    bool failed = c->failed;
    free_helpers(c);
    memset(c, 0, sizeof *c);
    if (failed) return rt_fail(err, RT_ERR_NOMEM, 0, "out of memory, the record is incomplete");
    record->complete = true;
    record->code = result->code;
    record->signal = rt_signal_name(result->signal);
    return RT_OK;
}
