/*
 * Tells in a few lines what a command did. Works on a record only, wherever it came
 * from, and trusts nothing in it.
 */
#ifndef RUNTELL_SUMMARY_H
#define RUNTELL_SUMMARY_H

#include "activity.h"
#include "network.h"
#include "programs.h"
#include "text.h"
#include "variables.h"

#include "runtell/observer.h"
#include "runtell/record.h"

#include <stdbool.h>
#include <stdio.h>

typedef struct rt_summary_options {
    bool all;   /* every file and process instead of one screen */
    bool color; /* the output is a terminal */

    /* How the command ended, for a record that is cut short although we know it. */
    const rt_run_result *result;

    size_t rename_lines; /* 0 for as many as fit on a screen */
} rt_summary_options;

/* Files that are shown as one list, with the flags for rt_show_files. */
typedef enum rt_list {
    RT_LIST_CHANGED,
    RT_LIST_WRITTEN,
    RT_LIST_OPENED,
    RT_LIST_MADE,
    RT_LIST_DELETED,
    RT_LIST_TEMPORARY,
    RT_LIST_CONFIG,
    RT_LIST_OTHER,
    RT_LIST_MISSING,
    RT_LIST_ASKED,
    RT_LIST_READ_DENIED,
    RT_LIST_WRITE_DENIED,
    RT_LIST_CHECK_DENIED,
    RT_LIST_READ_FAILED,
    RT_LIST_WRITE_FAILED,
    RT_LIST_LOADED,
    RT_LIST_LISTED,
    RT_LIST_CHECKED,
    RT_LIST_COUNT
} rt_list;

/* What the summary shows, sorted. */
typedef struct rt_summary {
    const rt_record *record;
    const rt_summary_options *options;
    rt_activity activity;
    rt_programs programs;
    rt_network network;
    rt_tree lists[RT_LIST_COUNT];
    rt_map known_names; /* hashes of file names */
    rt_text renamed;    /* lines */
    size_t renames;
    rt_text network_lines;
    rt_text variable_lines;
    bool blind;  /* something could be missing in the lists */
    bool failed; /* the command, as far as we know */

    /* What was counted instead of shown. */
    size_t temporary;
    size_t system_files;
    size_t cache_read;
    size_t cache_changed;
    size_t cache_opened;
    size_t not_found;
    size_t asked; /* files a program that has failed only asked for, or 0 if it was a habit */
    size_t listed;
    size_t checked;
    size_t harmless; /* programs that could not be watched, but do nothing with files */
    rt_variables_rest variables_rest;
    rt_network_rest network_rest;

    rt_text out;
} rt_summary;

/* The record must live as long as the result. Free it even if this fails. */
rt_status rt_summary_make(rt_summary *s, const rt_record *record,
                          const rt_summary_options *options, rt_error *err);
void rt_summary_free(rt_summary *s);

/* A warning at the top, without which all lists look complete. Appends nothing if they are. */
void rt_summary_warning(rt_summary *s);

/* Behind a line in `renamed`. */
#define RT_REPLACED "  (replaced the old one)"

/* What to say if the command has changed nothing: how sure that is. NULL if it has. */
const char *rt_summary_nothing(const rt_summary *s);

/* Appends to `out` how much was left out: "12 system files, 1 connection". */
void rt_summary_rest(rt_summary *s);

/* The same for what could not be seen, one line for each reason. */
void rt_summary_gaps(rt_summary *s);

/* All of it as text. */
rt_status rt_summary_print(const rt_record *record, const rt_summary_options *options, FILE *out,
                           rt_error *err);

#endif
