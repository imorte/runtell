/*
 * The tracer is a process of its own between Runtell and the command. The filter
 * cannot be taken off again, and without a tracer every call it stops at fails. So
 * the tracer must live as long as anything it observes, even if Runtell is killed or
 * the command leaves something running in the background.
 */
#ifndef RUNTELL_LINUX_TRACER_H
#define RUNTELL_LINUX_TRACER_H

#include "library.h"
#include "queue.h"
#include "sockets.h"
#include "tasks.h"

#include "runtell/observer.h"

#include <stdatomic.h>
#include <stdnoreturn.h>

#define RT_LOST_ACTIVITY (RT_LOST_FILES | RT_LOST_NET | RT_LOST_ENV | RT_LOST_CHILDREN)

/* Memory that Runtell, the tracer and the command share until the command starts. */
typedef struct rt_shared {
    uint64_t start_us; /* on the monotonic clock */
    pid_t runtell;
    atomic_bool traced;        /* the tracer is attached and works */
    atomic_bool unfiltered;    /* the filter could not be installed */
    atomic_bool no_privileges; /* we had to forbid gaining privileges */
} rt_shared;

/* Microseconds since the run started, at least 1. */
uint64_t rt_shared_now(const rt_shared *shared);

typedef struct rt_tracer {
    rt_shared *shared;
    rt_queue queue;
    rt_tasks tasks;
    rt_sockets sockets;
    rt_library library;
    pid_t command;
} rt_tracer;

/*
 * Runs in the new process and never returns. Events go to the pipe `events`. The
 * command sends its process id over the socket `command` and waits for one byte: 1 if
 * it is traced.
 */
noreturn void rt_tracer_run(rt_shared *shared, int events, int command,
                            const rt_run_options *options);

/* ---- What the observed programs do, in follow.c ---- */

/*
 * A thread is about to make a call. Its arguments and its stack are already in `task`. False
 * if the result does not matter.
 */
bool rt_follow_enter(rt_tracer *t, rt_task *task, const rt_call *call);
void rt_follow_leave(rt_tracer *t, rt_task *task, int64_t result);

/* The thread is about to end, but still has everything. */
void rt_follow_ending(rt_tracer *t, rt_task *task);

/* The thread has ended. If it was inside a call, only the disk can tell what became of it. */
void rt_follow_lost(rt_tracer *t, rt_task *task);

/* The process now runs a new program. */
void rt_follow_exec(rt_tracer *t, rt_task *task, bool foreign);
void rt_follow_exit(rt_tracer *t, rt_process *process, int64_t code, int signal);

/* Finds out the program of a process whose parent we do not know. */
void rt_follow_orphan(rt_tracer *t, rt_process *process);

/* The command has ended and this process has not. */
void rt_follow_abandon(rt_tracer *t, rt_process *process);

#endif
