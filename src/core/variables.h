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

/*
 * Shows the variables that were looked up and what is known about the four with a value. With
 * `all` nothing is left out, and it shows what each program was started with. Otherwise
 * `left_out` is how many were not worth showing. Appends nothing if there is nothing to show.
 */
void rt_variables_show(const rt_record *record, bool all, rt_text *out, size_t *left_out);

#endif
