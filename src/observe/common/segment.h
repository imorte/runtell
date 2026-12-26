/*
 * How our library inside an observed program hands events to Runtell.
 *
 * Every process maps files from the session directory, called segments, and
 * appends events to them. Compared with writing to a file or a pipe:
 *
 * - nothing breaks when the program closes all its file descriptors, and we can
 *   never write into a file that reused our descriptor;
 * - events survive a crash or a kill, because the kernel owns the mapping;
 * - appending needs no system call and no lock.
 *
 * The library's side: create <session_dir>/<unique name>.ev, make it
 * RT_SEGMENT_SIZE bytes of zeros, map it shared and writable, close the file.
 * When rt_segment_append says the segment is full, map a new one. Any number of
 * threads may append to the same segment, and so may a forked child.
 */
#ifndef RUNTELL_SEGMENT_H
#define RUNTELL_SEGMENT_H

#include "runtell/observer.h"

#include <stdbool.h>
#include <stdint.h>

#define RT_SEGMENT_SIZE ((uint32_t)1024 * 1024)
#define RT_SEGMENT_SUFFIX ".ev"

/*
 * Returns false if the event does not fit any more. Does not allocate, lock or
 * call into the system, so it is safe inside any hook and signal handler.
 *
 * event->proc is the system process id. event->time_us must come from a clock
 * that all processes share; rt_segments_replay turns it into time since start.
 *
 * Arguments, and then variables, that would fill a whole segment are left out of a PROCESS
 * event.
 */
bool rt_segment_append(void *segment, const rt_event *event);

/*
 * An event that is only true if the program ends now: that it was in the middle of
 * something. It does not count until it is switched on, and can be used again and again.
 * Returns its place, or NULL if it does not fit.
 */
void *rt_segment_reserve(void *segment, const rt_event *event);
void rt_segment_switch_on(void *place, uint64_t time_us);
void rt_segment_switch_off(void *place);

/*
 * Runtell's side: reads all segments in the directory after the command has
 * ended and passes the events to the sink in time order. `start_us` is the start
 * of the run on the same clock. If events were lost, for example because a file could
 * not be read, a gap is reported for `root_proc`, the process id of the command.
 *
 * The only failure is RT_ERR_NOMEM. Even then all events read so far and the gap have
 * been passed on.
 */
rt_status rt_segments_replay(const char *session_dir, uint64_t start_us, uint64_t root_proc,
                             rt_sink sink, rt_error *err);

#endif
