/*
 * What the programs of a record had to do with environment variables: which they looked up,
 * and which they were started with.
 */
#ifndef RUNTELL_VARIABLES_H
#define RUNTELL_VARIABLES_H

#include "text.h"

#include "runtell/record.h"

#include <stdbool.h>

/* Who cares about a variable, judged by its name alone. */
typedef enum rt_variable_class {
    RT_VARIABLE_OWN,   /* of this project or a program few people know */
    RT_VARIABLE_TOOL,  /* a setting of a well-known tool, which asks for it every time */
    RT_VARIABLE_SYSTEM /* HOME, PATH, LC_ALL: there on every computer, or asked for by libc */
} rt_variable_class;

rt_variable_class rt_classify_variable(const char *name, size_t length);

/* What was counted instead of shown. */
typedef struct rt_variables_rest {
    size_t common; /* looked up by every program or tool of its kind */
    size_t copied; /* only looked up because a program has made a copy of all it has */
} rt_variables_rest;

/*
 * Shows the variables that were looked up and what is known about the four with a value. With
 * `all` nothing is left out, and it shows what each program was started with. Appends nothing
 * if there is nothing to show.
 */
void rt_variables_show(const rt_record *record, bool all, rt_text *out, rt_variables_rest *rest);

#endif
