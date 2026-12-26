/* The environment variables that a new process was given. */
#ifndef RUNTELL_ENVIRONMENT_H
#define RUNTELL_ENVIRONMENT_H

#include "nt.h"

/*
 * What rt_event.u.process.env wants to know about a process that has not run yet, or NULL if
 * that is not possible. Names are in upper case. Freed with rt_free_environment.
 */
const char **rt_read_environment(HANDLE process);

/* The same for a block in the form that Windows uses, with one more zero behind it. */
const char **rt_list_variables(const wchar_t *block, size_t units);

void rt_free_environment(const char **variables);

#endif
