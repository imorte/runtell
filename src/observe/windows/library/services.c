/*
 * A program can ask a service to start something. The new process is then a child of
 * the service, where we are not, so all we can do is to notice the request and report
 * a gap.
 */
#include "library.h"
#include "text.h"

#include <rpc.h>
#include <shellapi.h>
#include <winsvc.h>

#include <string.h>

static void report_unseen_child(void) {
    /* CreateProcessWithTokenW starts a service, but we see the process it creates. */
    if (!rt_thread_is(RT_QUIET | RT_CREATING)) rt_log_gap(RT_GAP_PROTECTED, RT_LOST_CHILDREN);
}

/* ---- Starting a service ---- */

static BOOL(WINAPI *start_service_w)(SC_HANDLE service, DWORD count, const wchar_t **arguments);
static BOOL(WINAPI *start_service_a)(SC_HANDLE service, DWORD count, const char **arguments);

static BOOL WINAPI on_start_service_w(SC_HANDLE service, DWORD count, const wchar_t **arguments) {
    BOOL ok = start_service_w(service, count, arguments);
    if (ok) report_unseen_child();
    return ok;
}

static BOOL WINAPI on_start_service_a(SC_HANDLE service, DWORD count, const char **arguments) {
    BOOL ok = start_service_a(service, count, arguments);
    if (ok) report_unseen_child();
    return ok;
}

/* ---- WMI ---- */

/*
 * Win32_Process.Create and other methods of WMI are called with the methods ExecMethod
 * and ExecMethodAsync of the COM interface IWbemServices. Which one it is would be hard
 * to tell, but few of them do not change anything.
 *
 * COM sends all calls to other processes through two functions of rpcrt4.dll, the
 * second one if the thread has windows and must not simply wait for the answer.
 */
static const GUID wmi = {
    0x9556dc99, 0x828c, 0x11cf, {0xa3, 0x7e, 0x00, 0xaa, 0x00, 0x32, 0x40, 0xc7}};
#define EXEC_METHOD 24
#define EXEC_METHOD_ASYNC 25

static RPC_STATUS(RPC_ENTRY *send_receive)(RPC_MESSAGE *message);
static RPC_STATUS(RPC_ENTRY *send)(RPC_MESSAGE *message);

static bool calls_method(const RPC_MESSAGE *message) {
    const RPC_CLIENT_INTERFACE *called = message->RpcInterfaceInformation;
    return (message->ProcNum == EXEC_METHOD || message->ProcNum == EXEC_METHOD_ASYNC) && called &&
           memcmp(&called->InterfaceId.SyntaxGUID, &wmi, sizeof wmi) == 0;
}

static RPC_STATUS RPC_ENTRY on_send_receive(RPC_MESSAGE *message) {
    bool method = calls_method(message);
    RPC_STATUS status = send_receive(message);
    if (method && status == RPC_S_OK) report_unseen_child();
    return status;
}

static RPC_STATUS RPC_ENTRY on_send(RPC_MESSAGE *message) {
    bool method = calls_method(message);
    RPC_STATUS status = send(message);
    if (method && status == RPC_S_OK) report_unseen_child();
    return status;
}

/* ---- The shell ---- */

/*
 * ShellExecute creates most processes itself. But it asks a service for administrator
 * rights, and other programs to open what belongs to them.
 */
static BOOL(WINAPI *shell_execute_ex_w)(SHELLEXECUTEINFOW *info);
static BOOL(WINAPI *shell_execute_ex_a)(SHELLEXECUTEINFOA *info);
static HINSTANCE(WINAPI *shell_execute_w)(HWND window, const wchar_t *verb, const wchar_t *file,
                                          const wchar_t *arguments, const wchar_t *directory,
                                          int show);
static HINSTANCE(WINAPI *shell_execute_a)(HWND window, const char *verb, const char *file,
                                          const char *arguments, const char *directory, int show);

typedef struct shell_call {
    void *flags;
    LONG created;
} shell_call;

static shell_call begin(void) {
    shell_call call = {NULL, rt_processes_created};
    call.flags = rt_thread_enter(RT_SHELL);
    return call;
}

static void end(shell_call call, bool ok) {
    rt_thread_leave(call.flags);
    /* One of these functions may call another. Only the outer one reports. */
    if (ok && !rt_thread_is(RT_SHELL) && rt_processes_created == call.created) {
        report_unseen_child();
    }
}

static BOOL WINAPI on_shell_execute_ex_w(SHELLEXECUTEINFOW *info) {
    shell_call call = begin();
    BOOL ok = shell_execute_ex_w(info);
    end(call, ok);
    return ok;
}

static BOOL WINAPI on_shell_execute_ex_a(SHELLEXECUTEINFOA *info) {
    shell_call call = begin();
    BOOL ok = shell_execute_ex_a(info);
    end(call, ok);
    return ok;
}

/* These two return a number above 32 if all went well. */
static HINSTANCE WINAPI on_shell_execute_w(HWND window, const wchar_t *verb, const wchar_t *file,
                                           const wchar_t *arguments, const wchar_t *directory,
                                           int show) {
    shell_call call = begin();
    HINSTANCE result = shell_execute_w(window, verb, file, arguments, directory, show);
    end(call, (INT_PTR)result > 32);
    return result;
}

static HINSTANCE WINAPI on_shell_execute_a(HWND window, const char *verb, const char *file,
                                           const char *arguments, const char *directory, int show) {
    shell_call call = begin();
    HINSTANCE result = shell_execute_a(window, verb, file, arguments, directory, show);
    end(call, (INT_PTR)result > 32);
    return result;
}

/* ---- */

/*
 * These cannot be caught when they ask for something, but having them in a process means
 * that it is about to. taskschd.dll is the Task Scheduler, the others belong to WSL.
 */
static const wchar_t *const helpers[] = {L"\\taskschd.dll", L"\\wslapi.dll", L"\\wsl.exe",
                                         L"\\system32\\bash.exe"};

void rt_services_found_module(HMODULE module, const UNICODE_STRING *path,
                              const UNICODE_STRING *name) {
    static const rt_late_hook services[] = {
        {"StartServiceW", (void **)&start_service_w, on_start_service_w},
        {"StartServiceA", (void **)&start_service_a, on_start_service_a},
    };
    static const rt_late_hook rpc[] = {
        {"I_RpcSendReceive", (void **)&send_receive, on_send_receive},
        {"I_RpcSend", (void **)&send, on_send},
    };
    static const rt_late_hook shell[] = {
        {"ShellExecuteExW", (void **)&shell_execute_ex_w, on_shell_execute_ex_w},
        {"ShellExecuteExA", (void **)&shell_execute_ex_a, on_shell_execute_ex_a},
        {"ShellExecuteW", (void **)&shell_execute_w, on_shell_execute_w},
        {"ShellExecuteA", (void **)&shell_execute_a, on_shell_execute_a},
    };
    rt_attach_exports(module, name, L"sechost.dll", services, sizeof services / sizeof *services);
    rt_attach_exports(module, name, L"rpcrt4.dll", rpc, sizeof rpc / sizeof *rpc);
    rt_attach_exports(module, name, L"shell32.dll", shell, sizeof shell / sizeof *shell);

    size_t length = path->Length / sizeof(wchar_t);
    for (size_t i = 0; i < sizeof helpers / sizeof *helpers; i++) {
        size_t n = wcslen(helpers[i]);
        if (length > n && rt_starts_with(path->Buffer + length - n, n, helpers[i])) {
            report_unseen_child();
        }
    }
}
