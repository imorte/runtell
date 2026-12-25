/*
 * Tells in a few lines what a command did. Works on a record only, wherever it came
 * from, and trusts nothing in it.
 */
#ifndef RUNTELL_SUMMARY_H
#define RUNTELL_SUMMARY_H

#include "runtell/observer.h"
#include "runtell/record.h"

#include <stdbool.h>
#include <stdio.h>

typedef struct rt_summary_options {
    bool all;   /* every file and process instead of one screen */
    bool color; /* the output is a terminal */

    /* How the command ended, for a record that is cut short although we know it. */
    const rt_run_result *result;
} rt_summary_options;

rt_status rt_summary_print(const rt_record *record, const rt_summary_options *options, FILE *out,
                           rt_error *err);

#endif
