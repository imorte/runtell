#ifndef RUNTELL_RUN_H
#define RUNTELL_RUN_H

#include <stdbool.h>

/*
 * The command's own exit code is passed through, so Runtell's failures use the
 * same codes as env, timeout and docker run.
 */
#define RT_EXIT_FAILED 125
#define RT_EXIT_NOT_RUNNABLE 126
#define RT_EXIT_NOT_FOUND 127
#define RT_EXIT_SIGNAL 128 /* plus the number of the signal */

/*
 * Runs a command, prints the summary to stderr and saves the record if `output` is
 * not NULL. Returns the exit code for Runtell.
 */
int rt_run(const char *const *argv, const char *output, bool all);

/* Prints the summary of a saved record to stdout. */
int rt_show(const char *file, bool all);

#endif
