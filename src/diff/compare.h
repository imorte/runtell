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
    rt_map contents; /* hash of a path -> index in the contents of the record */
    /*
     * By index of a process: the same one in the other run, or RT_NO_PROCESS. Two can have the
     * same partner, see pair_replaced in processes.c.
     */
    size_t *partner;
    bool blind;      /* variables that programs asked for could have been missed */
} rt_side;

typedef struct rt_comparison {
    const rt_diff_options *options;
    rt_side sides[2];
    bool same_system;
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
    rt_tree tools[2];   /* what hardly ever matters */
    bool variables_first;

    /* Differences that were counted instead of shown. */
    size_t left_tools;
    size_t left_caches;
    size_t left_missing;
    size_t left_variables;
    size_t left_network;
    size_t left_arguments;
} rt_comparison;

/* Each looks for differences and adds them to the sections. Processes come first. */
void rt_compare_processes(rt_comparison *c);
void rt_compare_files(rt_comparison *c);
void rt_compare_variables(rt_comparison *c);
void rt_compare_network(rt_comparison *c);

/* "$X in A, $Y in B" */
void rt_put_both(rt_text *out, const char *a, const char *b);

/* " only in A" */
const char *rt_only_in(int side);

/* What a file was like, or NULL. */
const rt_content *rt_find_content(const rt_side *side, const char *path);

/*
 * Whether the file was another one in the other run. Then it appends how they differ. The paths
 * need not be the same.
 */
bool rt_contents_differ(const rt_comparison *c, const char *path_a, const char *path_b,
                        rt_text *out);

#endif
