/*
 * What Runtell can observe. Every observer reports these events and nothing
 * else; the summary and the diff only ever see these types.
 */
#ifndef RUNTELL_EVENT_H
#define RUNTELL_EVENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum rt_event_type {
    RT_EVENT_PROCESS, /* a program started, or replaced itself with exec */
    RT_EVENT_EXIT,    /* a process ended */
    RT_EVENT_FILE,
    RT_EVENT_NET,
    RT_EVENT_ENV, /* a program looked up one environment variable */
    RT_EVENT_GAP  /* something Runtell knows it could not see */
} rt_event_type;

typedef enum rt_result {
    RT_RESULT_OK,
    RT_RESULT_MISSING, /* the file or host does not exist */
    RT_RESULT_DENIED,
    RT_RESULT_ERROR, /* any other failure */

    /* The rest is only for the network. */
    RT_RESULT_REFUSED,     /* nobody listens there */
    RT_RESULT_TIMEOUT,     /* no answer */
    RT_RESULT_UNREACHABLE, /* no way to get there; no name server answered */
    RT_RESULT_IN_USE,      /* another program has this address */
    RT_RESULT_PENDING      /* not known yet, see RT_NET_CONNECT */
} rt_result;

/* Whether an event of this type can have this result. */
bool rt_result_fits(rt_event_type type, rt_result result);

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

    /*
     * Of a datagram socket: something was sent to this address, or it is the only one the
     * socket will talk to.
     *
     * A connection that takes a while is reported twice: PENDING at the start, and once more
     * with what became of it when the program learns that. If it never asks, PENDING is all
     * there is.
     */
    RT_NET_CONNECT,

    /* Waiting for connections, or for datagrams at a port the program chose. Also if it fails. */
    RT_NET_LISTEN
} rt_net_op;

typedef enum rt_net_proto { RT_PROTO_TCP, RT_PROTO_UDP, RT_PROTO_UNIX, RT_PROTO_OTHER } rt_net_proto;

typedef enum rt_gap_reason {
    RT_GAP_PROTECTED, /* the system forbids observing this program */
    RT_GAP_STATIC,    /* statically linked: library calls are invisible */
    RT_GAP_ARCH,      /* built for an architecture we have no library for */
    RT_GAP_INJECT,    /* our library should have loaded but did not */
    RT_GAP_TRACE,     /* system call tracing is not available */
    RT_GAP_DROPPED,   /* events were lost on the way */
    RT_GAP_RUNNING,   /* the program was still running when the command had ended */
    RT_GAP_OTHER      /* in a record of a newer Runtell: a reason that this one does not know */
} rt_gap_reason;

/*
 * The parts of what a program does. Combined as a bit mask: in rt_event.u.gap.lost what a gap
 * hides, in rt_header.watched what Runtell looked at in the first place.
 */
typedef enum rt_lost {
    RT_LOST_FILES = 1 << 0,
    RT_LOST_NET = 1 << 1,
    RT_LOST_ENV = 1 << 2, /* the names a program was started with */
    RT_LOST_CHILDREN = 1 << 3,
    RT_LOST_ARGUMENTS = 1 << 4 /* the arguments a program was started with */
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
            uint64_t parent;  /* 0 for the command itself */
            const char *path; /* absolute path of the program that runs: for a script the
                                 interpreter */
            const char *const *argv; /* what it got, NULL-terminated, or NULL if unknown */

            /* Absolute path of the script the system was asked to run, or NULL. */
            const char *script;

            /*
             * The environment variables it was started with, NULL-terminated: "NAME", or
             * "NAME=value" if rt_env_value_is_harmless says so. Observers leave out what
             * Runtell itself has added. NULL if unknown, or if `same_env` is set: then it is
             * that of the program before this one in the same process, or else of the parent.
             */
            const char *const *env;
            bool same_env;
        } process;
        struct {
            int64_t code;
            const char *signal; /* "SIGKILL" if that ended the process, else NULL */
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
            rt_net_proto proto; /* means nothing for RT_NET_RESOLVE */
            rt_result result;

            /* As the program wrote it. Always there for RT_NET_RESOLVE; for the others only if
               the program gave the name to the call itself. Never guessed from an address. */
            const char *host;

            const char *addr; /* IP address, socket path, "@name" for a socket of Linux without
                                 a file; NULL if unknown and for RT_NET_RESOLVE */
            const char *const *addrs; /* what RT_NET_RESOLVE found, NULL-terminated, or NULL */
            int port;                 /* 0 if there is none */
        } net;

        /*
         * Lookups that were seen. Each program needs to report a name only once. A program can
         * also read the whole environment at once, so that a lookup was not seen proves nothing.
         */
        struct {
            const char *name; /* in upper case on Windows, which does not care */
            bool is_set;
            const char *value; /* NULL unless rt_env_value_is_harmless */
        } env;
        struct {
            rt_gap_reason reason;
            unsigned lost;    /* rt_lost bits, at least one */
            const char *what; /* program or file concerned, or NULL */
        } gap;
    } u;
} rt_event;

/*
 * Whether the value of this variable may leave the program that has it. Values of all others
 * must not be written anywhere: not into a record, not into a temporary file. `length` is that
 * of the name. For use everywhere, even in a library without libc.
 */
static inline bool rt_env_value_is_harmless(const char *name, size_t length) {
    static const char harmless[][9] = {"NODE_ENV", "CI", "LANG", "TZ"};
    for (size_t i = 0; i < sizeof harmless / sizeof *harmless; i++) {
        size_t n = 0;
        while (n < length && harmless[i][n] && harmless[i][n] == name[n]) n++;
        if (n == length && !harmless[i][n]) return true;
    }
    return false;
}

/* The name of a signal of this system, such as "SIGKILL"; NULL for 0. */
const char *rt_signal_name(int signal);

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
