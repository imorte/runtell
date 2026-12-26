/*
 * A page that shows one run, or two next to each other, as a timeline. It is one file that a
 * browser opens without a network, and nothing in it comes from anywhere else.
 */
#ifndef RUNTELL_REPORT_H
#define RUNTELL_REPORT_H

#include "runtell/record.h"

#include <stdbool.h>
#include <stdio.h>

typedef struct rt_report_options {
    const char *names[2]; /* what to call the records */
    const char *version;  /* of Runtell */
} rt_report_options;

/* `out` must be open in binary mode. */
rt_status rt_report_show(const rt_record *record, const rt_report_options *options, FILE *out,
                         rt_error *err);

/* Sets `differs` like rt_diff_print. */
rt_status rt_report_diff(const rt_record *a, const rt_record *b, const rt_report_options *options,
                         FILE *out, bool *differs, rt_error *err);

#endif
