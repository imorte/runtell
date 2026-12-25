/*
 * Turns what several processes say about each other into one clean series of events.
 *
 * A program's start is reported by whoever starts it and by our library inside it,
 * an exit by the process and by its parent, and a call to exec is reported before
 * it is known to succeed. rt_timeline_add sees everything and works that out;
 * rt_timeline_replay then passes on the result together with all other events.
 */
#ifndef RUNTELL_MACOS_TIMELINE_H
#define RUNTELL_MACOS_TIMELINE_H

#include "runtell/observer.h"

typedef struct rt_timeline rt_timeline;

/* `root` is the process id of the command. NULL if out of memory. */
rt_timeline *rt_timeline_new(uint64_t root);
void rt_timeline_free(rt_timeline *t);

/* For rt_segments_replay: `context` is the timeline. Also for Runtell's own events. */
void rt_timeline_add(void *context, const rt_event *event);

/* Whether the start of this process, which has not ended, is known. */
bool rt_timeline_knows(const rt_timeline *t, uint64_t pid);

/* Whether any of the programs is still running. */
bool rt_timeline_running(const rt_timeline *t);

/*
 * After everything was added: settles exits and gaps. `now_us` is the time since
 * the start of the run.
 */
rt_status rt_timeline_finish(rt_timeline *t, uint64_t now_us, rt_error *err);

/* Reads the segments once more and passes everything on in order. */
rt_status rt_timeline_replay(rt_timeline *t, const char *session_dir, uint64_t start_us,
                             rt_sink sink, rt_error *err);

#endif
