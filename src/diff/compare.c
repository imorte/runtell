#include "compare.h"

#include "display.h"

#include "runtell/observer.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

/* ---- For all parts ---- */

void rt_put_both(rt_text *out, const char *a, const char *b) {
    rt_text_put(out, a);
    rt_text_put(out, " in A, ");
    rt_text_put(out, b);
    rt_text_put(out, " in B");
}

const char *rt_only_in(int side) {
    return side ? " only in B" : " only in A";
}

const rt_content *rt_find_content(const rt_side *side, const char *path) {
    const size_t *index = rt_map_find(&side->contents, rt_hash(0, path, strlen(path)));
    return index ? &side->record->contents[*index] : NULL;
}

static void put_size(rt_text *out, uint64_t size) {
    static const char *const units[] = {"kB", "MB", "GB", "TB"};
    double value = (double)size / 1000;
    size_t unit = 0;
    if (size < 1000) {
        rt_text_format(out, "%u bytes", (unsigned)size);
        return;
    }
    while (value >= 999.5 && unit + 1 < sizeof units / sizeof *units) {
        value /= 1000;
        unit++;
    }
    rt_text_format(out, value < 9.95 ? "%.1f %s" : "%.0f %s", value, units[unit]);
}

bool rt_contents_differ(const rt_comparison *c, const char *path_a, const char *path_b,
                        rt_text *out) {
    const rt_content *a = rt_find_content(&c->sides[0], path_a);
    const rt_content *b = rt_find_content(&c->sides[1], path_b);
    if (!a || !b) return false;
    if (a->size == b->size && (!a->hash || !b->hash || strcmp(a->hash, b->hash) == 0)) return false;
    rt_text first = {0}, second = {0};
    put_size(&first, a->size);
    put_size(&second, b->size);
    rt_text_put(out, "other contents");
    if (strcmp(rt_text_string(&first), rt_text_string(&second)) != 0) {
        rt_text_put(out, ": ");
        rt_put_both(out, rt_text_string(&first), rt_text_string(&second));
    }
    if (first.failed || second.failed) out->failed = true;
    rt_text_free(&first);
    rt_text_free(&second);
    return true;
}

/* ---- Collecting ---- */

static rt_status collect(rt_side *s, const rt_record *record, rt_error *err) {
    s->record = record;
    rt_status status = rt_made_collect(&s->made, record, err);
    if (status == RT_OK) status = rt_activity_collect(&s->activity, record, err);
    if (status == RT_OK) status = rt_programs_collect(&s->programs, record, err);
    if (status == RT_OK) status = rt_network_collect(&s->network, record, false, err);
    if (status == RT_OK) status = rt_variables_collect(&s->variables, record, false, err);
    for (size_t i = 0; i < record->content_count && status == RT_OK; i++) {
        const char *path = record->contents[i].path;
        if (!rt_map_add(&s->contents, rt_hash(0, path, strlen(path)), i)) {
            status = rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
        }
    }
    s->blind = !(record->header.watched & RT_LOST_ENV);
    for (size_t i = 0; i < record->count && status == RT_OK; i++) {
        const rt_event *e = &record->events[i];
        if (e->type == RT_EVENT_GAP && e->u.gap.lost & RT_LOST_ENV &&
            rt_gap_matters(&s->programs, e)) {
            s->blind = true;
        }
    }
    return status;
}

static void free_side(rt_side *s) {
    rt_made_free(&s->made);
    rt_activity_free(&s->activity);
    rt_programs_free(&s->programs);
    rt_network_free(&s->network);
    rt_variables_free(&s->variables);
    rt_map_free(&s->contents);
    free(s->partner);
}

/* ---- Showing ---- */

static void heading(rt_comparison *c, const char *title) {
    rt_text_put(&c->out, c->options->color ? "\x1b[1m" : "");
    rt_text_put(&c->out, title);
    rt_text_put(&c->out, c->options->color ? "\x1b[0m\n" : "\n");
}

static void show_rows(rt_comparison *c, const char *title, rt_rows *rows, size_t lines) {
    if (rows->failed) c->out.failed = true;
    if (!rows->count) return;
    heading(c, title);
    rt_rows_show(rows, &c->out, c->options->all ? RT_NO_LIMIT : lines);
}

static bool is_empty(const rt_tree *tree) {
    return tree->top.first_child == NULL;
}

/* `verb` has a space at the end if it is not empty. */
static void show_trees(rt_comparison *c, rt_tree trees[2], const char *verb, size_t lines) {
    for (int side = 0; side < 2; side++) {
        rt_text prefix = {0};
        if (is_empty(&trees[side])) continue;
        rt_text_format(&prefix, "  %s%s  ", verb, rt_only_in(side) + 1);
        rt_show_files(&c->out, &trees[side], rt_text_string(&prefix), "file", NULL,
                      c->options->all ? RT_NO_LIMIT : lines);
        if (prefix.failed) c->out.failed = true;
        rt_text_free(&prefix);
    }
}

static uint64_t duration_of(const rt_side *s) {
    uint64_t end = 0;
    if (s->programs.count && s->programs.list[0].exit) return s->programs.list[0].exit->time_us;
    for (size_t i = 0; i < s->record->count; i++) {
        if (s->record->events[i].time_us > end) end = s->record->events[i].time_us;
    }
    return end;
}

static void show_title(rt_comparison *c) {
    for (int side = 0; side < 2; side++) {
        const rt_record *r = c->sides[side].record;
        const char *name = c->options->names[side];
        rt_text_put(&c->out, c->options->color ? "\x1b[1m" : "");
        rt_text_put(&c->out, side ? "B  " : "A  ");
        rt_show_string(&c->out, name);
        rt_text_put(&c->out, c->options->color ? "\x1b[0m: " : ": ");
        rt_show_command(&c->out, NULL, r->header.argv, 80);
        rt_text_put(&c->out, "  -> ");
        if (r->complete) rt_show_exit(&c->out, r->code, r->signal);
        else rt_text_put(&c->out, "INCOMPLETE, the record was cut short");
        rt_text_put(&c->out, " after ");
        rt_show_duration(&c->out, duration_of(&c->sides[side]));
        rt_text_putc(&c->out, '\n');
    }
    const rt_header *a = &c->sides[0].record->header, *b = &c->sides[1].record->header;
    if (!c->same_system) {
        rt_text_put(&c->out, "Different systems, ");
        rt_text_escape(&c->out, a->os, strlen(a->os));
        rt_text_putc(&c->out, ' ');
        rt_text_escape(&c->out, a->arch, strlen(a->arch));
        rt_text_put(&c->out, " and ");
        rt_text_escape(&c->out, b->os, strlen(b->os));
        rt_text_putc(&c->out, ' ');
        rt_text_escape(&c->out, b->arch, strlen(b->arch));
        rt_text_put(&c->out, ": their own programs, libraries and files are not compared\n");
    }
}

/* Programs that could not be watched in one of the runs, but could in the other. */
static void show_gaps(rt_comparison *c) {
    rt_map gaps[2] = {{NULL, 0, 0}, {NULL, 0, 0}};
    for (int pass = 0; pass < 2; pass++) {
        for (int side = 0; side < 2; side++) {
            const rt_side *s = &c->sides[side];
            size_t count = 0;
            for (size_t i = 0; i < s->record->count; i++) {
                const rt_event *e = &s->record->events[i];
                if (e->type != RT_EVENT_GAP || e->u.gap.reason == RT_GAP_RUNNING) continue;
                if (!rt_gap_matters(&s->programs, e)) continue;
                const char *name = rt_base_name(rt_gap_name(&s->programs, e));
                uint64_t key = rt_hash(0, name, strlen(name));
                if (!pass) {
                    if (!rt_map_add(&gaps[side], key, 0)) c->out.failed = true;
                    continue;
                }
                size_t *shown = rt_map_find(&gaps[side], key);
                if (!shown || *shown || rt_map_find(&gaps[!side], key)) continue;
                *shown = 1;
                if (++count > 3) continue;
                rt_text_put(&c->out, count > 1 ? ", " : "Careful: in ");
                if (count == 1) {
                    rt_text_put(&c->out, side ? "B" : "A");
                    rt_text_put(&c->out, " Runtell could not see everything that these did: ");
                }
                rt_show_string(&c->out, name);
            }
            if (count > 3) rt_text_format(&c->out, " and %zu more", count - 3);
            if (count) rt_text_putc(&c->out, '\n');
        }
    }
    rt_map_free(&gaps[0]);
    rt_map_free(&gaps[1]);
}

static void add_rest(rt_comparison *c, bool *first, size_t count, const char *one,
                     const char *many) {
    if (!count) return;
    if (*first) {
        rt_text_put(&c->out, c->options->color ? "\x1b[1mLeft out\x1b[0m" : "Left out");
        rt_text_put(&c->out, ", because it hardly ever matters: ");
    } else {
        rt_text_put(&c->out, ", ");
    }
    rt_show_count(&c->out, count, one, many);
    *first = false;
}

static void show_rest(rt_comparison *c) {
    bool first = true;
    if (!c->options->all) add_rest(c, &first, c->left_tools, "file of tools", "files of tools");
    add_rest(c, &first, c->left_caches, "file in caches", "files in caches");
    add_rest(c, &first, c->left_missing, "file only looked for in one run",
             "files only looked for in one run");
    add_rest(c, &first, c->left_variables, "variable", NULL);
    add_rest(c, &first, c->left_network, "connection", NULL);
    if (!first) rt_text_putc(&c->out, '\n');
    if (c->has_contents) return;
    const rt_record *a = c->sides[0].record, *b = c->sides[1].record;
    rt_text_format(&c->out, "What was in the files is unknown: %s before Runtell 0.3\n",
                   !a->content_count && !b->content_count ? "both records are from"
                   : a->content_count                     ? "B is from"
                                                          : "A is from");
}

static bool same_end(const rt_record *a, const rt_record *b) {
    if (a->complete != b->complete || a->code != b->code) return false;
    if (!a->signal || !b->signal) return a->signal == b->signal;
    return strcmp(a->signal, b->signal) == 0;
}

static bool has_files(const rt_tree trees[2]) {
    return !is_empty(&trees[0]) || !is_empty(&trees[1]);
}

static bool has_differences(const rt_comparison *c) {
    return c->settings.count || c->variables.count || c->programs.count || c->libraries.count ||
           c->files.count || c->network.count || c->processes.count || has_files(c->read) ||
           has_files(c->written) || has_files(c->deleted) ||
           !same_end(c->sides[0].record, c->sides[1].record);
}

static void show(rt_comparison *c, bool differs) {
    show_title(c);
    if (c->variables_first) show_rows(c, "Environment variables", &c->variables, 7);
    show_rows(c, "Settings", &c->settings, 8);
    if (!c->variables_first) show_rows(c, "Environment variables", &c->variables, 7);
    show_rows(c, "Programs", &c->programs, 6);
    show_rows(c, "Libraries", &c->libraries, 6);
    show_rows(c, "Files", &c->files, 8);
    show_rows(c, "Network", &c->network, 6);
    show_rows(c, "What programs did", &c->processes, 8);
    if (has_files(c->read)) heading(c, "Other files read");
    show_trees(c, c->read, "", 5);
    if (has_files(c->written) || has_files(c->deleted)) heading(c, "Changed");
    show_trees(c, c->written, "wrote ", 5);
    show_trees(c, c->deleted, "deleted ", 3);
    if (c->options->all && has_files(c->tools)) {
        heading(c, "Files of tools and the system");
        show_trees(c, c->tools, "", RT_NO_LIMIT);
    }
    if (!differs) heading(c, "No differences that matter");
    show_gaps(c);
    show_rest(c);
}

rt_status rt_diff_print(const rt_record *a, const rt_record *b, const rt_diff_options *options,
                        FILE *out, bool *differs, rt_error *err) {
    rt_comparison c;
    memset(&c, 0, sizeof c);
    c.options = options;
    c.same_system = strcmp(a->header.os, b->header.os) == 0 &&
                    strcmp(a->header.arch, b->header.arch) == 0;
    c.has_contents = a->content_count && b->content_count;
    for (int i = 0; i < 2; i++) {
        rt_tree_init(&c.read[i]);
        rt_tree_init(&c.written[i]);
        rt_tree_init(&c.deleted[i]);
        rt_tree_init(&c.tools[i]);
    }
    rt_status status = collect(&c.sides[0], a, err);
    if (status == RT_OK) status = collect(&c.sides[1], b, err);
    if (status == RT_OK) status = rt_made_match(&c.sides[0].made, &c.sides[1].made, err);
    if (status == RT_OK) {
        rt_compare_processes(&c);
        if (!c.out.failed) rt_compare_files(&c);
        rt_compare_variables(&c);
        rt_compare_network(&c);
        *differs = has_differences(&c);
        show(&c, *differs);
        for (int i = 0; i < 2; i++) {
            if (c.read[i].failed || c.written[i].failed || c.deleted[i].failed ||
                c.tools[i].failed) {
                c.out.failed = true;
            }
        }
        if (c.out.failed) {
            status = rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
        } else if (fwrite(c.out.data, 1, c.out.length, out) != c.out.length || fflush(out) != 0) {
            status = rt_fail(err, RT_ERR_IO, 0, "cannot write the comparison: %s", strerror(errno));
        }
    }
    for (int i = 0; i < 2; i++) {
        rt_tree_free(&c.read[i]);
        rt_tree_free(&c.written[i]);
        rt_tree_free(&c.deleted[i]);
        rt_tree_free(&c.tools[i]);
        free_side(&c.sides[i]);
    }
    rt_rows_free(&c.settings);
    rt_rows_free(&c.variables);
    rt_rows_free(&c.programs);
    rt_rows_free(&c.libraries);
    rt_rows_free(&c.files);
    rt_rows_free(&c.network);
    rt_rows_free(&c.processes);
    rt_text_free(&c.out);
    return status;
}
