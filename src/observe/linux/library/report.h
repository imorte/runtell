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
    RT_REPORT_ENV
} rt_report;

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

#endif
