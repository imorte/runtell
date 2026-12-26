/*
 * How the library inside a program talks to the tracer: with a system call that means nothing
 * to the system, prctl(RT_REPORT, what, ...). The filter stops the program there, and the
 * tracer reads the rest from its memory. Without a tracer the call fails, and nothing else.
 *
 * Any program can make this call. All it can achieve is wrong events about itself.
 */
#ifndef RUNTELL_LINUX_REPORT_H
#define RUNTELL_LINUX_REPORT_H

#include <stdint.h>

#define RT_REPORT 0x5254454cu

typedef enum rt_report {
    /* Name of the variable, 1 if it is set, its value or 0. */
    RT_REPORT_ENV,

    /*
     * rt_lookup_mark, name of the host or 0 if it is none. Until the end all sockets are part of
     * the lookup.
     */
    RT_REPORT_LOOKUP,

    /* rt_lookup_mark, addresses of 16 bytes, how many. IPv4 is written as ::ffff:1.2.3.4. */
    RT_REPORT_FOUND,

    /* rt_lookup_mark, rt_result or RT_NO_RESULT. */
    RT_REPORT_LOOKUP_END
} rt_report;

/* The program has to ask again with more room for the answer. */
#define RT_NO_RESULT 0xffu

/*
 * What the tracer tells the library. It is on the stack of the program, right before the text
 * of the variable that loads the library, and in the same page of memory.
 */
typedef struct rt_library_note {
    uint64_t check;    /* its own address, inverted */
    uint64_t entry;    /* where the environment leads to the variable */
    uint64_t original; /* what was there before; or 0, and then the variable is there twice */
    uint64_t quiet;    /* 1: a call could be the end of the program */
} rt_library_note;

#define RT_PAGE 4096 /* the smallest there is */

/*
 * In the frame of a function that looks up a host. It holds its own address, inverted, so that
 * the tracer notices if the function was left with longjmp.
 */
typedef struct rt_lookup_mark {
    uint64_t check;
} rt_lookup_mark;

#endif
