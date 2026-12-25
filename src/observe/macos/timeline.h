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

/* NULL if out of memory. Later on, a lack of memory becomes a gap. */
rt_timeline *rt_timeline_new(void);
void rt_timeline_free(rt_timeline *t);

/* Forgets everything. `root` is the process id of the command. */
void rt_timeline_clear(rt_timeline *t, uint64_t root);

/* For rt_segments_replay: `context` is the timeline. Also for Runtell's own events. */
void rt_timeline_add(void *context, const rt_event *event);

/* This process could not write some or all of its events. */
void rt_timeline_add_lost(rt_timeline *t, uint64_t pid, uint64_t time_us);

/* Whether any of the programs is still running. */
bool rt_timeline_running(const rt_timeline *t);

/*
 * After everything was added: settles exits and gaps. `now_us` is the time since
 * the start of the run.
 */
void rt_timeline_finish(rt_timeline *t, uint64_t now_us);

/* Reads the segments once more and passes everything on in order. */
void rt_timeline_replay(rt_timeline *t, const char *session_dir, uint64_t start_us, rt_sink sink);

#endif
