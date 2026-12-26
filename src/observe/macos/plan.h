/*
 * Decides how to start a program so that it, and what it starts, can be observed.
 * Used by Runtell for the command itself and by the library for everything else.
 *
 * System programs neither load our library nor pass our variables on. The ones that
 * start most other programs, shells and env, are replaced by a copy, see copy.h. For
 * env there is a shortcut without a copy if the next program can be observed:
 *
 *   env node x    becomes    env DYLD_INSERT_LIBRARIES=... node x
 */
#ifndef RUNTELL_MACOS_PLAN_H
#define RUNTELL_MACOS_PLAN_H

#include "program.h"
#include "support.h"

/* All paths are absolute. The strings belong to the caller. */
typedef struct rt_session {
    const char *library;
    const char *directory; /* for segments */
    uint64_t self;         /* process id of whoever is asking */
    uint64_t runtell;      /* and of Runtell */
    bool reachable;        /* false if new programs could not use these paths */

    /* Provides the copy of a system tool, see copy.h. False if there is none. */
    bool (*copy)(const struct rt_session *session, const char *source, char out[RT_PATH_SIZE]);
} rt_session;

typedef struct rt_plan {
    /* What to hand to the system. */
    const char *path;
    char *const *argv;
    char *const *envp;
    bool changed; /* different from what the caller asked for */

    /* What to report. For a script this is about the interpreter. */
    bool starts;         /* false if starting it will fail */
    bool loads;          /* our library should load into it right away */
    const char *program; /* absolute path of what will run */
    char *const *args;   /* what it gets */
    const char *script;  /* absolute path of the script the caller asked for, or NULL */
    const char *const *names; /* of its variables, see rt_env_names */
    const char *blind;   /* program that cannot be observed, or NULL */
    rt_gap_reason reason;
    unsigned lost;
} rt_plan;

/*
 * `directory` is where the program will start, NULL for the current one. Everything
 * in `out` lives in `memory` or belongs to the caller. If this fails, `out` still
 * describes the call as it was asked for.
 */
void rt_plan_start(const rt_session *session, rt_scratch *memory, const char *directory,
                   const char *path, char *const *argv, char *const *envp, rt_plan *out);

/* The changed call has failed, but the original one may work: too long, for one. */
void rt_plan_fall_back(rt_plan *plan, const char *path, char *const *argv, char *const *envp);

#endif
