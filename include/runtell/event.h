/*
 * What Runtell can observe. Every observer reports these events and nothing
 * else; the summary and the diff only ever see these types.
 */
#ifndef RUNTELL_EVENT_H
#define RUNTELL_EVENT_H

#include <stdbool.h>
#include <stdint.h>

typedef enum rt_event_type {
    RT_EVENT_PROCESS, /* a program started, or replaced itself with exec */
    RT_EVENT_EXIT,    /* a process ended */
    RT_EVENT_FILE,
    RT_EVENT_NET,
    RT_EVENT_ENV, /* one environment variable was looked up */
    RT_EVENT_GAP  /* something Runtell knows it could not see */
} rt_event_type;

typedef enum rt_result {
    RT_RESULT_OK,
    RT_RESULT_MISSING, /* the file or host does not exist */
    RT_RESULT_DENIED,
    RT_RESULT_ERROR /* any other failure */
} rt_result;

/* Opening a file for both reading and writing is two events. */
typedef enum rt_file_op {
    RT_FILE_READ,
    RT_FILE_WRITE, /* includes creating and truncating */
    RT_FILE_LIST,  /* reading a directory */
    RT_FILE_PROBE, /* stat, access: the program only checked */
    RT_FILE_LOAD,  /* shared library mapped by the loader */
    RT_FILE_MKDIR,
    RT_FILE_DELETE,
    RT_FILE_RENAME /* the only operation that uses `to` */
} rt_file_op;

/* Whether there was a file (or directory) at a path just before an operation. */
typedef enum rt_existed { RT_EXISTED_UNKNOWN, RT_EXISTED_NO, RT_EXISTED_YES } rt_existed;

typedef enum rt_net_op {
    RT_NET_RESOLVE, /* host name lookup */
    RT_NET_CONNECT, /* a non-blocking connect in progress counts as ok */
    RT_NET_LISTEN
} rt_net_op;

typedef enum rt_net_proto { RT_PROTO_TCP, RT_PROTO_UDP, RT_PROTO_UNIX, RT_PROTO_OTHER } rt_net_proto;

typedef enum rt_gap_reason {
    RT_GAP_PROTECTED, /* the system forbids observing this program */
    RT_GAP_STATIC,    /* statically linked: library calls are invisible */
    RT_GAP_ARCH,      /* built for an architecture we have no library for */
    RT_GAP_INJECT,    /* our library should have loaded but did not */
    RT_GAP_TRACE,     /* system call tracing is not available */
    RT_GAP_ENV_BULK,  /* the whole environment was read at once */
    RT_GAP_DROPPED,   /* events were lost on the way */
    RT_GAP_RUNNING    /* the program was still running when the command had ended */
} rt_gap_reason;

/* What a gap hides. Combined as a bit mask in rt_event.u.gap.lost. */
typedef enum rt_lost {
    RT_LOST_FILES = 1 << 0,
    RT_LOST_NET = 1 << 1,
    RT_LOST_ENV = 1 << 2,
    RT_LOST_CHILDREN = 1 << 3
} rt_lost;

/*
 * Strings are borrowed: they belong to whoever produced the event and are valid
 * only during the call that passes it on. They are NUL-terminated bytes, UTF-8
 * where the system allows it.
 *
 * Fields marked "or NULL" are optional; everything else must be set.
 */
typedef struct rt_event {
    rt_event_type type;

    /*
     * Observers put the system process id here. The core replaces it with a
     * small number counted from 1 in order of appearance, so that records of
     * two runs can be compared. A PROCESS event for a process that has not
     * exited means exec: same process, new program.
     */
    uint64_t proc;

    uint64_t time_us; /* microseconds since the run started */

    union {
        struct {
            uint64_t parent;         /* 0 for the command itself */
            const char *path;        /* absolute path of the program */
            const char *const *argv; /* NULL-terminated, or NULL if unknown */
        } process;
        struct {
            int64_t code;
            int signal; /* 0 unless the process was killed by a signal */
        } exit;
        struct {
            rt_file_op op;
            rt_result result;
            const char *path; /* absolute */
            const char *to;   /* new path for RT_FILE_RENAME, else NULL */
            /*
             * For RT_FILE_WRITE about `path`, for RT_FILE_RENAME about `to`. Set it when the
             * result is ok: without it, losing an old file cannot be told from cleaning up.
             */
            rt_existed existed;
        } file;
        struct {
            rt_net_op op;
            rt_net_proto proto;
            rt_result result;
            const char *host; /* host name, or NULL if unknown */
            const char *addr; /* IP address or socket path, or NULL */
            int port;         /* 0 if there is none */
        } net;
        struct {
            const char *name;
            bool is_set;
            const char *value; /* NULL unless the user asked for values */
        } env;
        struct {
            rt_gap_reason reason;
            unsigned lost;    /* rt_lost bits, at least one */
            const char *what; /* program or file concerned, or NULL */
        } gap;
    } u;
} rt_event;

/*
 * Names used in the record format. The *_name functions return NULL for a value
 * outside the enum; the *_from_name functions return false for unknown names.
 */
const char *rt_event_type_name(rt_event_type v);
const char *rt_result_name(rt_result v);
const char *rt_file_op_name(rt_file_op v);
const char *rt_net_op_name(rt_net_op v);
const char *rt_net_proto_name(rt_net_proto v);
const char *rt_gap_reason_name(rt_gap_reason v);
const char *rt_lost_name(rt_lost single_bit);

bool rt_event_type_from_name(const char *name, rt_event_type *out);
bool rt_result_from_name(const char *name, rt_result *out);
bool rt_file_op_from_name(const char *name, rt_file_op *out);
bool rt_net_op_from_name(const char *name, rt_net_op *out);
bool rt_net_proto_from_name(const char *name, rt_net_proto *out);
bool rt_gap_reason_from_name(const char *name, rt_gap_reason *out);
bool rt_lost_from_name(const char *name, rt_lost *out);

#endif
