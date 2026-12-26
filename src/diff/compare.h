/* What the parts of the comparison share. */
#ifndef RUNTELL_COMPARE_H
#define RUNTELL_COMPARE_H

#include "diff.h"
#include "made.h"
#include "rows.h"

#include "activity.h"
#include "map.h"
#include "network.h"
#include "programs.h"
#include "text.h"
#include "variables.h"

/* One of the two runs. */
typedef struct rt_side {
    const rt_record *record;
    rt_made made;
    rt_activity activity;
    rt_programs programs;
    rt_network network;
    rt_variables variables;
    rt_map program_files; /* hashes of the paths of programs and scripts that ran */
    rt_map contents; /* hash of a path -> index in the contents of the record */
    /*
     * By index of a process: the same one in the other run, or RT_NO_PROCESS. Two can have the
     * same partner, see pair_replaced in processes.c.
     */
    size_t *partner;
} rt_side;

/* Files that were counted instead of shown. */
typedef enum rt_left {
    RT_LEFT_TOOLS,
    RT_LEFT_CACHES,
    RT_LEFT_LOOKED, /* only looked for, in one of the runs */
    RT_LEFT_COUNT
} rt_left;

typedef struct rt_comparison {
    const rt_diff_options *options;
    rt_side sides[2];
    bool same_system;
    bool same_exit; /* of both commands */
    bool differs;   /* something else that matters */
    bool has_contents; /* both records tell what files were like */
    rt_text out;

    /*
     * The sections, in the order in which they are shown. A difference that can be a cause
     * comes before what follows from it.
     */
    rt_rows settings;
    rt_rows variables;
    rt_rows programs;
    rt_rows libraries;
    rt_rows files;
    rt_rows network;
    rt_rows processes; /* only in one run, or with another exit code */
    rt_tree read[2];    /* files that only one of them has read */
    rt_tree written[2]; /* the same for writing */
    rt_tree deleted[2];
    rt_rows amounts; /* several files with names of one kind, but not as many */
    bool variables_first;

    /* What hardly ever matters. Without `all` only how much of it there is. */
    rt_tree left[RT_LEFT_COUNT][2];
    size_t left_files[RT_LEFT_COUNT];
    rt_rows left_variables;
    rt_rows left_network;
    rt_rows left_arguments;
} rt_comparison;

/*
 * Compares two records, which must live as long as the result. Free it even if this fails.
 * `options` can be NULL as long as nothing is shown.
 */
rt_status rt_comparison_make(rt_comparison *c, const rt_record *a, const rt_record *b,
                             const rt_diff_options *options, rt_error *err);
void rt_comparison_free(rt_comparison *c);

/* Everything that matters, except for files that are kept in trees. */
typedef struct rt_section {
    const char *title;
    rt_rows *rows;
    size_t lines; /* no more than this */
} rt_section;
#define RT_SECTIONS 7
void rt_comparison_sections(rt_comparison *c, rt_section sections[RT_SECTIONS]);

/* The same for the trees, after the sections. */
typedef struct rt_file_section {
    const char *title;
    const char *verb; /* "wrote", or "" */
    rt_tree *trees;   /* of both runs */
    size_t lines;
} rt_file_section;
#define RT_FILE_SECTIONS 3
#define RT_CHANGED_SECTION 1 /* from here on: what was changed, and the amounts come first */
void rt_comparison_files(rt_comparison *c, rt_file_section sections[RT_FILE_SECTIONS]);

/* Appends to `out` of the comparison what one must know to judge it, one line each. */
void rt_comparison_notes(rt_comparison *c);

/* The same for how much was left out: "12 files of tools, 1 variable". */
void rt_comparison_rest(rt_comparison *c);

/* Each looks for differences and adds them to the sections. Processes come first. */
void rt_compare_processes(rt_comparison *c);
void rt_compare_files(rt_comparison *c);
void rt_compare_variables(rt_comparison *c);
void rt_compare_network(rt_comparison *c);

/* Whether one of the runs has run this file as a program or a script. */
bool rt_is_program(const rt_comparison *c, const char *path);

/* What a file was like, or NULL. */
const rt_content *rt_find_content(const rt_side *side, const char *path);

/*
 * Whether the file was another one in the other run. Then it appends how they differ. The paths
 * need not be the same. False if that is unknown.
 */
bool rt_contents_differ(const rt_comparison *c, const char *path_a, const char *path_b,
                        rt_text *out);

#endif
