/* Compares what two runs did, and shows first what can be the reason if one of them failed. */
#ifndef RUNTELL_DIFF_H
#define RUNTELL_DIFF_H

#include "runtell/record.h"

#include <stdbool.h>
#include <stdio.h>

typedef struct rt_diff_options {
    bool all;   /* also what hardly ever matters */
    bool color; /* the output is a terminal */
    const char *names[2]; /* what to call the records */
} rt_diff_options;

/*
 * Sets `differs` if there is a difference that matters. That does not depend on `all`: files in
 * caches and those of tools never count.
 */
rt_status rt_diff_print(const rt_record *a, const rt_record *b, const rt_diff_options *options,
                        FILE *out, bool *differs, rt_error *err);

#endif
