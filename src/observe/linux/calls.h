/* The system calls the observer follows, and the seccomp filter that finds them. */
#ifndef RUNTELL_LINUX_CALLS_H
#define RUNTELL_LINUX_CALLS_H

#include <linux/audit.h>
#include <linux/filter.h>
#include <stdbool.h>
#include <stddef.h>

#if defined(__x86_64__)
#define RT_NATIVE_ARCH AUDIT_ARCH_X86_64
#elif defined(__aarch64__)
#define RT_NATIVE_ARCH AUDIT_ARCH_AARCH64
#else
#error "no system call numbers for this processor"
#endif

typedef enum rt_call_kind {
    RT_CALL_OPEN,    /* flags are an argument */
    RT_CALL_OPENAT2, /* flags are in a struct */
    RT_CALL_CREAT,
    RT_CALL_OPEN_HANDLE, /* has no path, only the new descriptor tells */
    RT_CALL_PROBE,
    RT_CALL_CHDIR,
    RT_CALL_CREATE, /* makes something new, and fails if something is there */
    RT_CALL_BIND,   /* the same, if it is for a socket with a path */
    RT_CALL_CHANGE, /* something that is there; without a path, what is behind `dir` */
    RT_CALL_MKDIR,
    RT_CALL_DELETE,
    RT_CALL_RENAME,
    RT_CALL_CHROOT,
    RT_CALL_VIEW, /* afterwards paths may lead to other files than before */
    RT_CALL_EXEC,
    RT_CALL_MAP,      /* mmap of a file as executable code */
    RT_CALL_RING,     /* io_uring: requests that are no system calls */
    RT_CALL_SUBMIT,
    RT_CALL_PTRACE,
    RT_CALL_SECCOMP, /* a filter of its own: calls can fail, or never reach us */
    RT_CALL_PRCTL,   /* the same, or our library has something to tell */
    RT_CALL_RESTRICT, /* Landlock: from now on only some files */
    RT_CALL_CLONE,   /* asks not to be traced, or for mounts of its own */
    RT_CALL_CONNECT,
    RT_CALL_LISTEN,
    RT_CALL_SEND,         /* sendto, if it has an address */
    RT_CALL_SEND_MESSAGE, /* sendmsg: the address is in a struct */
    RT_CALL_SEND_MANY,    /* sendmmsg */
    RT_CALL_ASK_ERROR,    /* getsockopt for SO_ERROR: did connect work? */
    RT_CALL_FOREIGN       /* a call by the rules of another architecture */
} rt_call_kind;

/* Numbers of the arguments. -1: there is none. */
typedef struct rt_call {
    unsigned number;
    rt_call_kind kind;
    signed char dir; /* directory descriptor that `path` is relative to */
    signed char path;
    signed char flags;
    signed char to_dir;
    signed char to;
} rt_call;

/* `id` comes with the stop and was put there by the filter. */
const rt_call *rt_call_by_id(unsigned id);

/*
 * The filter stops the program at the calls above and lets everything else run at
 * full speed. Returns a pointer to static memory; call it once.
 */
const struct sock_fprog *rt_call_filter(void);

#endif
