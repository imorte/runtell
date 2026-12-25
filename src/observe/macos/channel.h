/*
 * What Runtell and its library inside observed programs agree on, in addition to
 * the events in segment.h.
 */
#ifndef RUNTELL_MACOS_CHANNEL_H
#define RUNTELL_MACOS_CHANNEL_H

#include <stdbool.h>
#include <stdint.h>

#define RT_LIBRARY_NAME "runtell-observe.dylib"
#define RT_STARTER_NAME "runtell-start"

/*
 * The second variable is "<process id>:<session directory>": the process that set
 * it, and where segments go. A shell adds RT_FROM_SHELL to the process id. System
 * programs drop every variable that starts with DYLD_ before they run, so neither of
 * the two shows up in their output.
 */
#define RT_ENV_INSERT "DYLD_INSERT_LIBRARIES"
#define RT_ENV_SESSION "DYLD_RUNTELL"
#define RT_FROM_SHELL "+"

/* <session directory>/<process id>.lost, a directory: making one needs no descriptor. */
#define RT_LOST_SUFFIX ".lost"

/* <session directory>/watch/<process id>, see watch.h. */
#define RT_WATCH_DIRECTORY "watch"

/*
 * Several processes report the start of the same program: the one that starts it
 * and, if our library loads, the program itself. timeline.c makes one event out of
 * these. Until then `parent` of a PROCESS event also says who is speaking.
 */
typedef enum rt_start_kind {
    RT_START_SPAWN = 1, /* the parent, after posix_spawn */
    RT_START_EXEC,      /* the process itself, just before exec */
    RT_START_FAILED,    /* that exec did not happen */
    RT_START_FORK,      /* a forked child, and its parent as well: either can be slow */
    RT_START_LOADED     /* our library in the new program */
} rt_start_kind;

typedef struct rt_start {
    rt_start_kind kind;
    bool loads;       /* the library should load: expect RT_START_LOADED */
    uint64_t parent;  /* process id */
    uint64_t nearest; /* process id of the closest ancestor that set RT_ENV_SESSION */
} rt_start;

#define RT_PID_BITS 24

static inline uint64_t rt_start_encode(rt_start s) {
    return (uint64_t)s.kind << 56 | (uint64_t)s.loads << 60 | s.nearest << RT_PID_BITS | s.parent;
}

static inline rt_start rt_start_decode(uint64_t v) {
    uint64_t pid = ((uint64_t)1 << RT_PID_BITS) - 1;
    rt_start s = {(rt_start_kind)(v >> 56 & 15), (v >> 60 & 1) != 0, v & pid,
                  v >> RT_PID_BITS & pid};
    return s;
}

/* Added to the code of an EXIT event that comes from the parent's wait. */
#define RT_EXIT_WAITED ((int64_t)1 << 32)

#endif
