/* What the files that turn calls into events share. All of this is in follow.c. */
#ifndef RUNTELL_LINUX_FOLLOW_H
#define RUNTELL_LINUX_FOLLOW_H

#include "tracer.h"

/* Sends the event. If the process itself has not been reported yet, that comes first. */
void rt_follow_event(rt_tracer *t, rt_process *process, rt_event *event);

/* The same is reported only once for each program. */
void rt_follow_gap(rt_tracer *t, rt_process *process, rt_gap_reason reason, unsigned lost);

/* Something could not be found out because of `error`. Says so, unless it does not matter. */
void rt_follow_hidden(rt_tracer *t, rt_process *process, int error, unsigned lost);

/* Makes a path from the memory of the thread absolute. NULL if that is not possible. */
char *rt_follow_path(rt_task *task, const char *path);

/* A result of the system for a file. */
rt_result rt_follow_result(int64_t value);

/* ---- The network, in net.c ---- */

/* As rt_follow_enter and rt_follow_leave, for calls about sockets. */
bool rt_net_enter(rt_tracer *t, rt_task *task, const rt_call *call);
void rt_net_leave(rt_tracer *t, rt_task *task, int64_t value);

/*
 * The thread ends, and perhaps the process with it. It will not ask any more how its
 * connections went, but those that are there have worked.
 */
void rt_net_settle(rt_tracer *t, rt_task *task);
void rt_net_forget(rt_tracer *t, const rt_process *process);

/* ---- What our library in the program says, in reports.c ---- */

void rt_report_read(rt_tracer *t, rt_task *task);

/* True while the thread is in the middle of looking up a host. */
bool rt_report_is_lookup(rt_tracer *t, rt_task *task);

/* The thread ends. */
void rt_report_end(rt_tracer *t, rt_task *task);

/* From now on a call of our library could be the end of the program, or not any more. */
void rt_report_silence(rt_tracer *t, rt_process *process, bool quiet);

/*
 * The process starts another program or ends. If it had the memory of its parent since vfork,
 * the parent may talk again.
 */
void rt_report_give_back(rt_tracer *t, rt_process *process);

#endif
