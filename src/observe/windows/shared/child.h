/* What happens to every new process before it runs its first instruction. */
#ifndef RUNTELL_CHILD_H
#define RUNTELL_CHILD_H

#include "log.h"

/* The name of a library is ASCII and short enough for rundll32, see inject.c. */
#define RT_LIBRARY_MAX 230

#define RT_LIBRARY_32 "runtell32.dll"
#define RT_LIBRARY_64 "runtell64.dll"

/*
 * How the path of a library starts if its directory has no name in ASCII and got one from
 * Runtell, see observer.c. Only the logon session of Runtell knows that name.
 */
#define RT_LIBRARY_ALIAS "\\\\.\\runtell-"

/*
 * What our library finds in the process it was loaded into. The same for 32-bit
 * and 64-bit programs, since one can start the other.
 */
typedef struct rt_payload {
    uint32_t size;    /* sizeof(rt_payload), as a check */
    uint32_t section; /* handle of the first segment, valid in the new process */
    uint32_t job;     /* handle of the job that all observed processes belong to, or 0 */
    wchar_t session[RT_SESSION_MAX];
    char library32[RT_LIBRARY_MAX]; /* empty if there is none */
    char library64[RT_LIBRARY_MAX];
} rt_payload;

#define RT_LOADED (-1)

/*
 * Makes a suspended process load our library. Returns RT_LOADED or an rt_gap_reason.
 * On failure the process is left able to run. Defined and exported by our library;
 * Runtell takes it from there, so that this code exists only once.
 */
typedef int (*rt_inject_function)(HANDLE process, DWORD pid, const rt_payload *payload);
#define RT_INJECT_ORDINAL 2

/* What cannot be seen in the new process. All zeros is what an ordinary one has. */
typedef struct rt_start {
    bool held;             /* the program wants it to stay suspended */
    const wchar_t *script; /* if this is the cmd.exe for a batch file, the full path of that */
    enum {
        RT_OWN_VARIABLES,  /* they are where Windows keeps them */
        RT_SAME_VARIABLES, /* it has those of its parent */
        RT_GIVEN_VARIABLES /* they are here */
    } variables_from;
    const char **variables; /* freed by rt_child_adopt; NULL if nobody knows them */
} rt_start;

/*
 * Reports a new, still suspended process and loads our library into it. If that is
 * not possible, reports a gap instead; the process can run in any case. `parent` is
 * 0 for the command itself. `inject` may be NULL if there is no library.
 */
void rt_child_adopt(HANDLE process, DWORD pid, DWORD parent, const rt_start *start,
                    const rt_payload *settings, rt_inject_function inject);

/* Only reports it: for a process that has our library already. */
void rt_child_report(HANDLE process, DWORD pid, DWORD parent);

#endif
