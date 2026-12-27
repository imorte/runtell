#include "report.h"

#include "page.h"
#include "trace.h"

#include "compare.h"
#include "display.h"
#include "secrets.h"
#include "sha256.h"
#include "summary.h"

#include <inttypes.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

/*
 * A browser can draw only so much. What matters comes first, and the page says how much is not
 * in it.
 */
#define MOST_ROWS 5000
#define MOST_ENTRIES 150000 /* that matter, and as many that do not */
#define MOST_FINDINGS 500 /* in each section */
#define MOST_LINES 40 /* for each list of files */

#define NAME_COLUMNS 100
#define COMMAND_COLUMNS 300 /* in a row */
#define WHOLE_COMMAND 4000
#define LONGEST_WAY 8

/* ---- JSON ---- */

/*
 * Everything that comes from a record was made safe to show before. Here it must not end the
 * element of the page that it is in either.
 */
static void put_string(rt_text *out, const char *s) {
    rt_text_putc(out, '"');
    for (; *s; s++) {
        const unsigned char c = (unsigned char)*s;
        if (c < 0x20 || c == '<' || c == '>' || c == '&') {
            rt_text_format(out, "\\u%04x", c);
        } else {
            if (c == '"' || c == '\\') rt_text_putc(out, '\\');
            rt_text_putc(out, (char)c);
        }
    }
    rt_text_putc(out, '"');
}

/* Takes the text. */
static void put_text(rt_text *out, rt_text *text) {
    put_string(out, rt_text_string(text));
    if (text->failed) out->failed = true;
    rt_text_free(text);
}

static void put_key(rt_text *out, const char *key) {
    const char last = out->length ? out->data[out->length - 1] : '{';
    if (last != '{') rt_text_putc(out, ',');
    put_string(out, key);
    rt_text_putc(out, ':');
}

static void put_comma(rt_text *out) {
    const char last = out->length ? out->data[out->length - 1] : '[';
    if (last != '[') rt_text_putc(out, ',');
}

/* The next object of a list, on a line of its own. */
static void begin_object(rt_text *out) {
    put_comma(out);
    rt_text_put(out, "\n{");
}

static void put_field(rt_text *out, const char *key, const char *s) {
    put_key(out, key);
    put_string(out, s);
}

static void put_field_text(rt_text *out, const char *key, rt_text *text) {
    put_key(out, key);
    put_text(out, text);
}

static void put_number(rt_text *out, const char *key, uint64_t number) {
    put_key(out, key);
    rt_text_format(out, "%" PRIu64, number);
}

/* -1 for RT_NONE */
static void put_index(rt_text *out, const char *key, size_t index) {
    put_key(out, key);
    if (index == RT_NONE) rt_text_put(out, "-1");
    else rt_text_format(out, "%zu", index);
}

static void put_bool(rt_text *out, const char *key, bool value) {
    put_key(out, key);
    rt_text_put(out, value ? "true" : "false");
}

/* Each line becomes a string, without the spaces in front. */
static void put_lines(rt_text *out, const rt_text *lines) {
    const char *line = rt_text_string(lines);
    if (lines->failed) out->failed = true;
    while (*line) {
        const size_t length = strcspn(line, "\n");
        const size_t spaces = strspn(line, " ");
        rt_text text = {0};
        rt_text_add(&text, line + spaces, length - spaces);
        put_comma(out);
        put_text(out, &text);
        line += length + (line[length] == '\n');
    }
}

/* ---- The report ---- */

typedef struct report {
    const rt_report_options *options;
    rt_trace trace;
    rt_text out;
    size_t *shown_as; /* by row: its index in the page, or RT_NONE */
    size_t *name_as;  /* the same for names, */
    size_t *names;    /* and the other way round */
    size_t name_count;
    rt_map programs; /* hash of a path as it is shown -> a row where that program ran */
    bool lacks_contents; /* the records do not tell what files were like */
    bool ends_differ;
} report;

static const rt_trace_place nowhere = {RT_NONE, RT_NONE, {0, 0}, {false, false}};

/* Of a line such as "./dist/ (12 files)" or "./.mocharc.* (6 variants)" how the names begin. */
static size_t start_of_many(const char *line, bool *deep) {
    const char *end = strstr(line, "/ (");
    *deep = end != NULL;
    if (end) return (size_t)(end + 1 - line);
    end = strstr(line, "* (");
    return end ? (size_t)(end - line) : 0;
}

/* `word` is for the run `side`. A line for many files leads to the first of them. */
static rt_trace_place find_files(const rt_trace *t, const char *line, const char *word, int side) {
    rt_trace_place place = nowhere;
    const char *words[2] = {NULL, NULL};
    bool deep;
    size_t length = start_of_many(line, &deep);
    words[side] = word;
    if (rt_trace_find(t, line, strlen(line), words, false, &place)) return place;
    if (length && rt_trace_find_below(t, line, length, deep, words, &place)) return place;
    /* It was not deleted under this name, but moved away first. */
    if (strcmp(word, "deleted") == 0) return find_files(t, line, "renamed", side);
    /* It came here together with a directory that was renamed. */
    for (length = strlen(line); strcmp(word, "written") == 0 && length-- > 1;) {
        if (line[length] == '/' && rt_trace_find(t, line, length, words, false, &place)) break;
    }
    return place;
}

static rt_trace_place place_of(const rt_trace *t, const size_t process[2], bool at_end) {
    rt_trace_place place = nowhere;
    for (int side = 0; side < t->runs; side++) {
        if (process[side] == RT_NO_PROCESS) continue;
        const size_t row = t->row_of[side][process[side]];
        if (place.row != RT_NONE && place.row != row) continue;
        const rt_trace_run *run = &t->rows[row].runs[side];
        place.row = row;
        place.time[side] = at_end ? run->end : run->start;
        place.has_time[side] = true;
    }
    return place;
}

static void put_place(report *r, const rt_trace_place *l) {
    size_t row = l->row == RT_NONE ? RT_NONE : r->shown_as[l->row];
    put_index(&r->out, "program", row);
    put_key(&r->out, "at");
    rt_text_putc(&r->out, '[');
    for (int side = 0; side < r->trace.runs; side++) {
        put_comma(&r->out);
        if (l->has_time[side] && row != RT_NONE) {
            rt_text_format(&r->out, "%" PRIu64, l->time[side]);
        } else {
            rt_text_put(&r->out, "null");
        }
    }
    rt_text_putc(&r->out, ']');
}

/* ---- Runs ---- */

static void put_exit(rt_text *out, int64_t code, const char *signal) {
    rt_text text = {0};
    rt_show_exit(&text, code, signal);
    put_field_text(out, "result", &text);
    put_bool(out, "bad", signal || code);
}

/* The end of the command itself. What it leaves in the background can go on. */
static uint64_t end_of(const rt_record *record, const rt_programs *programs) {
    uint64_t end = 0;
    if (record->complete && programs->count && programs->list[0].exit) {
        return programs->list[0].exit->time_us;
    }
    for (size_t i = 0; i < record->count; i++) {
        if (record->events[i].time_us > end) end = record->events[i].time_us;
    }
    return end;
}

static void put_run(report *r, int side, const rt_trace_source *source) {
    const rt_record *record = source->record;
    const rt_header *header = &record->header;
    rt_text *out = &r->out;
    rt_text name = {0}, command = {0}, os = {0}, arch = {0}, started = {0};
    /* Not the directory: who gets the page has another one. */
    rt_show_string(&name, rt_base_name(r->options->names[side]));
    rt_show_command(&command, NULL, header->argv, COMMAND_COLUMNS);
    rt_text_escape(&os, header->os, strlen(header->os));
    rt_text_escape(&arch, header->arch, strlen(header->arch));
    rt_text_escape(&started, header->started, strlen(header->started));
    begin_object(out);
    put_field_text(out, "name", &name);
    put_field_text(out, "command", &command);
    put_field_text(out, "os", &os);
    put_field_text(out, "arch", &arch);
    put_field_text(out, "started", &started);
    if (record->complete) put_exit(out, record->code, record->signal);
    put_number(out, "took", end_of(record, source->programs));
    if (record->skipped) put_number(out, "skipped", record->skipped);
    rt_text_putc(out, '}');
}

/* ---- Programs ---- */

static void put_way(rt_text *out, const rt_process *process) {
    size_t count = 0;
    put_key(out, "via");
    rt_text_putc(out, '[');
    for (const rt_program *p = process->first; p && p != process->last; p = p->next) {
        if (count++ >= LONGEST_WAY) continue;
        const char *script = p->event->u.process.script;
        rt_text path = {0};
        rt_show_path(&path, script ? script : p->event->u.process.path, false);
        put_comma(out);
        put_text(out, &path);
    }
    rt_text_putc(out, ']');
    if (count > LONGEST_WAY) put_number(out, "via_more", count - LONGEST_WAY);
}

static void put_program_run(rt_text *out, const rt_trace_run *run) {
    const rt_process *process = run->process;
    put_comma(out);
    if (!process) {
        rt_text_put(out, "null");
        return;
    }
    rt_text_putc(out, '{');
    put_number(out, "start", run->start);
    put_number(out, "end", run->end);
    if (process->exit) put_exit(out, process->exit->u.exit.code, process->exit->u.exit.signal);
    if (process->took_over) put_bool(out, "exec", true);
    if (process->last) {
        const rt_event *e = process->last->event;
        rt_text command = {0}, path = {0};
        rt_show_command(&command, NULL, e->u.process.argv, WHOLE_COMMAND);
        rt_show_path(&path, e->u.process.path, false);
        put_field_text(out, "command", &command);
        put_field_text(out, "path", &path);
        put_way(out, process);
    }
    rt_text_putc(out, '}');
}

/* The name in front, and what comes after it. */
static void make_title(const rt_process *process, rt_text *name, rt_text *arguments) {
    if (!process->last) {
        rt_text_put(name, "unknown program");
        return;
    }
    const rt_event *e = process->last->event;
    rt_text masked = {0}, all = {0};
    /* Hides secrets in the whole path: without what is before it, `user:x` looks harmless. */
    rt_mask_string(rt_program_path(e), &masked);
    const char *base = rt_base_name(rt_text_string(&masked));
    rt_show_command(name, base, NULL, NAME_COLUMNS);
    rt_show_command(&all, base, rt_program_arguments(e), COMMAND_COLUMNS);
    const bool cut = strncmp(rt_text_string(&all), rt_text_string(name), name->length) != 0;
    const char *rest = cut ? "" : rt_text_string(&all) + name->length;
    rt_text_put(arguments, rest + strspn(rest, " "));
    if (all.failed || masked.failed) name->failed = true;
    rt_text_free(&all);
    rt_text_free(&masked);
}

/* The arguments can be others in the second run, and then it has a title of its own. */
static void put_titles(rt_text *out, const rt_trace_row *row) {
    const rt_process *a = row->runs[0].process, *b = row->runs[1].process;
    rt_text name = {0}, arguments = {0}, other_name = {0}, other_arguments = {0};
    make_title(a ? a : b, &name, &arguments);
    if (a && b) {
        make_title(b, &other_name, &other_arguments);
        if (strcmp(rt_text_string(&name), rt_text_string(&other_name)) != 0 ||
            strcmp(rt_text_string(&arguments), rt_text_string(&other_arguments)) != 0) {
            put_key(out, "title_b");
            rt_text_putc(out, '[');
            put_string(out, rt_text_string(&other_name));
            rt_text_putc(out, ',');
            put_string(out, rt_text_string(&other_arguments));
            rt_text_putc(out, ']');
        }
    }
    if (other_name.failed || other_arguments.failed) out->failed = true;
    rt_text_free(&other_name);
    rt_text_free(&other_arguments);
    put_field_text(out, "args", &arguments);
    put_field_text(out, "name", &name);
}

/* Only those that the page needs are in it. */
static size_t use_name(report *r, size_t name) {
    if (r->name_as[name] == RT_NONE) {
        r->name_as[name] = r->name_count;
        r->names[r->name_count++] = name;
    }
    return r->name_as[name];
}

/* No system has longer names, but a record can. */
#define LONGEST_NAME 4000

static void put_name(rt_text *out, const rt_trace_name *name) {
    if (name->length <= LONGEST_NAME) {
        put_string(out, name->text);
        return;
    }
    rt_text cut = {0};
    size_t length = LONGEST_NAME;
    while (length && ((unsigned char)name->text[length] & 0xC0) == 0x80) length--;
    rt_text_add(&cut, name->text, length);
    rt_text_put(&cut, "...");
    put_text(out, &cut);
}

/* [name, does it matter, what A saw, when, what B saw, when] */
static void put_entry(report *r, const rt_trace_entry *e) {
    rt_text *out = &r->out;
    put_comma(out);
    rt_text_format(out, "[%zu,%d", use_name(r, e->name), e->matters);
    for (int side = 0; side < r->trace.runs; side++) {
        const rt_trace_seen *seen = &e->runs[side];
        if (seen->word == RT_NONE) rt_text_put(out, ",-1,0");
        else rt_text_format(out, ",%zu,%" PRIu64, use_name(r, seen->word), seen->time);
    }
    rt_text_putc(out, ']');
}

/*
 * [name, what, when] of the last thing that did not work and that matters, if the program failed.
 * It can be one that there is no room for.
 */
static void put_last_failure(report *r, size_t row, size_t entry) {
    const rt_trace *t = &r->trace;
    const rt_trace_run *run = &t->rows[row].runs[0];
    const rt_event *exit = run->process ? run->process->exit : NULL;
    const rt_trace_entry *last = NULL;
    if (t->runs != 1 || !exit || !(exit->u.exit.signal || exit->u.exit.code)) return;
    for (; entry < t->entry_count && t->entries[entry].row == row; entry++) {
        const rt_trace_entry *e = &t->entries[entry];
        const rt_trace_seen *seen = &e->runs[0];
        if (!e->matters || seen->bad_word == RT_NONE || seen->bad_at > run->end) continue;
        if (!last || seen->bad_at >= last->runs[0].bad_at) last = e;
    }
    if (!last) return;
    /* One after the other: compilers do not agree on the order of arguments. */
    const size_t name = use_name(r, last->name), word = use_name(r, last->runs[0].bad_word);
    put_key(&r->out, "last");
    rt_text_format(&r->out, "[%zu,%zu,%" PRIu64 "]", name, word, last->runs[0].bad_at);
}

typedef struct budget {
    size_t important;
    size_t quiet;
} budget;

/* `omitted` is how many of the programs that it has started are not in the page. */
static void put_program(report *r, size_t row, size_t omitted, size_t *entry, budget *left) {
    static const char *const kinds[RT_TRACE_KINDS] = {"files", "net", "vars"};
    const rt_trace *t = &r->trace;
    const rt_trace_row *one = &t->rows[row];
    rt_text *out = &r->out;
    size_t dropped = 0, parent = one->parent;
    begin_object(out);
    put_index(out, "up", parent == RT_NONE ? RT_NONE : r->shown_as[parent]);
    put_titles(out, one);
    if (one->is_missing) put_bool(out, "missing", true);
    put_key(out, "runs");
    rt_text_putc(out, '[');
    for (int side = 0; side < t->runs; side++) put_program_run(out, &one->runs[side]);
    rt_text_putc(out, ']');
    if (omitted) put_number(out, "omitted", omitted);
    put_last_failure(r, row, *entry);
    for (int kind = 0; kind < RT_TRACE_KINDS; kind++) {
        put_key(out, kinds[kind]);
        rt_text_putc(out, '[');
        for (; *entry < t->entry_count; ++*entry) {
            const rt_trace_entry *e = &t->entries[*entry];
            if (e->row != row || e->kind != (rt_trace_kind)kind) break;
            size_t *budget_of = e->matters ? &left->important : &left->quiet;
            if (!*budget_of) {
                dropped++;
                continue;
            }
            --*budget_of;
            put_entry(r, e);
        }
        rt_text_putc(out, ']');
    }
    if (dropped) put_number(out, "dropped", dropped);
    rt_text_putc(out, '}');
}

typedef struct candidate {
    size_t row;
    int rank;
    uint64_t took;
} candidate;

static int by_weight(const void *a, const void *b) {
    const candidate *x = a, *y = b;
    if (x->rank != y->rank) return x->rank > y->rank ? -1 : 1;
    if (x->took != y->took) return x->took > y->took ? -1 : 1;
    return x->row < y->row ? -1 : x->row > y->row;
}

/*
 * Which rows are in the page: those that are talked about, then those that failed, then those
 * that took longest, and always their parents.
 */
static bool choose_rows(report *r, const bool *wanted) {
    const rt_trace *t = &r->trace;
    candidate *list = calloc(t->row_count + 1, sizeof *list);
    size_t count = 0;
    if (!list) return false;
    for (size_t i = 0; i < t->row_count; i++) {
        candidate one = {i, wanted[i] ? 2 : 0, 0};
        for (int side = 0; side < t->runs; side++) {
            const rt_trace_run *run = &t->rows[i].runs[side];
            const rt_event *exit = run->process ? run->process->exit : NULL;
            if (!run->process) continue;
            if (run->end - run->start > one.took) one.took = run->end - run->start;
            if (!one.rank && exit && (exit->u.exit.signal || exit->u.exit.code)) one.rank = 1;
        }
        list[i] = one;
        r->shown_as[i] = RT_NONE;
    }
    if (t->row_count > MOST_ROWS) qsort(list, t->row_count, sizeof *list, by_weight);
    for (size_t i = 0; i < t->row_count && count < MOST_ROWS; i++) {
        for (size_t up = list[i].row; up != RT_NONE && r->shown_as[up] == RT_NONE;
             up = t->rows[up].parent) {
            r->shown_as[up] = 0;
            count++;
        }
    }
    free(list);
    count = 0;
    for (size_t i = 0; i < t->row_count; i++) {
        if (r->shown_as[i] != RT_NONE) r->shown_as[i] = count++;
    }
    return true;
}

static void put_programs(report *r) {
    const rt_trace *t = &r->trace;
    rt_text *out = &r->out;
    budget left = {MOST_ENTRIES, MOST_ENTRIES};
    size_t entry = 0, hidden = 0;
    size_t *omitted = calloc(t->row_count + 1, sizeof *omitted);
    if (!omitted) {
        out->failed = true;
        return;
    }
    for (size_t i = 0; i < t->row_count; i++) {
        if (r->shown_as[i] == RT_NONE && t->rows[i].parent != RT_NONE) omitted[t->rows[i].parent]++;
    }
    put_key(out, "programs");
    rt_text_putc(out, '[');
    for (size_t i = 0; i < t->row_count; i++) {
        if (r->shown_as[i] != RT_NONE) {
            put_program(r, i, omitted[i], &entry, &left);
        } else {
            hidden++;
            while (entry < t->entry_count && t->entries[entry].row == i) entry++;
        }
    }
    free(omitted);
    rt_text_putc(out, ']');
    if (hidden) put_number(out, "hidden", hidden);
    rt_text_putc(out, '\n');
    put_key(out, "names");
    rt_text_putc(out, '[');
    for (size_t i = 0; i < r->name_count; i++) {
        put_comma(out);
        put_name(out, &t->names[r->names[i]]);
    }
    rt_text_putc(out, ']');
}

/* ---- What was different ---- */

typedef struct finding {
    const char *section;
    char *name;
    char *what; /* or NULL if there is something for the two sides */
    char *sides[2];
    size_t times;
    rt_trace_place place;
} finding;

/* Of one run the same: `what` is "wrote" or NULL. */
typedef struct findings {
    finding *list;
    size_t count;
    size_t capacity;
    size_t more; /* those that are too many */
    size_t in_section;
    bool failed;
} findings;

static char *copy_of(findings *f, const char *s) {
    if (!s) return NULL;
    char *copy = malloc(strlen(s) + 1);
    if (copy) strcpy(copy, s);
    else f->failed = true;
    return copy;
}

static finding *add_finding(findings *f, const char *section, const char *name, const char *what) {
    /* Those of one section come one after the other. */
    if (!f->count || strcmp(f->list[f->count - 1].section, section) != 0) f->in_section = 0;
    if (f->in_section == MOST_FINDINGS) {
        f->more++;
        return NULL;
    }
    f->in_section++;
    if (f->count == f->capacity) {
        size_t bigger = f->capacity ? f->capacity * 2 : 32;
        finding *list = realloc(f->list, bigger * sizeof *list);
        if (!list) {
            f->failed = true;
            return NULL;
        }
        f->list = list;
        f->capacity = bigger;
    }
    finding *one = &f->list[f->count++];
    memset(one, 0, sizeof *one);
    one->section = section;
    one->name = copy_of(f, name);
    one->what = copy_of(f, what);
    one->place = nowhere;
    one->times = 1;
    return one;
}

static void free_findings(findings *f) {
    for (size_t i = 0; i < f->count; i++) {
        free(f->list[i].name);
        free(f->list[i].what);
        free(f->list[i].sides[0]);
        free(f->list[i].sides[1]);
    }
    free(f->list);
}

/* The library of the same name was found in another place: each run has a path of its own. */
static rt_trace_place find_paths(const rt_trace *t, char *const paths[2]) {
    rt_trace_place place = nowhere, other = nowhere;
    const char *const words[2][2] = {{"", NULL}, {NULL, ""}};
    for (int side = 0; side < 2; side++) {
        if (!paths[side] ||
            !rt_trace_find(t, paths[side], strlen(paths[side]), words[side], true, &other)) {
            continue;
        }
        if (place.row == RT_NONE) {
            place = other;
        } else if (place.row == other.row) {
            place.time[side] = other.time[side];
            place.has_time[side] = true;
        }
    }
    return place;
}

static uint64_t hash_name(const char *name) {
    return rt_hash(0, name, strlen(name));
}

/* Where each program ran first. */
static void find_programs(report *r) {
    const rt_trace *t = &r->trace;
    rt_map known = {NULL, 0, 0}; /* hashes of paths: most programs run many times */
    for (size_t i = 0; i < t->row_count; i++) {
        for (int side = 0; side < t->runs; side++) {
            const rt_process *process = t->rows[i].runs[side].process;
            for (const rt_program *p = process ? process->first : NULL; p; p = p->next) {
                const char *paths[] = {p->event->u.process.path, p->event->u.process.script};
                for (int k = 0; k < 2; k++) {
                    const size_t count = known.count;
                    if (!paths[k]) continue;
                    if (!rt_map_add(&known, hash_name(paths[k]), 0)) r->out.failed = true;
                    if (known.count == count) continue;
                    rt_text shown = {0};
                    rt_show_path(&shown, paths[k], false);
                    const uint64_t key = hash_name(rt_text_string(&shown));
                    if (shown.failed || !rt_map_add(&r->programs, key, i)) r->out.failed = true;
                    rt_text_free(&shown);
                }
            }
        }
    }
    rt_map_free(&known);
}

/* The program itself was another one. That is no file that somebody has read. */
static rt_trace_place find_program(const report *r, const char *path) {
    const size_t *row = rt_map_find(&r->programs, hash_name(path));
    rt_trace_place place = nowhere;
    if (!row) return place;
    place.row = *row;
    for (int side = 0; side < r->trace.runs; side++) {
        const rt_trace_run *run = &r->trace.rows[*row].runs[side];
        place.has_time[side] = run->process != NULL;
        place.time[side] = run->start;
    }
    return place;
}

/* Where a row of the comparison is in the timeline. */
static rt_trace_place find_row(const report *r, const rt_row *row, bool is_variable) {
    const rt_trace *t = &r->trace;
    const bool split = row->sides[0] || row->sides[1];
    /* "wrote 10 in A, 9 in B" */
    const char *both = strncmp(row->what, "wrote ", 6) == 0     ? "written"
                       : strncmp(row->what, "deleted ", 8) == 0 ? "deleted"
                                                                : "";
    const char *const words[2] = {split ? row->sides[0] : both, split ? row->sides[1] : both};
    rt_trace_place place = nowhere;
    if (row->process[0] != RT_NO_PROCESS || row->process[1] != RT_NO_PROCESS) {
        return place_of(t, row->process, row->is_exit);
    }
    if (rt_trace_find(t, row->name, strlen(row->name), words, true, &place)) return place;
    if (split) place = find_paths(t, row->sides);
    /* Nobody has asked for it, but the command was started with it. */
    if (place.row == RT_NONE && is_variable && t->row_count) place.row = 0;
    return place.row == RT_NONE ? find_program(r, row->name) : place;
}

static void add_rows(findings *f, const report *r, const char *title, rt_rows *rows,
                     bool is_variable) {
    rt_rows_sort(rows);
    for (size_t i = 0; i < rows->count; i++) {
        const rt_row *row = &rows->list[i];
        const bool split = row->sides[0] || row->sides[1];
        finding *one = add_finding(f, title, row->name, split ? NULL : row->what);
        if (!one) continue;
        one->sides[0] = copy_of(f, row->sides[0]);
        one->sides[1] = copy_of(f, row->sides[1]);
        one->times = row->times;
        one->place = find_row(r, row, is_variable);
    }
}

/* Files that are shown together, each with the same thing done to them. */
typedef struct file_list {
    const char *title;
    const char *what; /* or NULL if the title says it */
    const char *word; /* the same for rt_trace_find */
    const char *one, *many; /* what to call them */
} file_list;

/* Each line is a file, or a directory with many. `side` is -1 if there is only one run. */
static void add_files(findings *f, const rt_trace *t, const file_list *list, rt_tree *tree,
                      int side) {
    rt_text lines = {0};
    if (!tree->top.first_child) return;
    rt_show_files(&lines, tree, "", list->one ? list->one : "file", list->many, MOST_LINES);
    if (lines.failed) f->failed = true;
    char *line = lines.data;
    while (line && *line) {
        char *end = line + strcspn(line, "\n");
        const bool last = !*end;
        *end = '\0';
        finding *one = add_finding(f, list->title, line, side < 0 ? list->what : NULL);
        if (one) {
            one->place = find_files(t, line, list->word, side < 0 ? 0 : side);
            if (side >= 0) one->sides[side] = copy_of(f, list->what);
        }
        line = last ? NULL : end + 1;
    }
    rt_text_free(&lines);
}

/* What the comparison calls it, and what it is called where it happened. */
static const char *word_for(const char *verb) {
    return strcmp(verb, "wrote") == 0 ? "written" : verb[0] ? verb : "read";
}

static void find_differences(findings *f, const report *r, rt_comparison *c) {
    rt_section sections[RT_SECTIONS];
    rt_file_section files[RT_FILE_SECTIONS];
    rt_comparison_sections(c, sections);
    rt_comparison_files(c, files);
    for (int i = 0; i < RT_SECTIONS; i++) {
        add_rows(f, r, sections[i].title, sections[i].rows, sections[i].rows == &c->variables);
    }
    for (int i = 0; i < RT_FILE_SECTIONS; i++) {
        const char *verb = files[i].verb;
        const file_list list = {files[i].title, verb[0] ? verb : "read", word_for(verb), NULL,
                                NULL};
        if (i == RT_CHANGED_SECTION) add_rows(f, r, files[i].title, &c->amounts, false);
        for (int side = 0; side < 2; side++) {
            add_files(f, &r->trace, &list, &files[i].trees[side], side);
        }
    }
}

/* ---- What one run did ---- */

/* The lines are "  renamed  old -> new". */
static void add_renamed(findings *f, const rt_trace *t, const char *title, rt_summary *s) {
    char *line = s->renamed.data;
    while (line && *line) {
        static const char prefix[] = "  renamed  ", arrow[] = " -> ";
        char *end = line + strcspn(line, "\n");
        const bool last = !*end;
        *end = '\0';
        const char *names = line + strlen(prefix), *to = strstr(names, arrow);
        finding *one = add_finding(f, title, names, "renamed");
        if (one && to) {
            const size_t behind = strlen(RT_REPLACED);
            if ((size_t)(end - to) > behind && strcmp(end - behind, RT_REPLACED) == 0) {
                end[-(ptrdiff_t)behind] = '\0';
            }
            one->place = find_files(t, to + strlen(arrow), "written", 0);
        }
        line = last ? NULL : end + 1;
    }
}

static void add_changes(findings *f, const rt_trace *t, rt_summary *s) {
    static const char title[] = "Changed";
    static const file_list changed = {title, "changed", "written", NULL, NULL};
    static const file_list written = {title, "wrote", "written", NULL, NULL};
    static const file_list made = {title, "created", "created", "directory", "directories"};
    static const file_list deleted = {title, "deleted", "deleted", NULL, NULL};
    const char *nothing = rt_summary_nothing(s);
    rt_text text = {0};
    add_files(f, t, &changed, &s->lists[RT_LIST_CHANGED], -1);
    add_files(f, t, &written, &s->lists[RT_LIST_WRITTEN], -1);
    add_files(f, t, &made, &s->lists[RT_LIST_MADE], -1);
    add_files(f, t, &deleted, &s->lists[RT_LIST_DELETED], -1);
    add_renamed(f, t, title, s);
    if (s->renames > s->options->rename_lines) {
        rt_show_count(&text, s->renames - s->options->rename_lines, "more file", NULL);
        add_finding(f, title, rt_text_string(&text), "renamed");
        rt_text_clear(&text);
    }
    if (nothing) add_finding(f, title, nothing, NULL);
    if (s->cache_changed) {
        rt_show_count(&text, s->cache_changed, "cache file", NULL);
        add_finding(f, title, rt_text_string(&text), "changed");
        rt_text_clear(&text);
    }
    if (s->temporary) {
        rt_show_count(&text, s->temporary, "temporary file", NULL);
        rt_text_put(&text, ", then deleted");
        add_finding(f, title, rt_text_string(&text), "wrote");
    }
    if (text.failed) f->failed = true;
    rt_text_free(&text);
}

static void add_peer(findings *f, const rt_trace *t, const rt_peer *peer, rt_result result) {
    const char *const words[2] = {rt_network_verb(peer, result), NULL};
    rt_text place = {0};
    rt_network_show_place(&place, peer);
    finding *one = add_finding(f, "Network", rt_text_string(&place), words[0]);
    if (one) rt_trace_find(t, rt_text_string(&place), place.length, words, false, &one->place);
    if (place.failed) f->failed = true;
    rt_text_free(&place);
}

/* What failed first, if the command did. */
static void add_network(findings *f, const rt_trace *t, const rt_summary *s) {
    const rt_network *n = &s->network;
    for (int pass = 0; pass < 2; pass++) {
        for (size_t i = 0; i < n->count; i++) {
            const rt_peer *peer = &n->list[i];
            const rt_result best = rt_network_outcome(peer);
            const bool worked = best == RT_RESULT_OK || best == RT_RESULT_PENDING;
            const bool matters = rt_network_matters(n, peer);
            if (matters && worked != ((pass == 0) == s->failed)) add_peer(f, t, peer, best);
            /* That a port is taken matters even if the rest is of no interest. */
            if (peer->broken && best == RT_RESULT_OK && (pass == 0) == s->failed &&
                (matters || peer->op == RT_NET_LISTEN)) {
                add_peer(f, t, peer, peer->broken_result);
            }
        }
    }
}

static void add_variables(findings *f, const rt_trace *t, const rt_variables *v) {
    for (int pass = 0; pass < 2; pass++) {
        const bool set = pass == 0;
        for (size_t i = 0; i < v->count; i++) {
            const rt_variable *one = &v->list[i];
            const char *const words[2] = {set ? "set" : "not set", NULL};
            rt_text raw = {0}, name = {0};
            if (!(set ? one->set : one->missing) || !rt_variable_matters(v, one, set)) continue;
            rt_text_add(&raw, one->name, one->length);
            rt_show_shortened(&name, rt_text_string(&raw), 60);
            rt_trace_place place = nowhere;
            rt_trace_find(t, rt_text_string(&name), name.length, words, false, &place);
            if (set && one->value) {
                rt_text_putc(&name, '=');
                rt_show_value(&name, one->name, one->length, one->value, 60);
            }
            finding *shown = add_finding(f, "Environment variables", rt_text_string(&name),
                                         words[0]);
            if (shown) shown->place = place;
            if (raw.failed || name.failed) f->failed = true;
            rt_text_free(&raw);
            rt_text_free(&name);
        }
    }
}

/* The same sections in the same order as in the text. */
static void find_actions(findings *f, const rt_trace *t, rt_summary *s, const rt_variables *v) {
    static const file_list opened = {"Opened for writing", NULL, "written", NULL,
                                     NULL};
    static const file_list config = {"Configuration read", NULL, "read", NULL, NULL};
    static const struct {
        rt_list id;
        file_list list;
    } rest[] = {
        {RT_LIST_MISSING, {"Not found", NULL, "not found", NULL, NULL}},
        {RT_LIST_ASKED, {"Not found", NULL, "not found", NULL, NULL}},
        {RT_LIST_READ_DENIED, {"Not allowed", "read", "not allowed to read", NULL, NULL}},
        {RT_LIST_WRITE_DENIED, {"Not allowed", "change", "not allowed to change", NULL, NULL}},
        {RT_LIST_CHECK_DENIED,
         {"No access", NULL, "no access", NULL, NULL}},
        {RT_LIST_READ_FAILED,
         {"Failed", "read", "failed to read", NULL, NULL}},
        {RT_LIST_WRITE_FAILED,
         {"Failed", "change", "failed to change", NULL, NULL}},
        {RT_LIST_OTHER, {"Other files read", NULL, "read", NULL, NULL}},
    };
    add_changes(f, t, s);
    add_files(f, t, &opened, &s->lists[RT_LIST_OPENED], -1);
    add_network(f, t, s);
    add_files(f, t, &config, &s->lists[RT_LIST_CONFIG], -1);
    add_variables(f, t, v);
    for (size_t i = 0; i < sizeof rest / sizeof *rest; i++) {
        if (rest[i].id == RT_LIST_ASKED && !s->asked) continue;
        add_files(f, t, &rest[i].list, &s->lists[rest[i].id], -1);
    }
}

/* ---- The page ---- */

static void put_findings(report *r, const char *key, const findings *f) {
    rt_text *out = &r->out;
    put_key(out, key);
    rt_text_putc(out, '[');
    for (size_t i = 0; i < f->count; i++) {
        const finding *one = &f->list[i];
        begin_object(out);
        put_field(out, "section", one->section);
        put_field(out, "name", one->name ? one->name : "");
        if (one->what) put_field(out, "what", one->what);
        if (one->sides[0]) put_field(out, "a", one->sides[0]);
        if (one->sides[1]) put_field(out, "b", one->sides[1]);
        if (one->times > 1) put_number(out, "times", one->times);
        put_place(r, &one->place);
        rt_text_putc(out, '}');
    }
    rt_text_putc(out, ']');
    if (f->more) put_number(out, "more", f->more);
    if (f->failed) out->failed = true;
}

/* Base64 of the SHA-256 of a part of the page, as browsers want to have it. */
static void put_hash(rt_text *out, const rt_text *part) {
    static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    unsigned char digest[RT_SHA256_SIZE + 1];
    rt_sha256 hash;
    rt_sha256_begin(&hash);
    rt_sha256_add(&hash, rt_text_string(part), part->length);
    rt_sha256_end(&hash, digest);
    digest[RT_SHA256_SIZE] = 0;
    rt_text_put(out, "sha256-");
    for (size_t i = 0; i < RT_SHA256_SIZE; i += 3) {
        const unsigned long bits = (unsigned long)digest[i] << 16 |
                                   (unsigned long)digest[i + 1] << 8 |
                                   (i + 2 < RT_SHA256_SIZE ? digest[i + 2] : 0UL);
        rt_text_putc(out, digits[bits >> 18 & 63]);
        rt_text_putc(out, digits[bits >> 12 & 63]);
        rt_text_putc(out, digits[bits >> 6 & 63]);
        rt_text_putc(out, i + 2 < RT_SHA256_SIZE ? digits[bits & 63] : '=');
    }
}

/* Browsers take the hash without the line ends of Windows. */
static rt_text part_of(const unsigned char *data, size_t size) {
    rt_text part = {0};
    const char *s = (const char *)data;
    while (size) {
        const char *end = memchr(s, '\r', size);
        const size_t length = end ? (size_t)(end - s) : size;
        rt_text_add(&part, s, length);
        s += length + (end != NULL);
        size -= length + (end != NULL);
    }
    return part;
}

static rt_status make_page(report *r, rt_text *page, rt_error *err) {
    rt_text html = part_of(rt_page_html, rt_page_html_size);
    rt_text css = part_of(rt_page_css, rt_page_css_size);
    rt_text js = part_of(rt_page_js, rt_page_js_size);
    rt_text css_hash = {0}, js_hash = {0};
    put_hash(&css_hash, &css);
    put_hash(&js_hash, &js);
    const struct {
        const char *name;
        const rt_text *text;
    } parts[] = {{"@STYLE_HASH@", &css_hash}, {"@SCRIPT_HASH@", &js_hash}, {"@STYLE@", &css},
                 {"@SCRIPT@", &js},           {"@DATA@", &r->out}};
    const char *s = rt_text_string(&html);
    while (*s) {
        const size_t length = strcspn(s, "@");
        const rt_text *text = NULL;
        rt_text_add(page, s, length);
        s += length;
        for (size_t i = 0; *s && i < sizeof parts / sizeof *parts && !text; i++) {
            if (strncmp(s, parts[i].name, strlen(parts[i].name)) != 0) continue;
            text = parts[i].text;
            s += strlen(parts[i].name);
        }
        if (text) rt_text_add(page, rt_text_string(text), text->length);
        else if (*s) rt_text_putc(page, *s++);
    }
    const bool failed = html.failed || css.failed || js.failed || css_hash.failed ||
                        js_hash.failed || page->failed || r->out.failed;
    rt_text_free(&html);
    rt_text_free(&css);
    rt_text_free(&js);
    rt_text_free(&css_hash);
    rt_text_free(&js_hash);
    return failed ? rt_fail(err, RT_ERR_NOMEM, 0, "out of memory") : RT_OK;
}

/* What Runtell could not see. Takes what is known already, so that it is not worked out again. */
static void put_gaps(rt_text *out, const rt_trace_source *source) {
    static const rt_summary_options options = {false, false, NULL, 0};
    rt_summary s;
    memset(&s, 0, sizeof s);
    s.record = source->record;
    s.options = &options;
    s.programs = *source->programs;
    rt_summary_gaps(&s);
    put_comma(out);
    rt_text_putc(out, '[');
    put_lines(out, &s.out);
    rt_text_putc(out, ']');
    rt_text_free(&s.out);
}

/* `left` is what was left out. */
static rt_status make_report(report *r, const rt_trace_source *sources, int runs,
                             const findings *f, const rt_text *left, rt_text *page,
                             rt_error *err) {
    rt_trace *t = &r->trace;
    rt_text *data = &r->out;
    bool *wanted = calloc(t->row_count + 1, sizeof *wanted);
    r->shown_as = malloc((t->row_count + 1) * sizeof *r->shown_as);
    r->name_as = malloc((t->name_count + 1) * sizeof *r->name_as);
    r->names = malloc((t->name_count + 1) * sizeof *r->names);
    if (!wanted || !r->shown_as || !r->name_as || !r->names) {
        free(wanted);
        return rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
    }
    for (size_t i = 0; i < t->name_count; i++) r->name_as[i] = RT_NONE;
    for (size_t i = 0; i < f->count; i++) {
        const rt_trace_place *place = &f->list[i].place;
        if (place->row != RT_NONE) wanted[place->row] = true;
        rt_trace_matters(t, place);
    }
    rt_trace_sort(t);
    const bool chosen = choose_rows(r, wanted);
    free(wanted);
    if (!chosen) return rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");

    rt_text_putc(data, '{');
    put_field(data, "tool", r->options->version);
    put_number(data, "end", t->end);
    put_key(data, "runs");
    rt_text_putc(data, '[');
    for (int side = 0; side < runs; side++) put_run(r, side, &sources[side]);
    rt_text_putc(data, ']');
    put_findings(r, runs == 2 ? "findings" : "summary", f);
    if (r->lacks_contents) put_bool(data, "contents", false);
    if (r->ends_differ) put_bool(data, "same_exit", false);
    put_field(data, "left", rt_text_string(left));
    put_key(data, "gaps");
    rt_text_putc(data, '[');
    for (int side = 0; side < runs; side++) put_gaps(data, &sources[side]);
    rt_text_putc(data, ']');
    put_programs(r);
    rt_text_putc(data, '}');
    if (left->failed) data->failed = true;
    return make_page(r, page, err);
}

static void free_report(report *r) {
    rt_trace_free(&r->trace);
    rt_text_free(&r->out);
    rt_map_free(&r->programs);
    free(r->shown_as);
    free(r->name_as);
    free(r->names);
}

rt_status rt_report_show(const rt_record *record, const rt_report_options *options, rt_text *page,
                         rt_error *err) {
    static const rt_summary_options summary_options = {false, false, NULL, MOST_LINES};
    report r;
    rt_summary s;
    rt_variables v;
    findings f;
    memset(&r, 0, sizeof r);
    memset(&v, 0, sizeof v);
    memset(&f, 0, sizeof f);
    r.options = options;
    rt_status status = rt_summary_make(&s, record, &summary_options, err);
    if (status == RT_OK) status = rt_variables_collect(&v, record, false, err);
    if (status == RT_OK) {
        rt_variables_add_values(&v, record);
        const rt_trace_source source = {record, &s.programs, &s.network, &v, NULL, NULL};
        status = rt_trace_collect(&r.trace, &source, 1, err);
        if (status == RT_OK) {
            find_actions(&f, &r.trace, &s, &v);
            rt_summary_rest(&s);
            if (v.failed) f.failed = true;
            status = make_report(&r, &source, 1, &f, &s.out, page, err);
        }
    }
    free_findings(&f);
    free_report(&r);
    rt_variables_free(&v);
    rt_summary_free(&s);
    return status;
}

rt_status rt_report_diff(const rt_record *a, const rt_record *b, const rt_report_options *options,
                         rt_text *page, bool *differs, rt_error *err) {
    const rt_diff_options diff_options = {false, false, {options->names[0], options->names[1]}};
    report r;
    rt_comparison c;
    findings f;
    memset(&r, 0, sizeof r);
    memset(&f, 0, sizeof f);
    r.options = options;
    rt_status status = rt_comparison_make(&c, a, b, &diff_options, err);
    if (status == RT_OK) {
        rt_trace_source sources[2];
        for (int side = 0; side < 2; side++) {
            const rt_side *s = &c.sides[side];
            const rt_trace_source source = {s->record,     &s->programs, &s->network,
                                            &s->variables, &s->made,     s->partner};
            sources[side] = source;
        }
        *differs = c.differs || !c.same_exit;
        status = rt_trace_collect(&r.trace, sources, 2, err);
        if (status == RT_OK) {
            find_programs(&r);
            find_differences(&f, &r, &c);
            rt_comparison_rest(&c);
            r.lacks_contents = !c.has_contents;
            r.ends_differ = !c.same_exit;
            status = make_report(&r, sources, 2, &f, &c.out, page, err);
        }
    }
    free_findings(&f);
    free_report(&r);
    rt_comparison_free(&c);
    return status;
}
