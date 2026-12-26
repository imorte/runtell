#include "child.h"

#include "text.h"

#include <string.h>

#define NAME_MAX_UNITS 32768 /* the longest path and the longest command line */

/* Not on the stack: the program may have given its thread a small one. */
typedef struct names {
    wchar_t wide[NAME_MAX_UNITS];
    char path[RT_UTF8_SIZE(NAME_MAX_UNITS)];
    union {
        UNICODE_STRING string; /* followed by its text */
        char space[sizeof(UNICODE_STRING) + NAME_MAX_UNITS * sizeof(wchar_t)];
    } line;
} names;

static void fill(rt_event *e, rt_event_type type, DWORD pid) {
    memset(e, 0, sizeof *e);
    e->type = type;
    e->proc = pid;
    e->time_us = rt_log_now();
}

static void report_process(names *n, HANDLE process, DWORD pid, DWORD parent) {
    DWORD length = NAME_MAX_UNITS;
    const char **arguments = NULL;
    rt_event e;
    fill(&e, RT_EVENT_PROCESS, pid);
    if (!QueryFullProcessImageNameW(process, 0, n->wide, &length)) {
        length = (DWORD)wcslen(wcscpy(n->wide, L"unknown"));
    }
    rt_utf8(n->path, n->wide, length);
    if (NT_SUCCESS(rt_nt.query_process(process, RT_INFO_COMMAND_LINE, &n->line, sizeof n->line,
                                       NULL))) {
        const UNICODE_STRING *line = &n->line.string;
        static const wchar_t cmd[] = L"\\cmd.exe";
        const size_t n_cmd = sizeof cmd / sizeof *cmd - 1;
        bool shell = length > n_cmd && rt_starts_with(n->wide + length - n_cmd, n_cmd, cmd);
        arguments = rt_split_arguments(line->Buffer, line->Length / sizeof(wchar_t), shell);
    }
    e.u.process.parent = parent;
    e.u.process.path = n->path;
    e.u.process.argv = arguments;
    rt_log_event(&e);
    rt_free_arguments(arguments);
}

/*
 * A process can be created outside of the job of its parent; all programs of Cygwin and
 * Git Bash are. Runtell would never learn how it ended, so put it back. This job has no
 * limits: being in it changes nothing for the process.
 */
static void enter_job(HANDLE process, HANDLE job) {
    BOOL inside = TRUE;
    if (job && IsProcessInJob(process, job, &inside) && !inside) {
        AssignProcessToJobObject(job, process);
    }
}

/* Gives the new process a handle of its own. It is not inherited any further. */
static uint32_t give(HANDLE process, HANDLE handle, DWORD access, DWORD options) {
    HANDLE remote = NULL;
    if (!handle || !DuplicateHandle(GetCurrentProcess(), handle, process, &remote, access, FALSE,
                                    options)) {
        return 0;
    }
    return (uint32_t)(uintptr_t)remote;
}

static void take_back(HANDLE process, uint32_t remote) {
    if (!remote) return;
    DuplicateHandle(process, (HANDLE)(uintptr_t)remote, NULL, NULL, 0, FALSE,
                    DUPLICATE_CLOSE_SOURCE);
}

/* Returns the segment and what became of it, as rt_inject_function does. */
static HANDLE prepare(HANDLE process, DWORD pid, bool held, const rt_payload *settings,
                      rt_inject_function inject, int *outcome) {
    HANDLE section =
        rt_log_create(settings->session, held ? RT_SEGMENT_HELD : RT_SEGMENT_FIRST, pid);
    HANDLE job = (HANDLE)(uintptr_t)settings->job;
    rt_payload payload = *settings;
#ifdef _M_ARM64
    *outcome = RT_GAP_ARCH;
#else
    *outcome = RT_GAP_INJECT;
#endif
    if (!section || !inject) return section;
    payload.section = give(process, section, 0, DUPLICATE_SAME_ACCESS);
    if (!payload.section) {
        if (GetLastError() == ERROR_ACCESS_DENIED) *outcome = RT_GAP_PROTECTED;
        return section;
    }
    payload.job = give(process, job, JOB_OBJECT_ASSIGN_PROCESS | JOB_OBJECT_QUERY, 0);
    *outcome = inject(process, pid, &payload);
    if (*outcome != RT_LOADED) {
        take_back(process, payload.section);
        take_back(process, payload.job);
    }
    return section;
}

void rt_child_adopt(HANDLE process, DWORD pid, DWORD parent, bool held, const rt_payload *settings,
                    rt_inject_function inject) {
    int outcome;
    names *n = VirtualAlloc(NULL, sizeof *n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!n) {
        rt_log_gap(RT_GAP_DROPPED, RT_LOST_CHILDREN);
        return;
    }
    report_process(n, process, pid, parent);
    enter_job(process, (HANDLE)(uintptr_t)settings->job);

    /*
     * The first segment is created here and not in the new process, because that one
     * may have fewer rights. If our library never starts there, the segment stays
     * empty and Runtell notices it in the end.
     */
    HANDLE section = prepare(process, pid, held, settings, inject, &outcome);
    if (outcome != RT_LOADED) {
        rt_event e;
        fill(&e, RT_EVENT_GAP, pid);
        e.u.gap.reason = (rt_gap_reason)outcome;
        e.u.gap.lost = RT_LOST_ALL;
        e.u.gap.what = n->path;
        if (section) {
            rt_log_event_to(section, &e); /* not empty any more: one gap is enough */
        } else {
            rt_log_event(&e);
        }
    }
    if (section) rt_nt.close(section);
    VirtualFree(n, 0, MEM_RELEASE);
}

void rt_child_report(HANDLE process, DWORD pid, DWORD parent) {
    names *n = VirtualAlloc(NULL, sizeof *n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!n) {
        rt_log_gap(RT_GAP_DROPPED, RT_LOST_CHILDREN);
        return;
    }
    report_process(n, process, pid, parent);
    VirtualFree(n, 0, MEM_RELEASE);
}
