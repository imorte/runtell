/* A section of the comparison: a name and what is different about it on each line. */
#ifndef RUNTELL_ROWS_H
#define RUNTELL_ROWS_H

#include "map.h"
#include "text.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct rt_rows {
    struct rt_row *list;
    size_t count;
    size_t capacity;
    rt_map known; /* hash of a row that is there -> its index */
    bool failed;
} rt_rows;

/*
 * Takes both texts and leaves them empty. Rows with a lower rank come first. One that is there
 * already is only counted.
 */
void rt_rows_add(rt_rows *rows, int rank, rt_text *name, rt_text *what);

/* Appends the first `lines` rows, and how many more there are. */
void rt_rows_show(rt_rows *rows, rt_text *out, size_t lines);
void rt_rows_free(rt_rows *rows);

#endif
