/*
 * Writing events to segments (see segment.h). Used by Runtell itself and by its
 * library inside observed programs. Nothing here allocates, takes a lock or
 * changes GetLastError, so it can be called from any hook.
 */
#ifndef RUNTELL_LOG_H
#define RUNTELL_LOG_H

#include "nt.h"
#include "segment.h"

#define RT_SESSION_MAX 1024

/* Exists as long as Runtell is running. Deleted by the system if Runtell dies. */
#define RT_LIVE_FILE L"\\live"

/*
 * A segment made for a new process by the one that started it, the same for a process that
 * its program wants to be suspended, and any other.
 */
#define RT_SEGMENT_FIRST L'p'
#define RT_SEGMENT_HELD L'h'
#define RT_SEGMENT_MORE L's'

uint64_t rt_log_now(void);

/*
 * Starts writing to `section`, which is closed. `session` is the session directory
 * as an NT path (\??\C:\...) shorter than RT_SESSION_MAX.
 */
bool rt_log_start(const wchar_t *session, HANDLE section);

/* Only for Runtell itself: no other thread may be writing. */
void rt_log_stop(void);

/* True if Runtell is gone, so nobody will read what a left-over process writes. */
bool rt_log_over(void);

/*
 * Creates <kind><process id>-<time>.ev in the session directory, both numbers in
 * hexadecimal. Returns a section that is not inherited by other processes, or NULL.
 */
HANDLE rt_log_create(const wchar_t *session, wchar_t kind, DWORD pid);

void rt_log_event(const rt_event *event);

/*
 * An event that only counts as long as it is switched on, for something that is going on now:
 * see rt_segment_reserve. It is off at first. Returns its place, or NULL if there is no room.
 */
void *rt_log_reserve(const rt_event *event);

/*
 * Adds `change` to the number of processes that this one is creating and has to let go
 * afterwards. If it ends before that, Runtell finds the number and does it instead. The
 * number is the second word of the first segment.
 */
void rt_log_creating(LONG change);

/*
 * Something this process does cannot be seen. `lost` is a mask of rt_lost. The variables that a
 * program was started with are known from its parent even if nothing else is.
 */
#define RT_LOST_ACTIONS (RT_LOST_FILES | RT_LOST_NET | RT_LOST_CHILDREN)
#define RT_LOST_ALL (RT_LOST_ACTIONS | RT_LOST_ENV)
void rt_log_gap(rt_gap_reason reason, unsigned lost);

/* Writes one event to a segment that is not our own. */
void rt_log_event_to(HANDLE section, const rt_event *event);

#endif
