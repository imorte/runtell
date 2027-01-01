#include "display.h"

#include "secrets.h"
#include "utf8.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

/* ---- Paths ---- */

/*
 * Records are masked when they are made, but one can also come from somewhere else, and a
 * summary is what people send to each other.
 */
void rt_show_path(rt_text *out, const char *raw, bool directory) {
    static const char project[] = "$PROJECT";
    size_t n = strlen(project);
    rt_text masked = {0};
    rt_mask_string(raw, &masked);
    const char *path = rt_text_string(&masked);
    if (strncmp(path, project, n) == 0 && (path[n] == '/' || path[n] == '\0')) {
        rt_text_putc(out, '.');
        path += n;
    } else if (!path[0] && !directory) {
        rt_text_put(out, "\"\"");
    }
    rt_text_escape(out, path, strlen(path));
    if (directory) rt_text_putc(out, '/');
    if (masked.failed) out->failed = true;
    rt_text_free(&masked);
}

void rt_show_string(rt_text *out, const char *s) {
    rt_text masked = {0};
    rt_mask_string(s, &masked);
    rt_text_escape(out, rt_text_string(&masked), masked.length);
    if (masked.failed) out->failed = true;
    rt_text_free(&masked);
}

const char *rt_base_name(const char *path) {
    const char *name = path;
    for (; *path; path++) {
        if ((*path == '/' || *path == '\\') && path[1]) name = path + 1;
    }
    return name;
}

void rt_show_base_name(rt_text *out, const char *path) {
    rt_text masked = {0};
    rt_mask_string(path, &masked);
    rt_show_string(out, rt_base_name(rt_text_string(&masked)));
    if (masked.failed) out->failed = true;
    rt_text_free(&masked);
}

/* ---- Commands ---- */

/* Cuts what was added after `start` so that it is not longer than `columns`. */
static void limit(rt_text *t, size_t start, size_t columns) {
    static const char dots[] = "...";
    if (t->failed || t->length - start <= columns) return;
    const char *end = t->data + t->length;
    const char *p = t->data + start;
    const char *cut = p; /* where to cut to make room for the dots */
    size_t column = 0;
    while (p < end && column < columns) {
        size_t n = rt_utf8_length(p, end);
        if (column + strlen(dots) <= columns) cut = p;
        p += n ? n : 1;
        column++;
    }
    if (p == end) return;
    t->length = (size_t)(cut - t->data);
    rt_text_put(t, dots);
}

void rt_show_shortened(rt_text *out, const char *s, size_t columns) {
    size_t start = out->length;
    rt_show_string(out, s); /* all of it: nobody would recognise a part of a secret */
    limit(out, start, columns);
}

void rt_show_value(rt_text *out, const char *name, size_t length, const char *value,
                   size_t columns) {
    rt_text both = {0}, masked = {0};
    rt_text_add(&both, name, length);
    rt_text_putc(&both, '=');
    rt_text_put(&both, value);
    rt_mask_string(rt_text_string(&both), &masked);
    /* If the name has changed, too, nobody can tell where the value begins. */
    const char *shown = rt_text_string(&masked);
    const bool found = masked.length > length && shown[length] == '=' &&
                       memcmp(shown, name, length) == 0;
    rt_show_shortened(out, found ? shown + length + 1 : "***", columns);
    if (both.failed || masked.failed) out->failed = true;
    rt_text_free(&both);
    rt_text_free(&masked);
}

static void show_argument(rt_text *out, const char *argument) {
    bool plain = argument[0] && !strpbrk(argument, " \t\r\n\"';&|<>()`");
    char quote = strchr(argument, '"') && !strchr(argument, '\'') ? '\'' : '"';
    if (!plain) rt_text_putc(out, quote);
    if (strncmp(argument, "$PROJECT", 8) == 0 && (argument[8] == '/' || !argument[8])) {
        rt_text_putc(out, '.');
        argument += 8;
    }
    while (*argument) {
        size_t n = strcspn(argument, "\"");
        rt_text_escape(out, argument, n);
        argument += n;
        if (!*argument) break;
        if (quote == '"') rt_text_putc(out, '\\');
        rt_text_putc(out, *argument++);
    }
    if (!plain) rt_text_putc(out, quote);
}

void rt_show_command(rt_text *out, const char *name, const char *const *argv, size_t columns) {
    size_t start = out->length;
    rt_mask_state mask = {0};
    rt_text masked = {0};
    if (name) {
        rt_mask_string(name, &masked);
        show_argument(out, rt_text_string(&masked));
    }
    /* Stops early: a linker can have megabytes of arguments. */
    for (size_t i = 0; argv && argv[i] && (out->length - start) / 4 <= columns; i++) {
        rt_text_clear(&masked);
        rt_mask_argument(&mask, argv[i], &masked);
        if (name && i == 0) continue;
        if (out->length > start) rt_text_putc(out, ' ');
        show_argument(out, rt_text_string(&masked));
    }
    limit(out, start, columns);
    if (masked.failed) out->failed = true;
    rt_text_free(&masked);
}

/* ---- Numbers ---- */

void rt_show_duration(rt_text *out, uint64_t us) {
    uint64_t seconds = us / 1000000;
    if (us < 1000) {
        rt_text_put(out, "less than 1 ms");
    } else if (seconds == 0) {
        rt_text_format(out, "%" PRIu64 " ms", us / 1000);
    } else if (seconds < 60) {
        rt_text_format(out, "%" PRIu64 ".%" PRIu64 " s", seconds, us / 100000 % 10);
    } else if (seconds < 3600) {
        rt_text_format(out, "%" PRIu64 " min %" PRIu64 " s", seconds / 60, seconds % 60);
    } else {
        rt_text_format(out, "%" PRIu64 " h %" PRIu64 " min", seconds / 3600, seconds / 60 % 60);
    }
}

void rt_show_exit(rt_text *out, int64_t code, const char *signal) {
    if (signal) {
        rt_text_put(out, "killed by ");
        rt_show_string(out, signal);
    } else if (code > 0xFFFF && code <= 0xFFFFFFFF) {
        /* Crashes on Windows are codes such as 0xC0000005. */
        rt_text_format(out, "exit code 0x%" PRIX64, (uint64_t)code);
    } else {
        rt_text_format(out, "exit code %" PRId64, code);
    }
}

void rt_show_count(rt_text *out, size_t count, const char *one, const char *many) {
    rt_text_format(out, "%zu %s%s", count, count != 1 && many ? many : one,
                   count != 1 && !many ? "s" : "");
}

/* ---- Files ---- */

/* One line of the result. */
typedef struct entry {
    const rt_node *node;
    size_t depth;
    size_t files;       /* children without children of their own */
    size_t directories; /* children with children */
    bool rest;          /* stands only for the files directly in the directory */
} entry;

/* A node with one child says no more than the child. */
static entry make_entry(const rt_node *node, size_t depth) {
    entry e = {node, depth, 0, 0, false};
    while (!e.node->flags && e.node->children == 1) {
        e.node = e.node->first_child;
        e.depth++;
    }
    if (e.node->flags) return e;
    for (const rt_node *child = e.node->first_child; child; child = child->next) {
        if (child->first_child) e.directories++;
        else e.files++;
    }
    return e;
}

/* How many lines the entry becomes if it is taken apart, 0 if it cannot be. */
static size_t parts(const entry *e, size_t available) {
    size_t all = e->files + e->directories;
    if (e->rest || all == 0) return 0;
    if (all <= available) return all;
    if (e->directories && e->directories < available) return e->directories + 1;
    return 0;
}

static int place_rank(const char *path) {
    if (!path) return 4;
    if (strncmp(path, "$PROJECT", 8) == 0) return 0;
    if (path[0] == '~') return 1;
    if (strncmp(path, "$TMP", 4) == 0) return 2;
    return 3;
}

typedef struct shown_line {
    char *path;      /* NULL if the files have nothing in common */
    size_t files;    /* 0 for a single file */
    size_t variants; /* 0 if it is not a group of variants */
    bool rest;
    bool directory;
    bool first; /* goes before the directory it was taken out of, if that has a line */
} shown_line;

static int by_place(const void *a, const void *b) {
    const shown_line *x = a, *y = b;
    int rank = place_rank(x->path) - place_rank(y->path);
    if (rank || !x->path) return rank;
    if (x->first != y->first) return x->first ? -1 : 1;
    int order = strcmp(x->path, y->path);
    return order ? order : (int)x->rest - (int)y->rest;
}

/* Whether a line stands for files in a directory of which some have lines of their own. */
static bool has_others(const shown_line *lines, size_t count, const shown_line *line) {
    size_t n = line->path && line->files ? strlen(line->path) : 0;
    if (n == 0) return false;
    for (size_t i = 0; i < count; i++) {
        const char *path = lines[i].path;
        if (lines[i].first && path && strncmp(path, line->path, n) == 0 && path[n] == '/') {
            return true;
        }
    }
    return false;
}

static void show_line(rt_text *out, const char *prefix, const char *one, const char *many,
                      const shown_line *line, bool others) {
    rt_text_put(out, prefix);
    if (!line->path) {
        rt_show_count(out, line->files, one, many);
        rt_text_put(out, " in different places\n");
        return;
    }
    rt_show_path(out, line->path, line->directory);
    if (line->variants) {
        rt_text_format(out, " (%zu variants)", line->variants);
    } else if (line->files) {
        rt_text_put(out, " (");
        if (others) rt_show_count(out, line->files, "other file", NULL);
        else rt_show_count(out, line->files, one, many);
        if (line->rest) rt_text_put(out, " directly in it");
        rt_text_putc(out, ')');
    }
    rt_text_putc(out, '\n');
}

typedef struct all_files {
    rt_text *out;
    const char *prefix;
} all_files;

static void show_one(void *context, rt_node *node, const char *path) {
    const all_files *all = context;
    if (!(node->flags & RT_SHOW_FILE)) return;
    rt_text_put(all->out, all->prefix);
    rt_show_path(all->out, path, (node->flags & RT_SHOW_WHOLE) != 0);
    rt_text_putc(all->out, '\n');
}

/* Takes entries apart, the ones nearest to the top first, while there is room. */
static size_t choose_entries(const rt_tree *files, entry *entries, size_t lines) {
    size_t count = 1;
    entries[0] = make_entry(&files->top, 0);
    for (;;) {
        size_t best = lines;
        for (size_t i = 0; i < count; i++) {
            if (!parts(&entries[i], lines - count + 1)) continue;
            if (best == lines || entries[i].depth < entries[best].depth) best = i;
        }
        if (best == lines) return count;
        entry e = entries[best];
        bool each_file = e.files + e.directories <= lines - count + 1;
        entries[best] = entries[--count];
        for (const rt_node *child = e.node->first_child; child; child = child->next) {
            if (each_file || child->first_child || e.files == 1) {
                entries[count++] = make_entry(child, e.depth + 1);
            }
        }
        if (!each_file && e.files > 1) {
            entry rest = {e.node, e.depth, e.files, 0, true};
            entries[count++] = rest;
        }
    }
}

/* ---- Files with a line of their own ---- */

#define TAKEN 16 /* in `flags` of a node: it has its line */

typedef struct special {
    rt_node *node;
    size_t depth;
    size_t stem; /* length of the name without its ending, or of the whole name */
} special;

typedef struct special_list {
    special *list; /* NULL while they are only counted */
    size_t count;
    size_t files;
} special_list;

static void find_special(void *context, rt_node *node, const char *path) {
    special_list *found = context;
    (void)path;
    found->files += (node->flags & (RT_SHOW_FILE | RT_SHOW_WHOLE)) != 0;
    if (!(node->flags & (RT_SHOW_ALONE | RT_SHOW_KNOWN))) return;
    if (found->list) {
        special *s = &found->list[found->count];
        s->node = node;
        s->depth = 0;
        s->stem = node->name_length;
        for (const rt_node *n = node->parent; n && !(node->flags & RT_SHOW_ALONE); n = n->parent) {
            s->depth++;
        }
        for (size_t i = node->name_length; i-- > 1 && s->depth;) {
            if (node->name[i] != '.') continue;
            s->stem = i;
            break;
        }
    }
    found->count++;
}

static bool are_variants(const special *x, const special *y) {
    return x->depth && y->depth && x->node->parent == y->node->parent && x->stem == y->stem &&
           memcmp(x->node->name, y->node->name, x->stem) == 0;
}

static int by_importance(const void *a, const void *b) {
    const special *x = a, *y = b;
    if (x->depth != y->depth) return x->depth < y->depth ? -1 : 1;
    if (x->depth && x->node->parent != y->node->parent) {
        return x->node->parent->id < y->node->parent->id ? -1 : 1;
    }
    if (x->depth && !are_variants(x, y)) {
        size_t shorter = x->stem < y->stem ? x->stem : y->stem;
        int order = memcmp(x->node->name, y->node->name, shorter);
        return order ? order : x->stem < y->stem ? -1 : 1;
    }
    return x->node->id < y->node->id ? -1 : x->node->id > y->node->id;
}

/* How many from `i` on share a line. Two are not worth hiding their names. */
static size_t sharing(const special *list, size_t count, size_t i) {
    size_t end = i + 1;
    while (end < count && are_variants(&list[i], &list[end])) end++;
    return end - i > 2 ? end - i : 1;
}

static void take(rt_text *out, special *list, size_t count, shown_line *line) {
    rt_text path = {0};
    size_t bare = 0; /* one of them has no ending: .prettierrc, .prettierrc.json */
    for (size_t i = 0; i < count; i++) {
        list[i].node->flags |= TAKEN;
        bare += list[i].stem == list[i].node->name_length;
    }
    rt_tree_path(list[0].node, &path);
    if (count > 1 && !path.failed) {
        path.length -= list[0].node->name_length - list[0].stem;
        rt_text_put(&path, bare ? "*" : ".*");
        line->variants = count;
    }
    line->directory = (list[0].node->flags & RT_SHOW_WHOLE) != 0;
    line->path = path.data;
    if (path.failed) out->failed = true;
}

/*
 * Gives special files their lines and marks them. In deeper directories those with the same
 * depth get theirs together or not at all: "./packages/ (300 files)" says more than the names
 * of six of them. "./ (300 files)" does not.
 */
static size_t take_special(rt_text *out, rt_tree *files, shown_line *shown, size_t lines) {
    special_list found = {NULL, 0, 0};
    size_t used = 0;
    rt_tree_walk(files, find_special, &found);
    if (!found.count) return 0;
    found.list = calloc(found.count, sizeof *found.list);
    if (!found.list) {
        out->failed = true;
        return 0;
    }
    size_t count = found.count, left = found.files;
    found.count = 0;
    rt_tree_walk(files, find_special, &found);
    if (found.count != count) { /* no memory for a path */
        free(found.list);
        out->failed = true;
        return 0;
    }
    qsort(found.list, count, sizeof *found.list, by_importance);
    for (size_t i = 0, end; i < count; i = end) {
        size_t needed = 0;
        for (end = i; end < count && found.list[end].depth == found.list[i].depth;) {
            if (needed && found.list[i].depth <= 2) break;
            end += sharing(found.list, count, end);
            needed++;
        }
        /* The files that are left need some lines, too. */
        size_t others = left - (end - i);
        if (used + needed + (others < lines / 3 ? others : lines / 3) > lines) break;
        for (size_t j = i, n; j < end; j += n) {
            n = sharing(found.list, count, j);
            take(out, &found.list[j], n, &shown[used++]);
        }
        left -= end - i;
    }
    for (size_t i = 0; i < used; i++) shown[i].first = left > 0;
    free(found.list);
    return used;
}

static void copy_if_left(void *context, rt_node *node, const char *path) {
    if (!node->flags || node->flags & TAKEN) return;
    rt_node *copy = rt_tree_add(context, path);
    if (copy) copy->flags = node->flags;
}

/* ---- Files in few lines ---- */

/* The files of a tree without the special ones, one line per entry. */
static size_t show_together(rt_text *out, rt_tree *files, shown_line *shown, size_t lines) {
    if (!files->top.first_child || lines == 0) return 0;
    entry *entries = calloc(lines + 1, sizeof *entries);
    if (!entries) {
        out->failed = true;
        return 0;
    }
    rt_tree_count(files, RT_SHOW_FILE);
    size_t count = choose_entries(files, entries, lines);
    for (size_t i = 0; i < count; i++) {
        const entry *e = &entries[i];
        rt_text path = {0};
        rt_tree_path(e->node, &path);
        bool group = e->node->first_child != NULL;
        shown[i].directory = group || (e->node->flags & RT_SHOW_WHOLE);
        shown[i].rest = e->rest;
        shown[i].files = e->rest ? e->files : group ? e->node->leaves : 0;
        shown[i].path = path.data; /* NULL only for the top */
        if (path.failed) out->failed = true;
    }
    free(entries);
    return count;
}

size_t rt_show_files(rt_text *out, rt_tree *files, const char *prefix, const char *one,
                     const char *many, size_t lines) {
    if (files->failed) out->failed = true;
    if (!files->top.first_child || out->failed) return 0;
    if (lines == RT_NO_LIMIT) {
        all_files all = {out, prefix};
        rt_tree_walk(files, show_one, &all);
        if (files->failed) out->failed = true;
        return 0;
    }
    rt_tree rest;
    rt_tree_init(&rest);
    shown_line *shown = calloc(lines + 1, sizeof *shown);
    size_t count = 0;
    if (shown) {
        count = take_special(out, files, shown, lines);
        if (count) rt_tree_walk(files, copy_if_left, &rest);
        count += show_together(out, count ? &rest : files, shown + count, lines - count);
    }
    if (!shown || files->failed || rest.failed) out->failed = true;
    if (!out->failed) {
        bool others = false;
        for (size_t i = 0; i < count; i++) others |= has_others(shown, count, &shown[i]);
        for (size_t i = 0; i < count; i++) shown[i].first &= others;
        qsort(shown, count, sizeof *shown, by_place);
        for (size_t i = 0; i < count; i++) {
            show_line(out, prefix, one, many, &shown[i], has_others(shown, count, &shown[i]));
        }
    }
    for (size_t i = 0; shown && i < count; i++) free(shown[i].path);
    free(shown);
    rt_tree_free(&rest);
    return count;
}
