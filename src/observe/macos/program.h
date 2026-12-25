/*
 * Looks into a program file to tell whether our library will load into it. dyld
 * ends a program that is told to load a library it cannot load, so a wrong guess
 * would break the command.
 */
#ifndef RUNTELL_MACOS_PROGRAM_H
#define RUNTELL_MACOS_PROGRAM_H

#include "runtell/event.h"
#include "support.h"

typedef enum rt_program_kind {
    RT_PROGRAM_NONE,   /* cannot be started; the system will say why */
    RT_PROGRAM_LOADS,  /* our library loads */
    RT_PROGRAM_BLIND,  /* our library does not load, see `reason` */
    RT_PROGRAM_SCRIPT  /* starts with #! */
} rt_program_kind;

typedef struct rt_program {
    rt_program_kind kind;
    rt_gap_reason reason;

    /* Blind, but our variables get through to the programs it starts. */
    bool keeps_env;

    /* The words after #!, NULL-terminated, at least one. */
    char **interpreter;
    size_t interpreter_words;
} rt_program;

/* `path` is absolute. */
void rt_program_inspect(const char *path, rt_scratch *memory, rt_program *out);

#endif
