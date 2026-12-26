#include "compare.h"

#include "display.h"

#include "runtell/observer.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

/* ---- For all parts ---- */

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
    /* Another length: made in another way. */
    const bool hashes = a->hash && b->hash && strlen(a->hash) == strlen(b->hash);
    const bool same_hash = hashes && strcmp(a->hash, b->hash) == 0;
    if (a->size == b->size && (!hashes || same_hash)) return false;
    if (same_hash) {
        /* See rt_content_fingerprint. git changes them on Windows, and nobody has to know. */
        if (!c->same_system) return false;
        rt_text_put(out, "other line ends");
        return true;
    }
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
    return status;
}

static void free_side(rt_side *s) {
    rt_made_free(&s->made);
    rt_activity_free(&s->activity);
    rt_programs_free(&s->programs);
    rt_network_free(&s->network);
    rt_variables_free(&s->variables);
    rt_map_free(&s->contents);
    rt_map_free(&s->program_files);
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

static bool has_files(const rt_tree trees[2]) {
    return !is_empty(&trees[0]) || !is_empty(&trees[1]);
}

static void show_trees(rt_comparison *c, rt_tree trees[2], const char *verb, size_t lines) {
    for (int side = 0; side < 2; side++) {
        rt_text prefix = {0};
        if (is_empty(&trees[side])) continue;
        rt_text_format(&prefix, "  %s%s%s  ", verb, *verb ? " " : "", rt_only_in(side) + 1);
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
}

static void show_systems(rt_comparison *c) {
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
    if (!*first) rt_text_put(&c->out, ", ");
    rt_show_count(&c->out, count, one, many);
    *first = false;
}

void rt_comparison_rest(rt_comparison *c) {
    bool first = true;
    add_rest(c, &first, c->left_files[RT_LEFT_TOOLS], "file of tools", "files of tools");
    add_rest(c, &first, c->left_files[RT_LEFT_CACHES], "file in caches", "files in caches");
    add_rest(c, &first, c->left_files[RT_LEFT_LOOKED], "file only looked for in one run",
             "files only looked for in one run");
    add_rest(c, &first, c->left_variables.count, "variable", NULL);
    add_rest(c, &first, c->left_network.count, "connection", NULL);
    add_rest(c, &first, c->left_arguments.count, "argument that looks random",
             "arguments that look random");
}

static void show_rest(rt_comparison *c) {
    static const char *const titles[RT_LEFT_COUNT] = {
        [RT_LEFT_TOOLS] = "Files of tools and the system",
        [RT_LEFT_CACHES] = "Files in caches",
        [RT_LEFT_LOOKED] = "Only looked for",
    };
    if (c->options->all) {
        show_rows(c, "Other variables", &c->left_variables, RT_NO_LIMIT);
        show_rows(c, "Other connections", &c->left_network, RT_NO_LIMIT);
        show_rows(c, "Arguments that look random", &c->left_arguments, RT_NO_LIMIT);
        for (int i = 0; i < RT_LEFT_COUNT; i++) {
            if (has_files(c->left[i])) heading(c, titles[i]);
            show_trees(c, c->left[i], "", RT_NO_LIMIT);
        }
        return;
    }
    const size_t start = c->out.length;
    rt_text_put(&c->out, c->options->color ? "\x1b[1mLeft out\x1b[0m" : "Left out");
    rt_text_put(&c->out, ", because it hardly ever matters: ");
    const size_t before = c->out.length;
    rt_comparison_rest(c);
    if (c->out.failed) return;
    if (c->out.length > before) rt_text_putc(&c->out, '\n');
    else c->out.data[c->out.length = start] = '\0';
}

/* Without them it can look as if all files were the same. */
static void show_missing_contents(rt_comparison *c) {
    const rt_record *a = c->sides[0].record, *b = c->sides[1].record;
    if (c->has_contents) return;
    const bool cut = (!a->content_count && !a->complete) || (!b->content_count && !b->complete);
    rt_text_put(&c->out, "What was in the files is unknown: ");
    rt_text_put(&c->out, !a->content_count && !b->content_count ? "neither record says it"
                         : a->content_count                     ? "B does not say it"
                                                                : "A does not say it");
    rt_text_put(&c->out, cut ? ", because it was cut short\n" : ", Runtell 0.2 did not look\n");
}

static bool same_end(const rt_record *a, const rt_record *b) {
    if (a->complete != b->complete || a->code != b->code) return false;
    if (!a->signal || !b->signal) return a->signal == b->signal;
    return strcmp(a->signal, b->signal) == 0;
}

static bool has_differences(const rt_comparison *c) {
    return c->settings.count || c->variables.count || c->programs.count || c->libraries.count ||
           c->files.count || c->network.count || c->processes.count || has_files(c->read) ||
           has_files(c->written) || has_files(c->deleted) || c->amounts.count;
}

void rt_comparison_sections(rt_comparison *c, rt_section sections[RT_SECTIONS]) {
    const rt_section settings = {"Settings", &c->settings, 8};
    const rt_section variables = {"Environment variables", &c->variables, 10};
    const rt_section all[RT_SECTIONS] = {
        c->variables_first ? variables : settings,
        c->variables_first ? settings : variables,
        {"Programs", &c->programs, 6},
        {"Libraries", &c->libraries, 6},
        {"Files", &c->files, 8},
        {"Network", &c->network, 6},
        {"What programs did", &c->processes, 8},
    };
    memcpy(sections, all, sizeof all);
}

void rt_comparison_files(rt_comparison *c, rt_file_section sections[RT_FILE_SECTIONS]) {
    const rt_file_section all[RT_FILE_SECTIONS] = {
        {"Other files read", "", c->read, 5},
        {"Changed", "wrote", c->written, 5},
        {"Changed", "deleted", c->deleted, 3},
    };
    memcpy(sections, all, sizeof all);
}

void rt_comparison_notes(rt_comparison *c) {
    show_systems(c);
    show_gaps(c);
    show_missing_contents(c);
}

static void show(rt_comparison *c) {
    rt_section sections[RT_SECTIONS];
    rt_file_section files[RT_FILE_SECTIONS];
    rt_comparison_sections(c, sections);
    rt_comparison_files(c, files);
    show_title(c);
    show_systems(c);
    for (int i = 0; i < RT_SECTIONS; i++) {
        show_rows(c, sections[i].title, sections[i].rows, sections[i].lines);
    }
    const char *title = NULL;
    for (int i = 0; i < RT_FILE_SECTIONS; i++) {
        const bool amounts = i == RT_CHANGED_SECTION && c->amounts.count;
        if (!amounts && !has_files(files[i].trees)) continue;
        if (!title || strcmp(title, files[i].title) != 0) heading(c, files[i].title);
        title = files[i].title;
        if (amounts) rt_rows_show(&c->amounts, &c->out, c->options->all ? RT_NO_LIMIT : 4);
        show_trees(c, files[i].trees, files[i].verb, files[i].lines);
    }
    if (!c->differs) {
        heading(c, c->same_exit ? "No differences that matter" : "No other differences");
    }
    show_gaps(c);
    show_missing_contents(c);
    show_rest(c);
}

/* All trees and all sections, so that none is forgotten. */
#define TREES (6 + 2 * RT_LEFT_COUNT)
#define SECTIONS 11

static void list_parts(rt_comparison *c, rt_tree *trees[TREES], rt_rows *sections[SECTIONS]) {
    rt_rows *const all[SECTIONS] = {
        &c->settings,  &c->variables, &c->programs,       &c->libraries,    &c->files,
        &c->network,   &c->processes, &c->amounts,        &c->left_variables, &c->left_network,
        &c->left_arguments,
    };
    memcpy(sections, all, sizeof all);
    for (int side = 0; side < 2; side++) {
        rt_tree **own = trees + side * (TREES / 2);
        own[0] = &c->read[side];
        own[1] = &c->written[side];
        own[2] = &c->deleted[side];
        for (int i = 0; i < RT_LEFT_COUNT; i++) own[3 + i] = &c->left[i][side];
    }
}

static bool write_out(const rt_text *text, FILE *out) {
    return fwrite(rt_text_string(text), 1, text->length, out) == text->length && fflush(out) == 0;
}

rt_status rt_comparison_make(rt_comparison *c, const rt_record *a, const rt_record *b,
                             const rt_diff_options *options, rt_error *err) {
    rt_tree *trees[TREES];
    rt_rows *sections[SECTIONS];
    memset(c, 0, sizeof *c);
    c->options = options;
    c->same_system = strcmp(a->header.os, b->header.os) == 0 &&
                     strcmp(a->header.arch, b->header.arch) == 0;
    c->has_contents = a->content_count && b->content_count;
    list_parts(c, trees, sections);
    for (int i = 0; i < TREES; i++) rt_tree_init(trees[i]);
    rt_status status = collect(&c->sides[0], a, err);
    if (status == RT_OK) status = collect(&c->sides[1], b, err);
    if (status == RT_OK) status = rt_made_match(&c->sides[0].made, &c->sides[1].made, err);
    if (status != RT_OK) return status;
    rt_compare_processes(c);
    if (!c->out.failed) rt_compare_files(c);
    rt_compare_variables(c);
    rt_compare_network(c);
    c->same_exit = same_end(a, b);
    c->differs = has_differences(c);
    for (int i = 0; i < TREES; i++) c->out.failed |= trees[i]->failed;
    for (int i = 0; i < SECTIONS; i++) c->out.failed |= sections[i]->failed;
    return c->out.failed ? rt_fail(err, RT_ERR_NOMEM, 0, "out of memory") : RT_OK;
}

void rt_comparison_free(rt_comparison *c) {
    rt_tree *trees[TREES];
    rt_rows *sections[SECTIONS];
    list_parts(c, trees, sections);
    for (int i = 0; i < TREES; i++) rt_tree_free(trees[i]);
    for (int i = 0; i < SECTIONS; i++) rt_rows_free(sections[i]);
    free_side(&c->sides[0]);
    free_side(&c->sides[1]);
    rt_text_free(&c->out);
}

rt_status rt_diff_print(const rt_record *a, const rt_record *b, const rt_diff_options *options,
                        FILE *out, bool *differs, rt_error *err) {
    rt_comparison c;
    rt_status status = rt_comparison_make(&c, a, b, options, err);
    if (status == RT_OK) {
        *differs = c.differs || !c.same_exit;
        show(&c);
        if (c.out.failed) {
            status = rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
        } else if (!write_out(&c.out, out)) {
            status = rt_fail(err, RT_ERR_IO, 0, "cannot write the comparison: %s",
                             strerror(errno));
        }
    }
    rt_comparison_free(&c);
    return status;
}
