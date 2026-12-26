/* Shared by the parts of the library that is loaded into observed programs. */
#ifndef RUNTELL_LIBRARY_H
#define RUNTELL_LIBRARY_H

#include "child.h"
#include "log.h"
#include "nt.h"

/* Under this name Detours stores an rt_payload in a process. */
extern const GUID RT_PAYLOAD_GUID;

/* Given to every process that this one starts. */
extern rt_payload rt_settings;

/*
 * What the current thread is doing, in a slot of its own. A plain thread local
 * variable would not do: it is not there yet when a new thread makes its first calls.
 */
extern DWORD rt_thread_slot;

/* Another slot: the new path while MoveFile runs in this thread. */
extern DWORD rt_move_slot;

/* And one for the batch file that this thread is about to start, see processes.c. */
extern DWORD rt_script_slot;

#define RT_QUIET 1u    /* our own code is running: report nothing at all */
#define RT_CREATING 2u /* a process is being created: do not report it twice */
#define RT_SHELL 4u    /* ShellExecute is running */
#define RT_NETWORK 8u  /* a function of the network is running: what it calls is a part of it */

static inline bool rt_thread_is(uintptr_t flags) {
    return ((uintptr_t)NtCurrentTeb()->TlsSlots[rt_thread_slot] & flags) != 0;
}
/* Returns the old flags, to be put back with rt_thread_leave. */
static inline void *rt_thread_enter(uintptr_t flags) {
    void **slot = &NtCurrentTeb()->TlsSlots[rt_thread_slot], *old = *slot;
    *slot = (void *)((uintptr_t)old | flags);
    return old;
}
static inline void rt_thread_leave(void *old) {
    NtCurrentTeb()->TlsSlots[rt_thread_slot] = old;
}
static inline bool rt_quiet(void) {
    return rt_thread_is(RT_QUIET);
}

/* These add their hooks to the current Detours transaction. */
LONG rt_files_attach(void);
LONG rt_processes_attach(void);
LONG rt_network_attach(void);
LONG rt_variables_attach(void);

/* Finds out where a program of Cygwin that is about to start another one has its variables. */
void rt_cygwin_look(const STARTUPINFOW *startup, rt_start *start);

/* Reports the libraries that are loaded already and, from now on, every other one. */
void rt_modules_start(HINSTANCE self);

/* A function of a library that the program may load later, more than once or never. */
typedef struct rt_late_hook {
    const char *name;
    void **original; /* NULL as long as the library is not there */
    void *hook;      /* NULL for a function that we only call */
} rt_late_hook;

typedef struct rt_late_library {
    const wchar_t *name; /* in lower case */
    const rt_late_hook *hooks;
    size_t count;
    unsigned lost; /* what the gap is if hooking fails, or 0 if that is no gap */
    void *base;    /* where the library is with our hooks in it, or NULL */
} rt_late_library;

/* modules.c takes care of them. */
extern rt_late_library rt_logon, rt_service_control, rt_rpc, rt_shell, rt_sockets, rt_lookups,
    rt_ucrt, rt_msvcrt;

/* Called for the program and every library that appears: some tell what is going to happen. */
void rt_services_found_module(const UNICODE_STRING *path);

/* How many processes this one has created. */
extern volatile LONG rt_processes_created;

/* `time` is from rt_log_now. `to` is NULL except for RT_FILE_RENAME. */
void rt_file_event(uint64_t time, rt_file_op op, rt_result result, const char *path,
                   const char *to, rt_existed existed);
rt_result rt_result_from(NTSTATUS status);

/*
 * A set of things that were reported already. It has a fixed size: a thing can be reported
 * twice if it is full, but never go missing. No lock, no allocation.
 */
#define RT_SEEN_SLOTS 4096
typedef struct rt_seen {
    volatile LONG64 slots[RT_SEEN_SLOTS];
} rt_seen;
#define RT_HASH_START 14695981039346656037ull
uint64_t rt_hash(uint64_t hash, const void *data, size_t size);
bool rt_has_seen(rt_seen *set, uint64_t hash);
bool rt_first_time(rt_seen *set, uint64_t hash); /* and remembers it */

/* Called once when the library is loaded, before the first injection. */
void rt_inject_load(void);
int rt_inject(HANDLE process, DWORD pid, const rt_payload *payload);
#ifdef _WIN64
bool rt_import_into_32(HANDLE process, const char *library);
#endif

#endif
