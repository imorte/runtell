/* A section of the comparison: a name and what is different about it on each line. */
#ifndef RUNTELL_ROWS_H
#define RUNTELL_ROWS_H

#include "map.h"
#include "programs.h"
#include "text.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct rt_row {
    char *name;
    char *what;     /* "read in A, not found in B" */
    char *sides[2]; /* "read" and "not found", if `what` is made of that. One can be NULL. */
    size_t process[2]; /* of each run that this is about, or RT_NO_PROCESS */
    bool is_exit; /* it is about how they ended */
    int rank;
    size_t order;
    size_t times;
} rt_row;

typedef struct rt_rows {
    rt_row *list;
    size_t count;
    size_t capacity;
    rt_map known; /* hash of a row that is there -> its index */
    bool failed;
} rt_rows;

/* "$X in A, $Y in B" */
void rt_put_both(rt_text *out, const char *a, const char *b);

/* " only in A" */
const char *rt_only_in(int side);

/*
 * All of these take the texts and leave them empty. Rows with a lower rank come first. One that
 * is there already is only counted. Returns the row, valid until the next one is added, or NULL
 * if there is no memory.
 */
rt_row *rt_rows_add(rt_rows *rows, int rank, rt_text *name, rt_text *what);

/* "$X in A, $Y in B" */
rt_row *rt_rows_add_both(rt_rows *rows, int rank, rt_text *name, rt_text *a, rt_text *b);

/* "$X only in A" */
rt_row *rt_rows_add_single(rt_rows *rows, int rank, rt_text *name, const char *what, int side);

/* Puts them in the order in which they are shown. */
void rt_rows_sort(rt_rows *rows);

/* Appends the first `lines` rows, and how many more there are. */
void rt_rows_show(rt_rows *rows, rt_text *out, size_t lines);
void rt_rows_free(rt_rows *rows);

#endif
