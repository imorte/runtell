/* Hooks for everything that starts or ends a process. */
#include "library.h"
#include "text.h"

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

/* `process` is suspended. */
static void adopt(HANDLE process) {
    DWORD pid = GetProcessId(process);
    if (rt_log_over()) return;
    if (!pid) {
        rt_log_gap(RT_GAP_INJECT, RT_LOST_CHILDREN);
        return;
    }
    void *old = rt_thread_enter(RT_QUIET);
    rt_child_adopt(process, pid, GetCurrentProcessId(), &rt_settings, rt_inject);
    rt_thread_leave(old);
}

/* The original has been called with CREATE_SUSPENDED added to `flags`. */
static BOOL finish(BOOL ok, DWORD flags, const PROCESS_INFORMATION *info) {
    if (ok) {
        DWORD error = GetLastError();
        adopt(info->hProcess);
        if (!(flags & CREATE_SUSPENDED)) ResumeThread(info->hThread);
        SetLastError(error);
    }
    return ok;
}

static BOOL WINAPI on_create_process(HANDLE token, const wchar_t *program, wchar_t *line,
                                     SECURITY_ATTRIBUTES *process_security,
                                     SECURITY_ATTRIBUTES *thread_security, BOOL inherit,
                                     DWORD flags, void *environment, const wchar_t *directory,
                                     STARTUPINFOW *startup, PROCESS_INFORMATION *info,
                                     HANDLE *new_token) {
    if (rt_quiet() || !info) {
        return create_process(token, program, line, process_security, thread_security, inherit,
                              flags, environment, directory, startup, info, new_token);
    }
    void *old = rt_thread_enter(RT_CREATING);
    BOOL ok = create_process(token, program, line, process_security, thread_security, inherit,
                             flags | CREATE_SUSPENDED, environment, directory, startup, info,
                             new_token);
    rt_thread_leave(old);
    return finish(ok, flags, info);
}

/* These two ask a service to create the process, so the function above is not called. */
static BOOL WINAPI on_create_with_token(HANDLE token, DWORD logon, const wchar_t *program,
                                        wchar_t *line, DWORD flags, void *environment,
                                        const wchar_t *directory, STARTUPINFOW *startup,
                                        PROCESS_INFORMATION *info) {
    if (rt_quiet() || !info) {
        return create_with_token(token, logon, program, line, flags, environment, directory,
                                 startup, info);
    }
    BOOL ok = create_with_token(token, logon, program, line, flags | CREATE_SUSPENDED, environment,
                                directory, startup, info);
    return finish(ok, flags, info);
}

static BOOL WINAPI on_create_with_logon(const wchar_t *user, const wchar_t *domain,
                                        const wchar_t *password, DWORD logon,
                                        const wchar_t *program, wchar_t *line, DWORD flags,
                                        void *environment, const wchar_t *directory,
                                        STARTUPINFOW *startup, PROCESS_INFORMATION *info) {
    if (rt_quiet() || !info) {
        return create_with_logon(user, domain, password, logon, program, line, flags, environment,
                                 directory, startup, info);
    }
    BOOL ok = create_with_logon(user, domain, password, logon, program, line,
                                flags | CREATE_SUSPENDED, environment, directory, startup, info);
    return finish(ok, flags, info);
}

/* For programs that go around CreateProcess. */
static NTSTATUS NTAPI on_create_user_process(HANDLE *process, HANDLE *thread,
                                             ACCESS_MASK process_access, ACCESS_MASK thread_access,
                                             OBJECT_ATTRIBUTES *process_name,
                                             OBJECT_ATTRIBUTES *thread_name, ULONG process_flags,
                                             ULONG thread_flags, void *parameters,
                                             void *create_info, void *attributes) {
    bool ours = !rt_thread_is(RT_QUIET | RT_CREATING);
    ULONG added = ours ? RT_THREAD_CREATE_SUSPENDED : 0;
    NTSTATUS status = rt_nt.create_user_process(
        process, thread, process_access, thread_access, process_name, thread_name, process_flags,
        thread_flags | added, parameters, create_info, attributes);
    /* STATUS_PROCESS_CLONED: this is the copy of a process that was just cloned. */
    if (!ours || !NT_SUCCESS(status) || status == STATUS_PROCESS_CLONED) return status;
    DWORD error = GetLastError();
    if (parameters) {
        adopt(*process);
    } else {
        /* A clone has our library and its hooks already. */
        rt_child_report(*process, GetProcessId(*process), GetCurrentProcessId());
    }
    if (!(thread_flags & RT_THREAD_CREATE_SUSPENDED)) ResumeThread(*thread);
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

/* GetProcAddress could make the loader do more than look up a name. */
static BOOL CALLBACK find_export(void *context, ULONG ordinal, const char *name, void *code) {
    (void)context;
    (void)ordinal;
    if (!name || !code) return TRUE;
    if (strcmp(name, "CreateProcessWithTokenW") == 0) {
        CopyMemory(&create_with_token, &code, sizeof code);
    } else if (strcmp(name, "CreateProcessWithLogonW") == 0) {
        CopyMemory(&create_with_logon, &code, sizeof code);
    }
    return TRUE;
}

void rt_processes_found_module(HMODULE module, const UNICODE_STRING *name) {
    static const wchar_t advapi[] = L"advapi32.dll";
    if (name->Length != sizeof advapi - sizeof *advapi || create_with_token ||
        !rt_starts_with(name->Buffer, name->Length / sizeof(wchar_t), advapi)) {
        return;
    }
    /* No other thread can be running this code: the loader has only just mapped it. */
    if (!DetourEnumerateExports(module, NULL, find_export)) return;
    if (DetourTransactionBegin() != NO_ERROR) return;
    DetourUpdateThread(GetCurrentThread());
    if (create_with_token) DetourAttach((void **)&create_with_token, on_create_with_token);
    if (create_with_logon) DetourAttach((void **)&create_with_logon, on_create_with_logon);
    DetourTransactionCommit();
}
