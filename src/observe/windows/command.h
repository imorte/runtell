/* From a command as the user typed it to something CreateProcess can start. */
#ifndef RUNTELL_COMMAND_H
#define RUNTELL_COMMAND_H

#include "runtell/error.h"

#include <wchar.h>

typedef struct rt_command {
    wchar_t *program; /* full path of the program, cmd.exe for a batch file */
    wchar_t *line;    /* command line, as it was typed if possible */
    wchar_t *script;  /* full path of the batch file, or NULL */
} rt_command;

/*
 * Looks the command up in PATH like cmd.exe does, trying the extensions in PATHEXT,
 * but not in the current directory. `argv` is UTF-8 and NULL-terminated. On success
 * the caller frees `out` with rt_command_free.
 */
rt_status rt_command_prepare(const char *const *argv, rt_command *out, rt_error *err);
void rt_command_free(rt_command *command);

/* Returns a copy in UTF-16, or NULL if there is no memory. */
wchar_t *rt_wide(const char *text);

#endif
