/* Hooks for everything that starts or ends a process. */
#include "library.h"
#include "paths.h"

#include "detours.h"

#include <string.h>

/* ---- Starting ---- */

/*
 * All forms of CreateProcess, with or without another user's token, end up in this
 * function of kernelbase.dll. It is not documented but has been the same since
 * Windows XP. If it is not there, the hook in ntdll does the work alone.
 */
static BOOL(WINAPI *create_process)(HANDLE token, const wchar_t *program, wchar_t *line,
                                    SECURITY_ATTRIBUTES *process_security,
                                    SECURITY_ATTRIBUTES *thread_security, BOOL inherit, DWORD flags,
                                    void *environment, const wchar_t *directory,
                                    STARTUPINFOW *startup, PROCESS_INFORMATION *info,
                                    HANDLE *new_token);

static BOOL(WINAPI *create_with_token)(HANDLE token, DWORD logon, const wchar_t *program,
                                       wchar_t *line, DWORD flags, void *environment,
                                       const wchar_t *directory, STARTUPINFOW *startup,
                                       PROCESS_INFORMATION *info);

static BOOL(WINAPI *create_with_logon)(const wchar_t *user, const wchar_t *domain,
                                       const wchar_t *password, DWORD logon, const wchar_t *program,
                                       wchar_t *line, DWORD flags, void *environment,
                                       const wchar_t *directory, STARTUPINFOW *startup,
                                       PROCESS_INFORMATION *info);

volatile LONG rt_processes_created;

/*
 * New processes are created suspended, so that our library gets into them first. `held` means
 * that the program wants that itself, so we do not have to let go of the process.
 */
static void *begin(bool held) {
    if (!held) rt_log_creating(1);
    return rt_thread_enter(RT_CREATING);
}

static void adopt(HANDLE process, const rt_start *start) {
    DWORD pid = GetProcessId(process);
    if (!pid) {
        rt_log_gap(RT_GAP_INJECT, RT_LOST_CHILDREN);
        return;
    }
    void *old = rt_thread_enter(RT_QUIET);
    rt_child_adopt(process, pid, GetCurrentProcessId(), start, &rt_settings, rt_inject);
    rt_thread_leave(old);
}

/*
 * CreateProcess first hands a batch file to the system like any other program. That is refused,
 * and it starts cmd.exe instead. The refused attempt tells which file it is.
 */
#define NAME_OF_IMAGE 0x20005 /* an attribute of NtCreateUserProcess */

typedef struct attributes {
    SIZE_T size;
    struct {
        ULONG_PTR kind;
        SIZE_T size;
        wchar_t *value;
        SIZE_T *returned;
    } each[1];
} attributes;

static void remember_script(const attributes *given) {
    void **slot = &NtCurrentTeb()->TlsSlots[rt_script_slot];
    size_t count = (given->size - offsetof(attributes, each)) / sizeof *given->each;
    for (size_t i = 0; i < count; i++) {
        UNICODE_STRING name;
        if (given->each[i].kind != NAME_OF_IMAGE) continue;
        name.Buffer = given->each[i].value;
        name.Length = name.MaximumLength = (USHORT)given->each[i].size;
        const size_t length = name.Length / sizeof(wchar_t);
        if (length < 4 || (!rt_starts_with(name.Buffer + length - 4, 4, L".bat") &&
                           !rt_starts_with(name.Buffer + length - 4, 4, L".cmd"))) {
            return;
        }
        rt_paths *p = *slot ? *slot : rt_paths_take();
        if (!p) return;
        bool known = rt_path_of_dos_name(p, &name);
        if (known) p->wide[p->length] = L'\0';
        else rt_paths_give(p);
        *slot = known ? p : NULL;
    }
}

/* To be given back with rt_paths_give, or NULL if this is not a batch file. */
static rt_paths *take_script(void) {
    void **slot = &NtCurrentTeb()->TlsSlots[rt_script_slot];
    rt_paths *script = *slot;
    *slot = NULL;
    return script;
}

/* `old` is from begin. `startup` is NULL if a service creates the process. */
static BOOL finish(BOOL ok, void *old, bool held, const STARTUPINFOW *startup,
                   const PROCESS_INFORMATION *info) {
    DWORD error = GetLastError();
    rt_paths *script = take_script();
    rt_thread_leave(old);
    if (ok) {
        rt_start start = {held, script ? script->wide : NULL, RT_OWN_VARIABLES, NULL};
        InterlockedIncrement(&rt_processes_created);
        if (startup) rt_cygwin_look(startup, &start);
        adopt(info->hProcess, &start);
        if (!held) ResumeThread(info->hThread);
    }
    if (script) rt_paths_give(script);
    if (!held) rt_log_creating(-1);
    SetLastError(error);
    return ok;
}

/* Without Runtell there is nobody to report to, nor to let go of a process if we cannot. */
static bool on_our_own(void) {
    return rt_quiet() || rt_log_over();
}

static BOOL WINAPI on_create_process(HANDLE token, const wchar_t *program, wchar_t *line,
                                     SECURITY_ATTRIBUTES *process_security,
                                     SECURITY_ATTRIBUTES *thread_security, BOOL inherit,
                                     DWORD flags, void *environment, const wchar_t *directory,
                                     STARTUPINFOW *startup, PROCESS_INFORMATION *info,
                                     HANDLE *new_token) {
    if (!info || on_our_own()) {
        return create_process(token, program, line, process_security, thread_security, inherit,
                              flags, environment, directory, startup, info, new_token);
    }
    bool held = (flags & CREATE_SUSPENDED) != 0;
    void *old = begin(held);
    BOOL ok = create_process(token, program, line, process_security, thread_security, inherit,
                             flags | CREATE_SUSPENDED, environment, directory, startup, info,
                             new_token);
    return finish(ok, old, held, startup, info);
}

/* These two ask a service to create the process, so the function above is not called. */
static BOOL WINAPI on_create_with_token(HANDLE token, DWORD logon, const wchar_t *program,
                                        wchar_t *line, DWORD flags, void *environment,
                                        const wchar_t *directory, STARTUPINFOW *startup,
                                        PROCESS_INFORMATION *info) {
    if (!info || on_our_own()) {
        return create_with_token(token, logon, program, line, flags, environment, directory,
                                 startup, info);
    }
    bool held = (flags & CREATE_SUSPENDED) != 0;
    void *old = begin(held);
    BOOL ok = create_with_token(token, logon, program, line, flags | CREATE_SUSPENDED, environment,
                                directory, startup, info);
    return finish(ok, old, held, NULL, info);
}

static BOOL WINAPI on_create_with_logon(const wchar_t *user, const wchar_t *domain,
                                        const wchar_t *password, DWORD logon,
                                        const wchar_t *program, wchar_t *line, DWORD flags,
                                        void *environment, const wchar_t *directory,
                                        STARTUPINFOW *startup, PROCESS_INFORMATION *info) {
    if (!info || on_our_own()) {
        return create_with_logon(user, domain, password, logon, program, line, flags, environment,
                                 directory, startup, info);
    }
    bool held = (flags & CREATE_SUSPENDED) != 0;
    void *old = begin(held);
    BOOL ok = create_with_logon(user, domain, password, logon, program, line,
                                flags | CREATE_SUSPENDED, environment, directory, startup, info);
    return finish(ok, old, held, NULL, info);
}

/*
 * We let go of the thread through its handle, for which the program may not have asked for
 * enough rights. It gets one with exactly those it wanted: it could pass the handle on.
 */
static void take_rights(HANDLE *thread, ACCESS_MASK wanted, const OBJECT_ATTRIBUTES *name) {
    HANDLE less;
    BOOL inherit = name && name->Attributes & OBJ_INHERIT;
    if (!DuplicateHandle(GetCurrentProcess(), *thread, GetCurrentProcess(), &less, wanted, inherit,
                         0)) {
        return;
    }
    rt_nt.close(*thread);
    *thread = less;
}

/* For programs that go around CreateProcess. */
static NTSTATUS NTAPI on_create_user_process(HANDLE *process, HANDLE *thread,
                                             ACCESS_MASK process_access, ACCESS_MASK thread_access,
                                             OBJECT_ATTRIBUTES *process_name,
                                             OBJECT_ATTRIBUTES *thread_name, ULONG process_flags,
                                             ULONG thread_flags, void *parameters,
                                             void *create_info, void *list) {
    if (rt_thread_is(RT_QUIET | RT_CREATING) || rt_log_over()) {
        NTSTATUS status = rt_nt.create_user_process(
            process, thread, process_access, thread_access, process_name, thread_name,
            process_flags, thread_flags, parameters, create_info, list);
        if (!NT_SUCCESS(status) && list && rt_thread_is(RT_CREATING)) {
            DWORD error = GetLastError();
            remember_script(list);
            SetLastError(error);
        }
        return status;
    }
    const ACCESS_MASK enough =
        THREAD_SUSPEND_RESUME | GENERIC_WRITE | GENERIC_ALL | MAXIMUM_ALLOWED;
    bool held = (thread_flags & RT_THREAD_CREATE_SUSPENDED) != 0;
    ACCESS_MASK added = held || thread_access & enough ? 0 : THREAD_SUSPEND_RESUME;
    if (!held) rt_log_creating(1);
    NTSTATUS status = rt_nt.create_user_process(
        process, thread, process_access, thread_access | added, process_name, thread_name,
        process_flags, thread_flags | RT_THREAD_CREATE_SUSPENDED, parameters, create_info, list);
    /* This is the copy of a process that was just cloned. The original counts for itself. */
    if (status == STATUS_PROCESS_CLONED) return status;
    DWORD error = GetLastError();
    if (NT_SUCCESS(status)) {
        InterlockedIncrement(&rt_processes_created);
        if (parameters) {
            const rt_start start = {held, NULL, RT_OWN_VARIABLES, NULL};
            adopt(*process, &start);
        } else {
            /* A clone has our library and its hooks already. */
            rt_child_report(*process, GetProcessId(*process), GetCurrentProcessId());
        }
        if (!held) ResumeThread(*thread);
        if (added) take_rights(thread, thread_access, thread_name);
    }
    if (!held) rt_log_creating(-1);
    SetLastError(error);
    return status;
}

/* ---- Ending ---- */

/*
 * Runtell learns from the system how every process ended, but only a moment later. By
 * then the parent may have gone on, and it would look as if it had not waited. So a
 * process also reports its own end, and the end of one that it kills. The first report
 * counts.
 */
static void report_exit(DWORD pid, NTSTATUS code) {
    rt_event e;
    memset(&e, 0, sizeof e);
    e.type = RT_EVENT_EXIT;
    e.proc = pid;
    e.time_us = rt_log_now();
    e.u.exit.code = (int64_t)(DWORD)code;
    rt_log_event(&e);
}

static NTSTATUS NTAPI on_terminate_process(HANDLE process, NTSTATUS code) {
    /* Without a handle it only ends the other threads, as the first step of ExitProcess. */
    if (process == GetCurrentProcess()) report_exit(GetCurrentProcessId(), code);
    NTSTATUS status = rt_nt.terminate_process(process, code);
    if (process && status == STATUS_SUCCESS && !rt_quiet()) {
        DWORD error = GetLastError();
        DWORD pid = GetProcessId(process);
        if (pid) report_exit(pid, code);
        SetLastError(error);
    }
    return status;
}

/* ---- */

LONG rt_processes_attach(void) {
    HMODULE base = GetModuleHandleW(L"kernelbase.dll");
    FARPROC found = base ? GetProcAddress(base, "CreateProcessInternalW") : NULL;
    LONG error = NO_ERROR;
    CopyMemory(&create_process, &found, sizeof found);
    if (create_process) error = DetourAttach((void **)&create_process, on_create_process);
    if (!error && rt_nt.create_user_process) {
        error = DetourAttach((void **)&rt_nt.create_user_process, on_create_user_process);
    }
    if (!error) error = DetourAttach((void **)&rt_nt.terminate_process, on_terminate_process);
    return error;
}

static const rt_late_hook logon[] = {
    {"CreateProcessWithTokenW", (void **)&create_with_token, on_create_with_token},
    {"CreateProcessWithLogonW", (void **)&create_with_logon, on_create_with_logon},
};
rt_late_library rt_logon = {L"advapi32.dll", logon, 2, RT_LOST_CHILDREN, NULL};
