/*
 * An observer runs a command and reports what it did. There is one per system,
 * in src/observe/<system>/. It only reports: cleaning paths, hiding secrets,
 * numbering processes and printing are the core's job.
 */
#ifndef RUNTELL_OBSERVER_H
#define RUNTELL_OBSERVER_H

#include "runtell/error.h"
#include "runtell/event.h"

/* Receives events in time order. Called from one thread only. */
typedef struct rt_sink {
    void (*event)(void *context, const rt_event *event);
    void *context;
} rt_sink;

typedef struct rt_run_options {
    const char *const *argv; /* NULL-terminated, at least one element */

    /*
     * Empty private directory for the observer's temporary files. The caller
     * creates it before the run and deletes it afterwards.
     */
    const char *session_dir;

    /* Directory with the libraries that are loaded into observed programs. */
    const char *library_dir;

    /*
     * If false, values of environment variables must not leave the observed
     * process, not even into session_dir.
     */
    bool env_values;
} rt_run_options;

typedef struct rt_run_result {
    int64_t code;
    int signal; /* 0 unless the command was killed by a signal */
} rt_run_result;

typedef struct rt_observer {
    const char *name;

    /*
     * Runs the command and returns when it has ended.
     *
     * - The command gets our stdin, stdout, stderr, directory and environment.
     *   Observers never write to stdout or stderr themselves.
     * - Ctrl+C goes to the command; Runtell stays alive to report.
     * - Anything that could not be seen is reported as RT_EVENT_GAP. A silent
     *   gap is a bug.
     * - An error means that the command was not started. Once it was, the return
     *   value is RT_OK and `result` is filled in, whatever else goes wrong: Runtell
     *   exits with the command's code. What is missing because of it is reported as
     *   a gap, RT_GAP_DROPPED if events were lost.
     */
    rt_status (*run)(const rt_run_options *options, rt_sink sink, rt_run_result *result,
                     rt_error *err);
} rt_observer;

/* The observer for this system, or NULL if there is none yet. */
const rt_observer *rt_observer_native(void);

#endif
