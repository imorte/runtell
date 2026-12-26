#ifndef RUNTELL_RUN_H
#define RUNTELL_RUN_H

#include <stdbool.h>

/*
 * Once the command has run, Runtell exits with its code, whatever goes wrong afterwards.
 * If it was not run, the codes are the same as those of env, timeout and docker run.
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

/* Prints the summary of a saved record to stdout, or makes a page from it if `html` is a file. */
int rt_show(const char *file, bool all, const char *html);

/*
 * Compares two saved records, the same way. Returns 0 if nothing that matters is different,
 * otherwise 1.
 */
int rt_diff(const char *a, const char *b, bool all, const char *html);

#endif
