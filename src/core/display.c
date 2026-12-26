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

void rt_show_exit(rt_text *out, int64_t code, int signal) {
    /* Only those that have the same number everywhere. */
    static const struct {
        int number;
        const char *name;
    } signals[] = {{1, "HUP"},  {2, "INT"},   {3, "QUIT"},  {4, "ILL"},   {5, "TRAP"}, {6, "ABRT"},
                   {8, "FPE"},  {9, "KILL"},  {11, "SEGV"}, {13, "PIPE"}, {14, "ALRM"},
                   {15, "TERM"}};
    if (!signal) {
        /* Crashes on Windows are codes such as 0xC0000005. */
        if (code > 0xFFFF && code <= 0xFFFFFFFF) {
            rt_text_format(out, "exit code 0x%" PRIX64, (uint64_t)code);
        } else {
            rt_text_format(out, "exit code %" PRId64, code);
        }
        return;
    }
    rt_text_format(out, "killed by signal %d", signal);
    for (size_t i = 0; i < sizeof signals / sizeof *signals; i++) {
        if (signals[i].number == signal) rt_text_format(out, " (%s)", signals[i].name);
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
    char *path;   /* NULL if the files have nothing in common */
    size_t files; /* 0 for a single file */
    bool rest;
    bool directory;
} shown_line;

static int by_place(const void *a, const void *b) {
    const shown_line *x = a, *y = b;
    int rank = place_rank(x->path) - place_rank(y->path);
    if (rank || !x->path) return rank;
    int order = strcmp(x->path, y->path);
    return order ? order : (int)x->rest - (int)y->rest;
}

static void show_line(rt_text *out, const char *prefix, const char *one, const char *many,
                      const shown_line *line) {
    rt_text_put(out, prefix);
    if (!line->path) {
        rt_show_count(out, line->files, one, many);
        rt_text_put(out, " in different places\n");
        return;
    }
    rt_show_path(out, line->path, line->directory);
    if (line->files) {
        rt_text_put(out, " (");
        rt_show_count(out, line->files, one, many);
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

void rt_show_files(rt_text *out, rt_tree *files, const char *prefix, const char *one,
                   const char *many, size_t lines) {
    if (files->failed) out->failed = true;
    if (!files->top.first_child || out->failed) return;
    if (lines == RT_NO_LIMIT) {
        all_files all = {out, prefix};
        rt_tree_walk(files, show_one, &all);
        if (files->failed) out->failed = true;
        return;
    }
    entry *entries = calloc(lines + 1, sizeof *entries);
    shown_line *shown = calloc(lines + 1, sizeof *shown);
    size_t count = 0;
    if (entries && shown) {
        rt_tree_count(files, RT_SHOW_FILE);
        count = choose_entries(files, entries, lines);
    } else {
        out->failed = true;
    }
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
    if (!out->failed) {
        qsort(shown, count, sizeof *shown, by_place);
        for (size_t i = 0; i < count; i++) show_line(out, prefix, one, many, &shown[i]);
    }
    for (size_t i = 0; i < count; i++) free(shown[i].path);
    free(shown);
    free(entries);
}
