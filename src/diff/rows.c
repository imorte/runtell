#include "rows.h"

#include "display.h"

#include <stdlib.h>
#include <string.h>

#define WIDEST 40

void rt_put_both(rt_text *out, const char *a, const char *b) {
    rt_text_put(out, a);
    rt_text_put(out, " in A, ");
    rt_text_put(out, b);
    rt_text_put(out, " in B");
}

const char *rt_only_in(int side) {
    return side ? " only in B" : " only in A";
}

static bool take(rt_text *text, char **string) {
    if (!text->data) rt_text_put(text, "");
    bool ok = !text->failed && text->data;
    if (ok) *string = text->data;
    else rt_text_free(text);
    memset(text, 0, sizeof *text);
    return ok;
}

static void free_row(rt_row *row) {
    free(row->name);
    free(row->what);
    free(row->sides[0]);
    free(row->sides[1]);
}

static rt_row *add(rt_rows *rows, bool ok, rt_row *new_one) {
    new_one->process[0] = new_one->process[1] = RT_NO_PROCESS;
    new_one->order = rows->count;
    new_one->times = 1;
    if (ok && rows->count == rows->capacity) {
        size_t bigger = rows->capacity ? rows->capacity * 2 : 16;
        rt_row *list = realloc(rows->list, bigger * sizeof *list);
        if (list) {
            rows->list = list;
            rows->capacity = bigger;
        }
        ok = list != NULL;
    }
    size_t *index = NULL;
    if (ok) {
        uint64_t key = rt_hash(0, new_one->name, strlen(new_one->name) + 1);
        index = rt_map_add(&rows->known, rt_hash(key, new_one->what, strlen(new_one->what)),
                           rows->count);
        ok = index != NULL;
    }
    if (ok && *index == rows->count) {
        rows->list[rows->count] = *new_one;
        return &rows->list[rows->count++];
    }
    if (!ok) rows->failed = true;
    free_row(new_one);
    if (!ok) return NULL;
    rows->list[*index].times++;
    return &rows->list[*index];
}

rt_row *rt_rows_add(rt_rows *rows, int rank, rt_text *name, rt_text *what) {
    rt_row row = {0};
    row.rank = rank;
    bool ok = take(name, &row.name);
    ok = take(what, &row.what) && ok;
    return add(rows, ok, &row);
}

rt_row *rt_rows_add_both(rt_rows *rows, int rank, rt_text *name, rt_text *a, rt_text *b) {
    rt_row row = {0};
    rt_text what = {0};
    row.rank = rank;
    rt_put_both(&what, rt_text_string(a), rt_text_string(b));
    bool ok = take(name, &row.name);
    ok = take(&what, &row.what) && ok;
    ok = take(a, &row.sides[0]) && ok;
    ok = take(b, &row.sides[1]) && ok;
    return add(rows, ok, &row);
}

rt_row *rt_rows_add_single(rt_rows *rows, int rank, rt_text *name, const char *what, int side) {
    rt_row row = {0};
    rt_text whole = {0}, own = {0};
    row.rank = rank;
    rt_text_put(&whole, what);
    rt_text_put(&whole, rt_only_in(side));
    rt_text_put(&own, what);
    bool ok = take(name, &row.name);
    ok = take(&whole, &row.what) && ok;
    ok = take(&own, &row.sides[side]) && ok;
    return add(rows, ok, &row);
}

static int by_rank(const void *a, const void *b) {
    const rt_row *x = a, *y = b;
    if (x->rank != y->rank) return x->rank < y->rank ? -1 : 1;
    return x->order < y->order ? -1 : x->order > y->order;
}

/* Bytes that continue a UTF-8 character take no place of their own. */
static size_t width_of(const char *s) {
    size_t width = 0;
    for (; *s; s++) width += ((unsigned char)*s & 0xc0) != 0x80;
    return width;
}

void rt_rows_sort(rt_rows *rows) {
    if (rows->count) qsort(rows->list, rows->count, sizeof *rows->list, by_rank);
}

void rt_rows_show(rt_rows *rows, rt_text *out, size_t lines) {
    size_t shown = rows->count <= lines ? rows->count : lines - 1; /* one line for the rest */
    size_t widest = 0;
    if (rows->failed) out->failed = true;
    rt_rows_sort(rows);
    for (size_t i = 0; i < shown; i++) {
        size_t width = width_of(rows->list[i].name);
        if (width > widest && width <= WIDEST) widest = width;
    }
    for (size_t i = 0; i < shown; i++) {
        const rt_row *r = &rows->list[i];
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
    for (size_t i = 0; i < rows->count; i++) free_row(&rows->list[i]);
    free(rows->list);
    rt_map_free(&rows->known);
    memset(rows, 0, sizeof *rows);
}
