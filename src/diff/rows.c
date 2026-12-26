#include "rows.h"

#include "display.h"

#include <stdlib.h>
#include <string.h>

#define WIDEST 40

typedef struct rt_row {
    char *name;
    char *what;
    int rank;
    size_t order;
    size_t times;
} row;

static bool take(rt_text *text, char **string) {
    if (!text->data) rt_text_put(text, "");
    bool ok = !text->failed && text->data;
    if (ok) *string = text->data;
    else rt_text_free(text);
    memset(text, 0, sizeof *text);
    return ok;
}

void rt_rows_add(rt_rows *rows, int rank, rt_text *name, rt_text *what) {
    row new_one = {NULL, NULL, rank, rows->count, 1};
    bool ok = take(name, &new_one.name);
    ok = take(what, &new_one.what) && ok;
    if (ok && rows->count == rows->capacity) {
        size_t bigger = rows->capacity ? rows->capacity * 2 : 16;
        row *list = realloc(rows->list, bigger * sizeof *list);
        if (list) {
            rows->list = list;
            rows->capacity = bigger;
        }
        ok = list != NULL;
    }
    size_t *index = NULL;
    if (ok) {
        uint64_t key = rt_hash(0, new_one.name, strlen(new_one.name) + 1);
        index = rt_map_add(&rows->known, rt_hash(key, new_one.what, strlen(new_one.what)),
                           rows->count);
        ok = index != NULL;
    }
    if (ok && *index == rows->count) {
        rows->list[rows->count++] = new_one;
        return;
    }
    if (ok) rows->list[*index].times++;
    else rows->failed = true;
    free(new_one.name);
    free(new_one.what);
}

static int by_rank(const void *a, const void *b) {
    const row *x = a, *y = b;
    if (x->rank != y->rank) return x->rank < y->rank ? -1 : 1;
    return x->order < y->order ? -1 : x->order > y->order;
}

/* Bytes that continue a UTF-8 character take no place of their own. */
static size_t width_of(const char *s) {
    size_t width = 0;
    for (; *s; s++) width += ((unsigned char)*s & 0xc0) != 0x80;
    return width;
}

void rt_rows_show(rt_rows *rows, rt_text *out, size_t lines) {
    size_t shown = rows->count <= lines ? rows->count : lines - 1; /* one line for the rest */
    size_t widest = 0;
    if (rows->failed) out->failed = true;
    if (rows->count) qsort(rows->list, rows->count, sizeof *rows->list, by_rank);
    for (size_t i = 0; i < shown; i++) {
        size_t width = width_of(rows->list[i].name);
        if (width > widest && width <= WIDEST) widest = width;
    }
    for (size_t i = 0; i < shown; i++) {
        const row *r = &rows->list[i];
        size_t width = width_of(r->name);
        rt_text_put(out, "  ");
        rt_text_put(out, r->name);
        rt_text_format(out, "%*s", width < widest ? (int)(widest - width + 2) : 2, "");
        rt_text_put(out, r->what);
        if (r->times > 1) rt_text_format(out, "  (x%zu)", r->times);
        rt_text_putc(out, '\n');
    }
    if (shown < rows->count) {
        rt_text_put(out, "  and ");
        rt_show_count(out, rows->count - shown, "more", "more");
        rt_text_putc(out, '\n');
    }
}

void rt_rows_free(rt_rows *rows) {
    for (size_t i = 0; i < rows->count; i++) {
        free(rows->list[i].name);
        free(rows->list[i].what);
    }
    free(rows->list);
    rt_map_free(&rows->known);
    memset(rows, 0, sizeof *rows);
}
