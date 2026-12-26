/*
 * What the programs of a record had to do with environment variables: which they looked up,
 * and which they were started with.
 */
#ifndef RUNTELL_VARIABLES_H
#define RUNTELL_VARIABLES_H

#include "map.h"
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

/* What programs have asked for. The same name appears once for each value that is known. */
typedef struct rt_variable {
    const char *name;
    size_t length; /* there can be a `=` after it */
    const char *value; /* or NULL */
    bool set, missing; /* both if programs got different answers */
    bool copied; /* a program that makes a copy of all variables has read it, too */
} rt_variable;

typedef struct rt_variables {
    rt_map by_name; /* hash of the name and the value -> index in `list` */
    rt_variable *list; /* in order of appearance */
    size_t count;
    size_t capacity;
    const char *const *given; /* to the command itself, or NULL if nobody knows */
    bool failed;
} rt_variables;

/* With `all` a copy counts as asking for each of them. Free it even if this fails. */
rt_status rt_variables_collect(rt_variables *v, const rt_record *record, bool all, rt_error *err);
void rt_variables_free(rt_variables *v);

/*
 * Adds those whose value is known and that a program was started with, even if no lookup was
 * seen. That can fail, see `failed`.
 */
void rt_variables_add_values(rt_variables *v, const rt_record *record);

/*
 * Whether it is worth showing that this one was set, or that it was not. False for what every
 * program or tool of its kind asks for.
 */
bool rt_variable_matters(const rt_variables *v, const rt_variable *one, bool set);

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
