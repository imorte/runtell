/*
 * Understands the simple part of the shell language: commands joined with &&, ||,
 * ;, | and &. That is what package scripts and makefiles mostly pass to sh -c.
 * Anything beyond that is reported as not understood, never guessed.
 */
#ifndef RUNTELL_MACOS_SHELL_H
#define RUNTELL_MACOS_SHELL_H

#include "support.h"

#define RT_SHELL_COMMANDS 64

typedef struct rt_shell_command {
    size_t at;        /* where its name starts in the text */
    const char *name; /* without quotes */
    bool moved;       /* a cd came before it: relative paths mean something else */
} rt_shell_command;

typedef struct rt_shell_text {
    rt_shell_command commands[RT_SHELL_COMMANDS]; /* programs only, no builtins */
    size_t count;
    bool single; /* nothing but one simple command, which the shell would exec */
} rt_shell_text;

bool rt_shell_parse(const char *text, rt_scratch *memory, rt_shell_text *out);

/*
 * True if running the script with `.` instead of directly could be noticed by it:
 * it checks whether it was sourced, or traces its commands.
 */
bool rt_shell_minds_sourcing(const char *script, size_t length);

/* 'text' in single quotes, for any shell. */
char *rt_shell_quote(rt_scratch *memory, const char *text);

#endif
