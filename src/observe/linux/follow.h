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

/* ---- What our library in the program says, in reports.c ---- */

void rt_report_read(rt_tracer *t, rt_task *task);

/* From now on a call of our library could be the end of the program, or not any more. */
void rt_report_silence(const rt_process *process, bool quiet);

#endif
