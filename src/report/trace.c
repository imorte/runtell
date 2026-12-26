#include "trace.h"

#include "classify.h"
#include "display.h"

#include <stdlib.h>
#include <string.h>

/* ---- Names ---- */

size_t rt_trace_name_of(rt_trace *t, const char *text, size_t length) {
    size_t *index = rt_map_add(&t->by_name, rt_hash(0, text, length), t->name_count);
    if (!index) t->failed = true;
    if (!index || *index < t->name_count) return index ? *index : 0;
    if (t->name_count == t->name_capacity) {
        size_t bigger = t->name_capacity ? t->name_capacity * 2 : 1024;
        rt_trace_name *names = realloc(t->names, bigger * sizeof *names);
        if (!names) {
            t->failed = true;
            return 0;
        }
        t->names = names;
        t->name_capacity = bigger;
    }
    char *copy = rt_arena_alloc(&t->arena, length + 1);
    if (!copy) {
        t->failed = true;
        return 0;
    }
    memcpy(copy, text, length);
    copy[length] = '\0';
    rt_trace_name name = {copy, length, RT_NONE};
    t->names[t->name_count] = name;
    return t->name_count++;
}

static size_t take_name(rt_trace *t, rt_text *text) {
    if (text->failed) t->failed = true;
    size_t index = rt_trace_name_of(t, rt_text_string(text), text->length);
    rt_text_free(text);
    return index;
}

/* ---- Rows ---- */

typedef struct place {
    size_t row;
    size_t parent; /* 1 + its index, or 0 */
    uint64_t start;
} place;

static int by_parent(const void *a, const void *b) {
    const place *x = a, *y = b;
    if (x->parent != y->parent) return x->parent < y->parent ? -1 : 1;
    if (x->start != y->start) return x->start < y->start ? -1 : 1;
    return x->row < y->row ? -1 : x->row > y->row;
}

/*
 * One row for each process of the first run and its partner, then those that only the second one
 * had. Two processes can have the same partner: a shell that has started a program, and that
 * program, if the shell has replaced itself with it in the other run. Then the partner belongs to
 * the program, and the shell has a row of its own that means no difference.
 */
static bool make_rows(rt_trace *t, const rt_trace_source *sources) {
    size_t most = 1;
    for (int side = 0; side < t->runs; side++) {
        const size_t count = sources[side].programs->count;
        most += count;
        t->row_of[side] = malloc((count + 1) * sizeof *t->row_of[side]);
        if (!t->row_of[side]) return false;
    }
    t->rows = calloc(most, sizeof *t->rows);
    if (!t->rows) return false;
    for (int side = 0; side < t->runs; side++) {
        const rt_programs *programs = sources[side].programs;
        const size_t *partner = sources[side].partner;
        for (size_t i = 0; i < programs->count; i++) {
            const size_t other = partner ? partner[i] : RT_NO_PROCESS;
            const bool shared = other != RT_NO_PROCESS && sources[!side].partner[other] == i;
            const size_t row = side && shared ? t->row_of[0][other] : t->row_count++;
            t->row_of[side][i] = row;
            t->rows[row].runs[side].process = &programs->list[i];
            t->rows[row].is_missing =
                t->runs == 2 && other == RT_NO_PROCESS && programs->list[i].first;
        }
    }
    return true;
}

/*
 * A shell that only one of the runs has kept is the parent of what it has started, even if the
 * other run knows nothing of it.
 */
static size_t parent_of(const rt_trace *t, const rt_trace_source *sources,
                        const rt_trace_row *row) {
    size_t found = RT_NONE;
    for (int side = 0; side < t->runs; side++) {
        const rt_process *process = row->runs[side].process;
        if (!process || process->parent == RT_NO_PROCESS) continue;
        const size_t parent = t->row_of[side][process->parent];
        const bool alone = t->runs == 2 && !t->rows[parent].runs[!side].process;
        const bool explained = alone && sources[side].partner[process->parent] != RT_NO_PROCESS;
        if (found == RT_NONE || explained) found = parent;
    }
    return found;
}

/* Puts the rows in the order in which they are shown. */
static bool sort_rows(rt_trace *t, const rt_trace_source *sources) {
    const size_t count = t->row_count;
    place *places = calloc(count + 1, sizeof *places);
    size_t *first = calloc(count + 2, sizeof *first); /* child of a row, in `places` */
    size_t *stack = malloc((count + 1) * sizeof *stack);
    size_t *new_index = malloc((count + 1) * sizeof *new_index);
    rt_trace_row *rows = calloc(count + 1, sizeof *rows);
    bool ok = places && first && stack && new_index && rows;
    size_t done = 0;
    for (size_t i = 0; i < count && ok; i++) {
        const rt_trace_run *runs = t->rows[i].runs;
        const size_t parent = parent_of(t, sources, &t->rows[i]);
        place one = {i, parent == RT_NONE ? 0 : parent + 1, UINT64_MAX};
        for (int side = 0; side < t->runs; side++) {
            if (runs[side].process && runs[side].start < one.start) one.start = runs[side].start;
        }
        places[i] = one;
        new_index[i] = RT_NONE;
    }
    if (ok) {
        qsort(places, count, sizeof *places, by_parent);
        for (size_t i = 0; i < count; i++) first[places[i].parent + 1]++;
        for (size_t i = 1; i <= count + 1; i++) first[i] += first[i - 1];
    }
    /*
     * From the top. In a broken record rows could be each other's parents. Then nothing leads to
     * them, and they go to the top as well.
     */
    for (size_t start = 0; start <= count && ok; start++) {
        size_t depth = 0;
        if (start == 0) {
            for (size_t k = first[1]; k-- > first[0];) stack[depth++] = places[k].row;
        } else if (new_index[start - 1] == RT_NONE) {
            stack[depth++] = start - 1;
        }
        while (depth) {
            const size_t i = stack[--depth];
            if (new_index[i] != RT_NONE) continue;
            const size_t parent = parent_of(t, sources, &t->rows[i]);
            new_index[i] = done;
            rows[done] = t->rows[i];
            rows[done++].parent = parent == RT_NONE ? RT_NONE : new_index[parent];
            for (size_t k = first[i + 2]; k-- > first[i + 1];) {
                if (new_index[places[k].row] == RT_NONE) stack[depth++] = places[k].row;
            }
        }
    }
    if (ok) {
        for (int side = 0; side < t->runs; side++) {
            for (size_t i = 0; i < sources[side].programs->count; i++) {
                t->row_of[side][i] = new_index[t->row_of[side][i]];
            }
        }
        free(t->rows);
        t->rows = rows;
    } else {
        free(rows);
    }
    free(places);
    free(first);
    free(stack);
    free(new_index);
    return ok;
}

/* ---- Which process an event belongs to ---- */

typedef struct owners {
    size_t *starts; /* by event: 1 + index of the process whose program starts here */
    rt_map current; /* number of a process -> its index at this time */
    const rt_programs *programs;
} owners;

static bool find_starts(owners *o, const rt_trace_source *source) {
    memset(o, 0, sizeof *o);
    o->programs = source->programs;
    o->starts = calloc(source->record->count + 1, sizeof *o->starts);
    if (!o->starts) return false;
    for (size_t i = 0; i < source->programs->count; i++) {
        for (const rt_program *p = source->programs->list[i].first; p; p = p->next) {
            o->starts[p->event - source->record->events] = i + 1;
        }
    }
    return true;
}

/* Must be called for all events, in order. RT_NONE if there is no memory. */
static size_t owner_of(owners *o, size_t index, const rt_event *e) {
    if (o->starts[index]) {
        size_t *current = rt_map_add(&o->current, e->proc, 0);
        if (!current) return RT_NONE;
        *current = o->starts[index] - 1;
        return *current;
    }
    const size_t *current = rt_map_find(&o->current, e->proc);
    if (!current) current = rt_map_find(&o->programs->by_number, e->proc);
    return current ? *current : RT_NONE;
}

static void free_owners(owners *o) {
    free(o->starts);
    rt_map_free(&o->current);
}

/* ---- Times ---- */

/* `size` 1: only when they started and ended. Then once more to count what is in between. */
static bool measure(rt_trace *t, const rt_trace_source *source, int side, bool counts) {
    const rt_record *record = source->record;
    owners o;
    bool ok = find_starts(&o, source);
    for (size_t i = 0; i < record->count && ok; i++) {
        const rt_event *e = &record->events[i];
        const size_t process = owner_of(&o, i, e);
        if (process == RT_NONE) {
            ok = false;
            break;
        }
        rt_trace_run *run = &t->rows[t->row_of[side][process]].runs[side];
        if (!counts) {
            if (!run->events++) run->start = e->time_us;
            if (e->time_us > run->end) run->end = e->time_us;
            if (e->time_us > t->end) t->end = e->time_us;
        } else if (e->time_us >= run->start && e->time_us <= run->end) {
            const uint64_t length = run->end - run->start;
            const uint64_t at = e->time_us - run->start;
            /* As doubles, because a broken record can have any time. */
            size_t part = length ? (size_t)((double)at / (double)length * RT_TRACE_PARTS) : 0;
            run->parts[part < RT_TRACE_PARTS ? part : RT_TRACE_PARTS - 1]++;
        }
    }
    free_owners(&o);
    return ok;
}

/* When a program that was not seen to end did so. */
static void find_ends(rt_trace *t, const rt_trace_source *source, int side) {
    const rt_programs *programs = source->programs;
    const rt_record *record = source->record;
    uint64_t last = 0;
    for (size_t i = 0; i < record->count; i++) {
        if (record->events[i].time_us > last) last = record->events[i].time_us;
    }
    for (size_t i = 0; i < programs->count; i++) {
        const rt_process *process = &programs->list[i];
        rt_trace_run *run = &t->rows[t->row_of[side][i]].runs[side];
        run->end = process->exit ? process->exit->time_us : last;
        if (run->end < run->start) run->end = run->start;
    }
    /* A shell ends where the program begins that it has replaced itself with. */
    for (size_t i = 0; i < programs->count; i++) {
        const rt_process *process = &programs->list[i];
        if (!process->took_over || process->parent == RT_NO_PROCESS) continue;
        rt_trace_run *before = &t->rows[t->row_of[side][process->parent]].runs[side];
        const uint64_t start = t->rows[t->row_of[side][i]].runs[side].start;
        if (start >= before->start && start < before->end) before->end = start;
    }
}

/* ---- Entries ---- */

/* Bits in `done`. */
enum { DONE_READ = 1, DONE_CHANGE = 2, REFUSED_READ = 4, REFUSED_CHANGE = 8, DELETED_LAST = 16 };

typedef struct collector {
    rt_trace *t;
    const rt_trace_source *source;
    int side;
    rt_map files;     /* hash of a path -> index in `known` */
    rt_map entries;   /* hash of a row, a kind and a name -> index */
    rt_map variables; /* hash of a name -> 1 if it matters */
    struct known_file {
        size_t name;
        bool is_quiet;  /* nobody wants to know that it was read */
        bool is_wanted; /* but it matters if it is not there */
        bool is_habit;  /* everybody asks for it, and it never works */
    } *known;
    size_t known_count;
    size_t known_capacity;
} collector;

static uint64_t hash_number(uint64_t start, uint64_t number) {
    return rt_hash(start, &number, sizeof number);
}

static rt_trace_seen *seen_by(collector *c, size_t row, rt_trace_kind kind, uint64_t key,
                              size_t name, bool matters) {
    rt_trace *t = c->t;
    key = hash_number(hash_number(hash_number(key, row), kind), name);
    size_t *index = rt_map_add(&c->entries, key, t->entry_count);
    if (index && *index == t->entry_count) {
        if (t->entry_count == t->entry_capacity) {
            size_t bigger = t->entry_capacity ? t->entry_capacity * 2 : 1024;
            rt_trace_entry *list = realloc(t->entries, bigger * sizeof *list);
            if (!list) {
                t->failed = true;
                return NULL;
            }
            t->entries = list;
            t->entry_capacity = bigger;
        }
        rt_trace_entry new_one;
        memset(&new_one, 0, sizeof new_one);
        new_one.row = row;
        new_one.name = name;
        new_one.kind = kind;
        new_one.next = RT_NONE;
        new_one.runs[0].word = new_one.runs[1].word = RT_NONE;
        t->entries[t->entry_count++] = new_one;
    }
    if (!index) {
        t->failed = true;
        return NULL;
    }
    t->entries[*index].matters |= matters;
    return &t->entries[*index].runs[c->side];
}

/* The first event with the best outcome counts. */
static void see(rt_trace *t, rt_trace_seen *seen, uint8_t rank, const char *word, uint64_t time) {
    if (seen->word != RT_NONE && seen->rank >= rank) return;
    seen->word = rt_trace_name_of(t, word, strlen(word));
    seen->rank = rank;
    seen->time = time;
}

static bool is_setting_of_user(const char *path) {
    return strncmp(path, "$PROJECT/", 9) == 0 || strncmp(path, "~/.", 3) == 0;
}

/* Names are shown many times, and hiding secrets in them takes a while. */
static const struct known_file *look_at_file(collector *c, const char *path) {
    rt_trace *t = c->t;
    size_t *index = rt_map_add(&c->files, rt_hash(0, path, strlen(path)), c->known_count);
    if (index && *index < c->known_count) return &c->known[*index];
    if (index && c->known_count == c->known_capacity) {
        size_t bigger = c->known_capacity ? c->known_capacity * 2 : 1024;
        struct known_file *known = realloc(c->known, bigger * sizeof *known);
        if (known) {
            c->known = known;
            c->known_capacity = bigger;
        }
    }
    if (!index || c->known_count == c->known_capacity) {
        t->failed = true;
        return NULL;
    }
    const rt_class class = rt_classify(path);
    rt_text pattern = {0}, name = {0};
    /* Two runs have files with other names that mean the same. */
    if (c->source->made && rt_made_path(c->source->made, path, &pattern)) {
        rt_show_path(&name, rt_text_string(&pattern), false);
    } else {
        rt_show_path(&name, path, false);
    }
    if (pattern.failed) t->failed = true;
    rt_text_free(&pattern);
    struct known_file *file = &c->known[c->known_count++];
    file->name = take_name(t, &name);
    file->is_quiet = class != RT_CLASS_OTHER && class != RT_CLASS_CONFIG;
    file->is_wanted = rt_is_env_file(path) ||
                      (class == RT_CLASS_CONFIG && is_setting_of_user(path));
    file->is_habit = rt_fails_everywhere(path);
    return file;
}

static void add_file(collector *c, size_t row, const rt_event *e, const char *path, bool is_new) {
    static const struct {
        const char *word;
        uint8_t rank;
        uint8_t done;
    } outcomes[] = {
        [RT_FILE_WRITE] = {"written", 12, DONE_CHANGE},
        [RT_FILE_DELETE] = {"deleted", 11, DONE_CHANGE},
        [RT_FILE_RENAME] = {"renamed", 10, DONE_CHANGE},
        [RT_FILE_MKDIR] = {"created", 9, DONE_CHANGE},
        [RT_FILE_LOAD] = {"loaded", 8, DONE_READ},
        [RT_FILE_READ] = {"read", 7, DONE_READ},
        [RT_FILE_LIST] = {"listed", 6, 0},
        [RT_FILE_PROBE] = {"there", 5, 0},
    };
    const rt_file_op op = is_new ? RT_FILE_WRITE : e->u.file.op;
    const rt_result result = e->u.file.result;
    const struct known_file *file = look_at_file(c, path);
    if (!file) return;
    const bool only_asked = op == RT_FILE_PROBE || op == RT_FILE_LIST;
    const bool changes = outcomes[op].done == DONE_CHANGE;
    bool matters = false;
    if (result == RT_RESULT_OK) matters = !file->is_quiet && !only_asked;
    else if (result == RT_RESULT_MISSING) matters = file->is_wanted;
    else if (result == RT_RESULT_DENIED) matters = !only_asked && !file->is_habit;
    rt_trace_seen *seen = seen_by(c, row, RT_TRACE_FILE, 0, file->name, matters);
    if (!seen) return;
    if (result == RT_RESULT_OK) {
        see(c->t, seen, outcomes[op].rank, outcomes[op].word, e->time_us);
        seen->done |= outcomes[op].done;
        if (changes) seen->done &= (uint8_t)~DELETED_LAST;
        if (op == RT_FILE_DELETE) seen->done |= DELETED_LAST;
    } else if (result == RT_RESULT_DENIED && !only_asked) {
        if (!(seen->done & (REFUSED_READ | REFUSED_CHANGE))) seen->refused_at = e->time_us;
        seen->done |= changes ? REFUSED_CHANGE : REFUSED_READ;
        see(c->t, seen, 1, "not allowed", e->time_us);
    } else if (result == RT_RESULT_MISSING) {
        see(c->t, seen, 3, "not found", e->time_us);
    } else {
        see(c->t, seen, 2, result == RT_RESULT_DENIED ? "no access" : "failed", e->time_us);
    }
}

/* A program that may read but not write a file has read it, and that is not what matters. */
static void settle(rt_trace *t, rt_trace_seen *seen) {
    if (seen->word == RT_NONE) return;
    const bool refused = (seen->done & REFUSED_CHANGE && !(seen->done & DONE_CHANGE)) ||
                         (seen->done & REFUSED_READ && !(seen->done & DONE_READ));
    if (refused) {
        seen->word = rt_trace_name_of(t, "not allowed", 11);
        seen->time = seen->refused_at;
    } else if (seen->done & DELETED_LAST && seen->rank == 12) {
        seen->word = rt_trace_name_of(t, "written and deleted", 19);
    }
}

static void add_connection(collector *c, size_t row, const rt_event *e) {
    static const uint8_t ranks[] = {
        [RT_RESULT_OK] = 9,      [RT_RESULT_PENDING] = 8, [RT_RESULT_REFUSED] = 7,
        [RT_RESULT_IN_USE] = 6,  [RT_RESULT_DENIED] = 5,  [RT_RESULT_TIMEOUT] = 4,
        [RT_RESULT_MISSING] = 3, [RT_RESULT_UNREACHABLE] = 2, [RT_RESULT_ERROR] = 1,
    };
    const rt_network *network = c->source->network;
    const rt_peer *peer = rt_network_find(network, e);
    rt_text name = {0};
    rt_peer own;
    memset(&own, 0, sizeof own);
    own.op = e->u.net.op;
    own.proto = e->u.net.proto;
    own.host = rt_network_host(network, e);
    own.addr = e->u.net.addr;
    own.port = e->u.net.port;
    const bool matters = peer && rt_network_matters(network, peer);
    if (!matters && c->source->made && rt_made_port(c->source->made, own.port)) {
        /* Another number every time. */
        own.port = 0;
        rt_network_show_place(&name, &own);
        rt_text_put(&name, ", any port");
    } else {
        rt_network_show_place(&name, &own);
    }
    rt_trace_seen *seen = seen_by(c, row, RT_TRACE_NET, own.op, take_name(c->t, &name), matters);
    if (!seen) return;
    see(c->t, seen, ranks[e->u.net.result], rt_network_verb(&own, e->u.net.result), e->time_us);
}

static void add_lookup(collector *c, size_t row, const rt_event *e) {
    const char *name = e->u.env.name;
    const size_t *matters = rt_map_find(&c->variables, rt_hash(0, name, strlen(name)));
    rt_text shown = {0}, value = {0};
    rt_show_shortened(&shown, name, 60);
    rt_trace_seen *seen =
        seen_by(c, row, RT_TRACE_VARIABLE, 0, take_name(c->t, &shown), matters && *matters);
    if (seen && e->u.env.value) {
        rt_text_putc(&value, '"');
        rt_show_shortened(&value, e->u.env.value, 60);
        rt_text_putc(&value, '"');
    }
    if (seen) {
        see(c->t, seen, e->u.env.is_set ? 2 : 1,
            e->u.env.value ? rt_text_string(&value) : e->u.env.is_set ? "set" : "not set",
            e->time_us);
    }
    if (value.failed) c->t->failed = true;
    rt_text_free(&value);
}

static bool find_variables(collector *c) {
    const rt_variables *v = c->source->variables;
    for (size_t i = 0; i < v->count; i++) {
        const rt_variable *one = &v->list[i];
        const bool matters = (one->set && rt_variable_matters(v, one, true)) ||
                             (one->missing && rt_variable_matters(v, one, false));
        size_t *slot = rt_map_add(&c->variables, rt_hash(0, one->name, one->length), 0);
        if (!slot) return false;
        *slot |= matters;
    }
    return true;
}

static bool add_events(collector *c) {
    const rt_record *record = c->source->record;
    owners o;
    bool ok = find_starts(&o, c->source) && find_variables(c);
    for (size_t i = 0; i < record->count && ok && !c->t->failed; i++) {
        const rt_event *e = &record->events[i];
        const size_t process = owner_of(&o, i, e);
        if (process == RT_NONE) {
            ok = false;
            break;
        }
        const size_t row = c->t->row_of[c->side][process];
        if (e->type == RT_EVENT_FILE) {
            add_file(c, row, e, e->u.file.path, false);
            if (e->u.file.op == RT_FILE_RENAME && e->u.file.result == RT_RESULT_OK) {
                add_file(c, row, e, e->u.file.to, true);
            }
        } else if (e->type == RT_EVENT_NET) {
            add_connection(c, row, e);
        } else if (e->type == RT_EVENT_ENV) {
            add_lookup(c, row, e);
        }
    }
    free_owners(&o);
    return ok;
}

static uint64_t first_time(const rt_trace_entry *e) {
    const uint64_t a = e->runs[0].word == RT_NONE ? UINT64_MAX : e->runs[0].time;
    const uint64_t b = e->runs[1].word == RT_NONE ? UINT64_MAX : e->runs[1].time;
    return a < b ? a : b;
}

static int by_place(const void *a, const void *b) {
    const rt_trace_entry *x = a, *y = b;
    if (x->row != y->row) return x->row < y->row ? -1 : 1;
    if (x->kind != y->kind) return x->kind < y->kind ? -1 : 1;
    if (x->matters != y->matters) return x->matters ? -1 : 1;
    const uint64_t s = first_time(x), u = first_time(y);
    if (s != u) return s < u ? -1 : 1;
    return x->name < y->name ? -1 : x->name > y->name;
}

void rt_trace_sort(rt_trace *t) {
    if (t->entry_count) qsort(t->entries, t->entry_count, sizeof *t->entries, by_place);
}

/* ---- Interface ---- */

rt_status rt_trace_collect(rt_trace *t, const rt_trace_source *sources, int runs, rt_error *err) {
    memset(t, 0, sizeof *t);
    t->runs = runs;
    bool ok = make_rows(t, sources);
    for (int side = 0; side < runs && ok; side++) ok = measure(t, &sources[side], side, false);
    if (ok) ok = sort_rows(t, sources);
    for (int side = 0; side < runs && ok; side++) {
        find_ends(t, &sources[side], side);
        ok = measure(t, &sources[side], side, true);
    }
    rt_map entries = {NULL, 0, 0};
    for (int side = 0; side < runs && ok && !t->failed; side++) {
        collector c;
        memset(&c, 0, sizeof c);
        c.t = t;
        c.source = &sources[side];
        c.side = side;
        c.entries = entries;
        ok = add_events(&c);
        entries = c.entries;
        rt_map_free(&c.files);
        rt_map_free(&c.variables);
        free(c.known);
    }
    rt_map_free(&entries);
    if (!ok || t->failed) return rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
    for (size_t i = 0; i < t->entry_count; i++) {
        settle(t, &t->entries[i].runs[0]);
        settle(t, &t->entries[i].runs[1]);
    }
    rt_trace_sort(t);
    for (size_t i = t->entry_count; i-- > 0;) {
        rt_trace_name *name = &t->names[t->entries[i].name];
        t->entries[i].next = name->first;
        name->first = i;
    }
    return t->failed ? rt_fail(err, RT_ERR_NOMEM, 0, "out of memory") : RT_OK;
}

void rt_trace_free(rt_trace *t) {
    rt_arena_free(&t->arena);
    rt_map_free(&t->by_name);
    free(t->rows);
    free(t->row_of[0]);
    free(t->row_of[1]);
    free(t->names);
    free(t->entries);
    memset(t, 0, sizeof *t);
}

/* A name can have many entries. Looking at some of them is enough. */
#define MOST_CANDIDATES 1000

size_t rt_trace_find(const rt_trace *t, const char *name, size_t length,
                     const char *const words[2]) {
    /* A directory has a slash at the end, except where it was used. */
    if (length > 1 && name[length - 1] == '/') length--;
    const size_t *index = rt_map_find(&t->by_name, rt_hash(0, name, length));
    size_t best = RT_NONE;
    int most = -1;
    if (!index) return RT_NONE;
    size_t i = t->names[*index].first;
    for (int looked = 0; i != RT_NONE && looked < MOST_CANDIDATES; looked++) {
        const rt_trace_entry *e = &t->entries[i];
        int points = 0;
        for (int side = 0; side < 2; side++) {
            const char *word = e->runs[side].word == RT_NONE ? NULL
                                                             : t->names[e->runs[side].word].text;
            if (word && words[side] && strcmp(word, words[side]) == 0) points += 4;
            else if (word && words[side]) points += 1;
        }
        if (points > most) {
            most = points;
            best = i;
        }
        i = e->next;
    }
    return best;
}
