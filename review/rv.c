/* Small actions to compare with and without the observer. */
#define _CRT_SECURE_NO_WARNINGS
#define WIN32_NO_STATUS
#include <windows.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>
#include <winternl.h>
#include <process.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#pragma comment(lib, "ntdll.lib")

static wchar_t self[MAX_PATH * 4];

static void show(const wchar_t *text) {
    char utf8[16384];
    int n = WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, sizeof utf8, NULL, NULL);
    if (n > 0) fputs(utf8, stdout);
}

static HANDLE start(const wchar_t *arguments, DWORD flags, STARTUPINFOEXW *ex, DWORD *error) {
    wchar_t line[4000];
    STARTUPINFOW plain = {sizeof plain};
    PROCESS_INFORMATION info;
    swprintf(line, 4000, L"\"%ls\" %ls", self, arguments);
    if (!CreateProcessW(self, line, NULL, NULL, FALSE, flags, NULL, NULL,
                        ex ? &ex->StartupInfo : &plain, &info)) {
        *error = GetLastError();
        return NULL;
    }
    *error = 0;
    CloseHandle(info.hThread);
    return info.hProcess;
}

static void wait_for(const char *name, HANDLE process, DWORD error) {
    DWORD code = 0;
    if (!process) {
        printf("%s: not started, error %lu\n", name, error);
        return;
    }
    if (WaitForSingleObject(process, 15000) != WAIT_OBJECT_0) {
        printf("%s: HANGS\n", name);
        TerminateProcess(process, 99);
    }
    GetExitCodeProcess(process, &code);
    printf("%s: ended with 0x%lx\n", name, code);
    CloseHandle(process);
}

static int raw(int argc, wchar_t **argv) {
    const wchar_t *line = GetCommandLineW();
    if (*line == L'"') {
        line = wcschr(line + 1, L'"');
        line = line ? line + 1 : L"";
    } else {
        while (*line && *line != L' ') line++;
    }
    printf("tail <");
    show(line);
    printf(">\n");
    for (int i = 1; i < argc; i++) {
        printf("[");
        show(argv[i]);
        printf("]");
    }
    printf("\n");
    return 0;
}

static int argv_to_file(int argc, wchar_t **argv) {
    FILE *f = _wfopen(argv[2], L"wb");
    if (!f) return 1;
    for (int i = 3; i < argc; i++) {
        fwrite(argv[i], 2, wcslen(argv[i]), f);
        fwrite(L"\n", 2, 1, f);
    }
    fclose(f);
    return 0;
}

static int touch(const wchar_t *name) {
    HANDLE h = CreateFileW(name, GENERIC_WRITE, 7, NULL, CREATE_ALWAYS, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 1;
    CloseHandle(h);
    return 0;
}

/* ---- Mitigation policies ---- */

static int policies(void) {
    static const struct {
        const char *name;
        DWORD64 one, two;
    } each[] = {
        {"none", 0, 0},
        {"heap terminate", PROCESS_CREATION_MITIGATION_POLICY_HEAP_TERMINATE_ALWAYS_ON, 0},
        {"force relocate", PROCESS_CREATION_MITIGATION_POLICY_FORCE_RELOCATE_IMAGES_ALWAYS_ON, 0},
        {"force relocate, required",
         PROCESS_CREATION_MITIGATION_POLICY_FORCE_RELOCATE_IMAGES_ALWAYS_ON_REQ_RELOCS, 0},
        {"bottom up", PROCESS_CREATION_MITIGATION_POLICY_BOTTOM_UP_ASLR_ALWAYS_ON, 0},
        {"high entropy", PROCESS_CREATION_MITIGATION_POLICY_HIGH_ENTROPY_ASLR_ALWAYS_ON, 0},
        {"strict handles", PROCESS_CREATION_MITIGATION_POLICY_STRICT_HANDLE_CHECKS_ALWAYS_ON, 0},
        {"no win32k", PROCESS_CREATION_MITIGATION_POLICY_WIN32K_SYSTEM_CALL_DISABLE_ALWAYS_ON, 0},
        {"no extension points",
         PROCESS_CREATION_MITIGATION_POLICY_EXTENSION_POINT_DISABLE_ALWAYS_ON, 0},
        {"no dynamic code", PROCESS_CREATION_MITIGATION_POLICY_PROHIBIT_DYNAMIC_CODE_ALWAYS_ON, 0},
        {"cfg", PROCESS_CREATION_MITIGATION_POLICY_CONTROL_FLOW_GUARD_ALWAYS_ON, 0},
        {"cfg export suppression",
         PROCESS_CREATION_MITIGATION_POLICY_CONTROL_FLOW_GUARD_EXPORT_SUPPRESSION, 0},
        {"microsoft only",
         PROCESS_CREATION_MITIGATION_POLICY_BLOCK_NON_MICROSOFT_BINARIES_ALWAYS_ON, 0},
        {"microsoft or store",
         PROCESS_CREATION_MITIGATION_POLICY_BLOCK_NON_MICROSOFT_BINARIES_ALLOW_STORE, 0},
        {"no fonts", PROCESS_CREATION_MITIGATION_POLICY_FONT_DISABLE_ALWAYS_ON, 0},
        {"no remote images", PROCESS_CREATION_MITIGATION_POLICY_IMAGE_LOAD_NO_REMOTE_ALWAYS_ON, 0},
        {"no low label images",
         PROCESS_CREATION_MITIGATION_POLICY_IMAGE_LOAD_NO_LOW_LABEL_ALWAYS_ON, 0},
        {"prefer system32",
         PROCESS_CREATION_MITIGATION_POLICY_IMAGE_LOAD_PREFER_SYSTEM32_ALWAYS_ON, 0},
        {"loader integrity continuity", 0, 1ull << 4},
        {"strict cfg", 0, 1ull << 8},
        {"strict cfg with cfg", PROCESS_CREATION_MITIGATION_POLICY_CONTROL_FLOW_GUARD_ALWAYS_ON,
         1ull << 8},
        {"module tampering protection", 0, 1ull << 12},
        {"shadow stacks", 0, 1ull << 28},
        {"shadow stacks, strict", 0, 3ull << 28},
        {"set context validation", 0, 1ull << 32},
        {"no non-cet libraries", 0, 1ull << 36},
        {"redirection trust", 0, 1ull << 52},
    };
    for (size_t i = 0; i < sizeof each / sizeof *each; i++) {
        STARTUPINFOEXW startup;
        DWORD64 policy[2] = {each[i].one, each[i].two};
        SIZE_T size = 0;
        DWORD error;
        memset(&startup, 0, sizeof startup);
        startup.StartupInfo.cb = sizeof startup;
        InitializeProcThreadAttributeList(NULL, 1, 0, &size);
        startup.lpAttributeList = malloc(size);
        InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &size);
        if (!UpdateProcThreadAttribute(startup.lpAttributeList, 0,
                                       PROC_THREAD_ATTRIBUTE_MITIGATION_POLICY, policy,
                                       sizeof policy, NULL, NULL)) {
            printf("%s: attribute error %lu\n", each[i].name, GetLastError());
            continue;
        }
        wchar_t arguments[60];
        swprintf(arguments, 60, L"touch policy-%d.txt 42", (int)i);
        HANDLE process = start(arguments, EXTENDED_STARTUPINFO_PRESENT, &startup, &error);
        printf("%2d ", (int)i);
        wait_for(each[i].name, process, error);
        fflush(stdout);
    }
    return 0;
}

/* ---- NtCreateUserProcess with few rights to the thread ---- */

typedef struct ps_attribute {
    ULONG_PTR attribute;
    SIZE_T size;
    ULONG_PTR value;
    SIZE_T *returned;
} ps_attribute;

static int native(DWORD process_access, DWORD thread_access) {
    typedef NTSTATUS(NTAPI * make_function)(void **, UNICODE_STRING *, UNICODE_STRING *,
                                            UNICODE_STRING *, UNICODE_STRING *, void *,
                                            UNICODE_STRING *, UNICODE_STRING *, UNICODE_STRING *,
                                            UNICODE_STRING *, ULONG);
    typedef NTSTATUS(NTAPI * create_function)(HANDLE *, HANDLE *, ACCESS_MASK, ACCESS_MASK, void *,
                                              void *, ULONG, ULONG, void *, void *, void *);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    make_function make =
        (make_function)(void *)GetProcAddress(ntdll, "RtlCreateProcessParametersEx");
    create_function create = (create_function)(void *)GetProcAddress(ntdll, "NtCreateUserProcess");
    wchar_t path[1000], line[1000];
    UNICODE_STRING name, command;
    void *parameters;
    HANDLE process = NULL, thread = NULL;
    struct {
        SIZE_T size;
        ps_attribute one;
    } attributes;
    struct {
        SIZE_T size;
        BYTE rest[0x58 - sizeof(SIZE_T)];
    } info;
    swprintf(path, 1000, L"\\??\\%ls", self);
    swprintf(line, 1000, L"\"%ls\" touch native.txt 42", self);
    RtlInitUnicodeString(&name, path);
    RtlInitUnicodeString(&command, line);
    if (make(&parameters, &name, NULL, NULL, &command, NULL, NULL, NULL, NULL, NULL, 1) < 0) return 1;
    memset(&info, 0, sizeof info);
    info.size = sizeof info;
    attributes.size = sizeof attributes;
    attributes.one.attribute = 0x20005;
    attributes.one.size = name.Length;
    attributes.one.value = (ULONG_PTR)name.Buffer;
    attributes.one.returned = NULL;
    NTSTATUS status = create(&process, &thread, process_access, thread_access, NULL, NULL, 0, 0,
                             parameters, &info, &attributes);
    printf("status %08lx\n", (unsigned long)status);
    if (status < 0) return 1;
    DWORD waited = WaitForSingleObject(process, 8000);
    printf("child %s\n", waited == WAIT_OBJECT_0 ? "ended" : "HANGS");
    if (waited != WAIT_OBJECT_0) {
        DWORD pid = GetProcessId(process);
        HANDLE all = pid ? OpenProcess(PROCESS_TERMINATE, FALSE, pid) : NULL;
        if (all) TerminateProcess(all, 1);
    }
    return 0;
}

/* ---- Errors ---- */

typedef LONG(NTAPI *last_status_function)(void);
static last_status_function last_status;

#define TRY(call)                                                                                  \
    do {                                                                                           \
        SetLastError(1234);                                                                        \
        long long r = (long long)(call);                                                           \
        DWORD e = GetLastError();                                                                  \
        long s = last_status();                                                                    \
        printf("%s: %s error %lu status %08lx\n", #call, r && r != -1 ? "yes" : "no", e,           \
               (unsigned long)s);                                                                  \
    } while (0)

static BOOL begin(const wchar_t *program, wchar_t *line, DWORD flags) {
    STARTUPINFOW startup = {sizeof startup};
    PROCESS_INFORMATION info;
    if (!CreateProcessW(program, line, NULL, NULL, FALSE, flags, NULL, NULL, &startup, &info)) {
        return FALSE;
    }
    DWORD error = GetLastError();
    WaitForSingleObject(info.hProcess, 10000);
    CloseHandle(info.hProcess);
    CloseHandle(info.hThread);
    SetLastError(error);
    return TRUE;
}

static HANDLE open_file(const wchar_t *name, DWORD access, DWORD how) {
    HANDLE h = CreateFileW(name, access, 7, NULL, how, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    DWORD error = GetLastError();
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    SetLastError(error);
    return h == INVALID_HANDLE_VALUE ? NULL : (HANDLE)1;
}

static int errors(void) {
    WIN32_FIND_DATAW found;
    wchar_t line[2000];
    last_status = (last_status_function)(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"),
                                                               "RtlGetLastNtStatus");
    DeleteFileW(L"e-new.txt");
    TRY(open_file(L"e-new.txt", GENERIC_WRITE, CREATE_NEW));
    TRY(open_file(L"e-new.txt", GENERIC_WRITE, CREATE_NEW));
    TRY(open_file(L"e-new.txt", GENERIC_WRITE, CREATE_ALWAYS));
    TRY(open_file(L"e-new.txt", GENERIC_READ, OPEN_ALWAYS));
    TRY(open_file(L"e-new.txt", GENERIC_READ, OPEN_EXISTING));
    TRY(open_file(L"e-gone.txt", GENERIC_READ, OPEN_EXISTING));
    TRY(open_file(L"no\\e-gone.txt", GENERIC_READ, OPEN_EXISTING));
    TRY(open_file(L"C:\\Windows\\System32\\config\\SAM", GENERIC_READ, OPEN_EXISTING));
    TRY(open_file(L"bad|name", GENERIC_READ, OPEN_EXISTING));
    TRY(open_file(L"", GENERIC_READ, OPEN_EXISTING));
    TRY(open_file(L"NUL", GENERIC_READ, OPEN_EXISTING));
    TRY(open_file(L"\\\\.\\pipe\\no-such-pipe", GENERIC_READ, OPEN_EXISTING));
    TRY(open_file(L"Q:\\x", GENERIC_READ, OPEN_EXISTING));
    TRY(open_file(L"\\\\localhost\\no-share\\x", GENERIC_READ, OPEN_EXISTING));
    TRY(GetFileAttributesW(L"e-new.txt"));
    TRY(GetFileAttributesW(L"e-gone.txt") != INVALID_FILE_ATTRIBUTES);
    TRY(FindFirstFileW(L"e-gone*", &found));
    TRY(FindFirstFileW(L"e-new*", &found));
    TRY(CreateDirectoryW(L"e-dir", NULL));
    TRY(CreateDirectoryW(L"e-dir", NULL));
    TRY(open_file(L"e-dir\\x", GENERIC_WRITE, CREATE_NEW));
    TRY(RemoveDirectoryW(L"e-dir"));
    TRY(DeleteFileW(L"e-dir"));
    TRY(DeleteFileW(L"e-gone.txt"));
    TRY(DeleteFileW(L"e-dir\\x"));
    TRY(RemoveDirectoryW(L"e-dir"));
    TRY(MoveFileW(L"e-new.txt", L"e-moved.txt"));
    TRY(MoveFileW(L"e-gone.txt", L"e-moved.txt"));
    TRY(MoveFileExW(L"e-moved.txt", L"C:\\Windows\\System32\\ntdll.dll", MOVEFILE_REPLACE_EXISTING));
    TRY(CopyFileW(L"e-moved.txt", L"e-copy.txt", TRUE));
    TRY(CopyFileW(L"e-moved.txt", L"e-copy.txt", TRUE));
    TRY(ReplaceFileW(L"e-moved.txt", L"e-copy.txt", NULL, 0, NULL, NULL));
    TRY(SetFileAttributesW(L"e-moved.txt", FILE_ATTRIBUTE_READONLY));
    TRY(DeleteFileW(L"e-moved.txt"));
    TRY(SetFileAttributesW(L"e-moved.txt", FILE_ATTRIBUTE_NORMAL));
    TRY(DeleteFileW(L"e-moved.txt"));
    TRY(LoadLibraryW(L"no-such.dll"));
    TRY(LoadLibraryW(L"garbage.dll"));
    TRY(LoadLibraryW(L"winmm.dll") != NULL);
    TRY(LoadLibraryW(L"shell32.dll") != NULL);
    TRY(LoadLibraryW(L"advapi32.dll") != NULL);
    TRY(begin(L"no-such.exe", NULL, 0));
    TRY(begin(L"garbage.dll", NULL, 0));
    TRY(begin(L"C:\\Windows", NULL, 0));
    swprintf(line, 2000, L"\"%ls\" exit 3", self);
    TRY(begin(self, line, 0));
    TRY(begin(self, line, 0xffffffff));
    TRY(SetCurrentDirectoryW(L"no-such"));
    TRY(OpenProcess(PROCESS_ALL_ACCESS, FALSE, 4));
    return 0;
}

/* ---- Handles ---- */

static int handles(void) {
    typedef NTSTATUS(NTAPI * query_function)(HANDLE, int, void *, ULONG, ULONG *);
    query_function query =
        (query_function)(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryObject");
    static struct {
        wchar_t name[60];
        int count, inheritable;
    } types[60];
    int n = 0;
    for (ULONG_PTR h = 4; h < 0x2000; h += 4) {
        BYTE space[2000];
        DWORD flags = 0;
        if (!GetHandleInformation((HANDLE)h, &flags)) continue;
        if (query((HANDLE)h, 2, space, sizeof space, NULL) < 0) continue;
        UNICODE_STRING *name = (UNICODE_STRING *)(void *)space;
        int i = 0;
        while (i < n && wcsncmp(types[i].name, name->Buffer, name->Length / 2) != 0) i++;
        if (i == n) {
            memcpy(types[n].name, name->Buffer, name->Length);
            n++;
        }
        types[i].count++;
        types[i].inheritable += (flags & HANDLE_FLAG_INHERIT) != 0;
    }
    for (int i = 0; i < n; i++) {
        printf("%ls %d, inheritable %d\n", types[i].name, types[i].count, types[i].inheritable);
    }
    return 0;
}

static int leak(void) {
    DWORD before, after;
    WIN32_FIND_DATAW found;
    for (int round = 0; round < 2; round++) {
        GetProcessHandleCount(GetCurrentProcess(), &before);
        for (int i = 0; i < 100; i++) {
            DWORD error;
            touch(L"leak.txt");
            DeleteFileW(L"leak.txt");
            HANDLE h = FindFirstFileW(L"*", &found);
            if (h != INVALID_HANDLE_VALUE) FindClose(h);
            if (i % 10 == 0) wait_for("child", start(L"exit 0", 0, NULL, &error), 0);
        }
        GetProcessHandleCount(GetCurrentProcess(), &after);
    }
    printf("grew by %ld\n", (long)after - (long)before);
    return 0;
}

/* ---- Exceptions ---- */

static volatile LONG raised;
static LONG CALLBACK count_exception(EXCEPTION_POINTERS *p) {
    InterlockedIncrement(&raised);
    (void)p;
    return EXCEPTION_CONTINUE_SEARCH;
}

static int exceptions(void) {
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    typedef NTSTATUS(NTAPI * open_function)(HANDLE *, ACCESS_MASK, OBJECT_ATTRIBUTES *,
                                            IO_STATUS_BLOCK *, ULONG, ULONG);
    typedef NTSTATUS(NTAPI * set_function)(HANDLE, IO_STATUS_BLOCK *, void *, ULONG, int);
    open_function open = (open_function)(void *)GetProcAddress(ntdll, "NtOpenFile");
    set_function set = (set_function)(void *)GetProcAddress(ntdll, "NtSetInformationFile");
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING name;
    IO_STATUS_BLOCK io;
    HANDLE h;
    DWORD error;
    AddVectoredExceptionHandler(1, count_exception);
    touch(L"x.txt");
    LoadLibraryW(L"shell32.dll");
    LoadLibraryW(L"advapi32.dll");
    CloseHandle(start(L"exit 0", 0, NULL, &error));
    printf("ordinary %ld\n", raised);
    InitializeObjectAttributes(&attributes, NULL, 0, NULL, NULL);
    printf("%08lx\n", (unsigned long)open(&h, GENERIC_READ, &attributes, &io, 7, 0));
    printf("%08lx\n", (unsigned long)open(&h, GENERIC_READ, NULL, &io, 7, 0));
    name.Length = name.MaximumLength = 100;
    name.Buffer = (wchar_t *)0x10000;
    InitializeObjectAttributes(&attributes, &name, 0, NULL, NULL);
    printf("%08lx\n", (unsigned long)open(&h, GENERIC_READ, &attributes, &io, 7, 0));
    h = CreateFileW(L"x.txt", GENERIC_WRITE | DELETE, 7, NULL, OPEN_EXISTING, 0, NULL);
    printf("%08lx\n", (unsigned long)set(h, &io, (void *)0x10000, 40, 4));
    printf("%08lx\n", (unsigned long)set(h, &io, (void *)0x10000, 40, 10));
    printf("with bad pointers %ld\n", raised);
    /* A read-only command line: the program catches this itself. */
    __try {
        STARTUPINFOW startup = {sizeof startup};
        PROCESS_INFORMATION info;
        static const wchar_t constant[] = L"cmd.exe /c exit 0";
        DWORD old;
        wchar_t *page = VirtualAlloc(NULL, 4096, MEM_COMMIT, PAGE_READWRITE);
        wcscpy(page, constant);
        VirtualProtect(page, 4096, PAGE_READONLY, &old);
        BOOL ok = CreateProcessW(NULL, page, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &info);
        printf("read-only line %d\n", ok);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        printf("read-only line raises %08lx\n", GetExceptionCode());
    }
    wait_for("afterwards", start(L"exit 5", 0, NULL, &error), 0);
    return 0;
}

/* ---- A handle to a directory that another thread waits on ---- */

static HANDLE watched;
static unsigned __stdcall watch(void *unused) {
    static DWORD buffer[1000];
    DWORD n;
    (void)unused;
    ReadDirectoryChangesW(watched, buffer, sizeof buffer, FALSE, FILE_NOTIFY_CHANGE_FILE_NAME, &n,
                          NULL, NULL);
    return 0;
}
static unsigned __stdcall open_relative(void *unused) {
    typedef NTSTATUS(NTAPI * open_function)(HANDLE *, ACCESS_MASK, OBJECT_ATTRIBUTES *,
                                            IO_STATUS_BLOCK *, ULONG, ULONG);
    open_function open =
        (open_function)(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtOpenFile");
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING name;
    IO_STATUS_BLOCK io;
    HANDLE h;
    (void)unused;
    RtlInitUnicodeString(&name, L"x.txt");
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, watched, NULL);
    return (unsigned)open(&h, FILE_READ_ATTRIBUTES | SYNCHRONIZE, &attributes, &io, 7, 0x20);
}
static int watching(void) {
    DWORD code = 0;
    touch(L"x.txt");
    watched = CreateFileW(L".", FILE_LIST_DIRECTORY, 7, NULL, OPEN_EXISTING,
                          FILE_FLAG_BACKUP_SEMANTICS, NULL);
    _beginthreadex(NULL, 0, watch, NULL, 0, NULL);
    Sleep(300);
    HANDLE t = (HANDLE)_beginthreadex(NULL, 0, open_relative, NULL, 0, NULL);
    DWORD waited = WaitForSingleObject(t, 4000);
    GetExitCodeThread(t, &code);
    printf("%s %lx\n", waited == WAIT_OBJECT_0 ? "opened" : "HANGS", code);
    fflush(stdout);
    touch(L"unblock.txt");
    WaitForSingleObject(t, 4000);
    return 0;
}

/* ---- Jobs ---- */

static int jobs(void) {
    DWORD error;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {0};
    HANDLE job = CreateJobObjectW(NULL, NULL), other = CreateJobObjectW(NULL, NULL);
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    printf("set %d\n", SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits,
                                               sizeof limits));
    HANDLE child = start(L"sleep 20000", CREATE_SUSPENDED, NULL, &error);
    printf("assign %d\n", AssignProcessToJobObject(job, child));
    CloseHandle(job);
    printf("killed %d\n", WaitForSingleObject(child, 5000) == WAIT_OBJECT_0);

    child = start(L"sleep 300", CREATE_BREAKAWAY_FROM_JOB, NULL, &error);
    if (!child) printf("breakaway error %lu\n", error);
    else printf("breakaway, assign %d\n", AssignProcessToJobObject(other, child));

    STARTUPINFOEXW startup;
    SIZE_T size = 0;
    memset(&startup, 0, sizeof startup);
    startup.StartupInfo.cb = sizeof startup;
    InitializeProcThreadAttributeList(NULL, 1, 0, &size);
    startup.lpAttributeList = malloc(size);
    InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &size);
    UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &other,
                              sizeof other, NULL, NULL);
    wait_for("job list", start(L"exit 6", EXTENDED_STARTUPINFO_PRESENT, &startup, &error), 0);
    wait_for("job list, breakaway",
             start(L"exit 7", EXTENDED_STARTUPINFO_PRESENT | CREATE_BREAKAWAY_FROM_JOB, &startup,
                   &error),
             error);
    HANDLE own = CreateJobObjectW(NULL, NULL);
    printf("assign itself %d\n", AssignProcessToJobObject(own, GetCurrentProcess()));
    wait_for("child in it", start(L"exit 8", 0, NULL, &error), 0);
    return 0;
}

/* ---- Debugging a child ---- */

static int debug(void) {
    DEBUG_EVENT event;
    DWORD error, code = 0;
    int libraries = 0, exceptions_seen = 0;
    HANDLE child = start(L"touch debugged.txt 42", DEBUG_ONLY_THIS_PROCESS, NULL, &error);
    if (!child) return 1;
    for (;;) {
        if (!WaitForDebugEvent(&event, 10000)) {
            printf("HANGS\n");
            return 1;
        }
        DWORD how = DBG_CONTINUE;
        if (event.dwDebugEventCode == LOAD_DLL_DEBUG_EVENT) libraries++;
        if (event.dwDebugEventCode == EXCEPTION_DEBUG_EVENT) {
            exceptions_seen++;
            if (event.u.Exception.ExceptionRecord.ExceptionCode != EXCEPTION_BREAKPOINT) {
                how = DBG_EXCEPTION_NOT_HANDLED;
            }
        }
        ContinueDebugEvent(event.dwProcessId, event.dwThreadId, how);
        if (event.dwDebugEventCode == EXIT_PROCESS_DEBUG_EVENT) break;
    }
    GetExitCodeProcess(child, &code);
    printf("debugged: exit %lu, exceptions %d\n", code, exceptions_seen);
    fprintf(stderr, "libraries %d\n", libraries);
    return 0;
}

/* ---- Threads that are busy when the process ends ---- */

static unsigned __stdcall busy(void *n) {
    wchar_t name[60];
    for (int i = 0;; i++) {
        DWORD error;
        swprintf(name, 60, L"busy-%d-%d-%d.txt", (int)GetCurrentProcessId(), (int)(INT_PTR)n, i % 5);
        touch(name);
        DeleteFileW(name);
        if ((INT_PTR)n % 4 == 0) {
            HANDLE t = CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)(void *)Sleep, NULL, 0, NULL);
            if (t) CloseHandle(t);
        }
        if ((INT_PTR)n == 1) FreeLibrary(LoadLibraryW(i % 2 ? L"shell32.dll" : L"rpcrt4.dll"));
        if ((INT_PTR)n == 2 && i % 3 == 0) {
            HANDLE p = start(L"exit 0", 0, NULL, &error);
            if (p) CloseHandle(p);
        }
    }
}
static int churn(int ms) {
    for (INT_PTR i = 0; i < 12; i++) _beginthreadex(NULL, 0, busy, (void *)i, 0, NULL);
    Sleep(ms);
    ExitProcess(7);
}

/* ---- How much stack is needed ---- */

static int what;
static __declspec(noinline) int deep(int kib) {
    volatile char space[1024];
    space[0] = (char)kib;
    space[1023] = 1;
    if (kib > 0) return deep(kib - 1) + space[0] * 0;
    DWORD error;
    if (what == 0) return touch(L"stack.txt") == 0;
    HANDLE p = start(L"exit 0", 0, NULL, &error);
    if (!p) return 0;
    WaitForSingleObject(p, 10000);
    CloseHandle(p);
    return 1;
}
static DWORD WINAPI try_depth(void *kib) {
    __try {
        return (DWORD)deep((int)(INT_PTR)kib);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}
static int stack(void) {
    for (what = 0; what < 2; what++) {
        int best = -1;
        for (int kib = 0; kib < 250; kib += 2) {
            DWORD ok = 0;
            HANDLE t = CreateThread(NULL, 256 * 1024, try_depth, (void *)(INT_PTR)kib,
                                    STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
            WaitForSingleObject(t, 20000);
            GetExitCodeThread(t, &ok);
            CloseHandle(t);
            if (!ok) break;
            best = kib;
        }
        printf("%s works with %d KiB of 256 used\n", what ? "CreateProcess" : "CreateFile", best);
    }
    return 0;
}

/* ---- Loading ---- */

static int load(int argc, wchar_t **argv) {
    for (int i = 2; i + 1 < argc; i += 2) {
        DWORD flags = wcstoul(argv[i + 1], NULL, 16);
        HMODULE m = LoadLibraryExW(argv[i], NULL, flags);
        DWORD error = GetLastError();
        show(argv[i]);
        printf(" %lx: %s %lu\n", flags, m ? "loaded" : "failed", m ? 0 : error);
    }
    return 0;
}

/* ---- Address space of a program that uses many files ---- */

static unsigned long long largest(void) {
    unsigned long long sum = 0;
    MEMORY_BASIC_INFORMATION info;
    char *at = NULL;
    while (VirtualQuery(at, &info, sizeof info)) {
        if (info.State == MEM_FREE) sum += info.RegionSize;
        if ((char *)info.BaseAddress + info.RegionSize <= at) break;
        at = (char *)info.BaseAddress + info.RegionSize;
    }
    return sum >> 20;
}
static int space(int n) {
    wchar_t name[250];
    unsigned long long before = largest();
    wmemset(name, L'a', 230);
    name[230] = 0;
    for (int i = 0; i < n; i++) GetFileAttributesW(name);
    printf("free MiB before %llu, after %llu\n", before, largest());
    return 0;
}

static int envhash(void) {
    unsigned long long h = 1469598103934665603ull;
    size_t n = 0;
    wchar_t *all = GetEnvironmentStringsW();
    for (wchar_t *p = all; p[0] || p[1]; p++, n++) h = (h ^ *p) * 1099511628211ull;
    printf("%zu %016llx\n", n, h);
    return 0;
}

/* ---- A library that is loaded, freed and loaded again ---- */

static int reload(int times) {
    HMODULE advapi = NULL;
    for (int i = 0; i < times; i++) {
        if (advapi) {
            FreeLibrary(advapi);
            printf("sechost %s\n", GetModuleHandleW(L"sechost.dll") ? "stays" : "gone");
        }
        advapi = LoadLibraryW(L"advapi32.dll");
        if (!advapi) return 1;
    }
    typedef void *(WINAPI * manager_function)(const wchar_t *, const wchar_t *, DWORD);
    typedef void *(WINAPI * service_function)(void *, const wchar_t *, DWORD);
    typedef BOOL(WINAPI * start_function)(void *, DWORD, const wchar_t **);
    manager_function manager = (manager_function)(void *)GetProcAddress(advapi, "OpenSCManagerW");
    service_function service = (service_function)(void *)GetProcAddress(advapi, "OpenServiceW");
    start_function run = (start_function)(void *)GetProcAddress(advapi, "StartServiceW");
    void *m = manager(NULL, NULL, 1);
    void *s = m ? service(m, L"seclogon", 0x10) : NULL;
    printf("started %d\n", s ? run(s, 0, NULL) : -1);
    return 0;
}

/* Does this process have a console? To a file, because there may be nothing to print to. */
static int console(void) {
    FILE *f = fopen("console.txt", "w");
    DWORD ids[10];
    if (!f) return 1;
    fprintf(f, "%s\n", GetConsoleProcessList(ids, 10) ? "has a console" : "has none");
    fclose(f);
    return 5;
}

int wmain(int argc, wchar_t **argv) {
    const wchar_t *a = argc > 1 ? argv[1] : L"";
    GetModuleFileNameW(NULL, self, MAX_PATH * 4);
    setvbuf(stdout, NULL, _IONBF, 0);
    if (!wcscmp(a, L"raw")) return raw(argc, argv);
    if (!wcscmp(a, L"argv")) return argv_to_file(argc, argv);
    if (!wcscmp(a, L"touch")) return touch(argv[2]) ? 1 : argc > 3 ? _wtoi(argv[3]) : 0;
    if (!wcscmp(a, L"exit")) return _wtoi(argv[2]);
    if (!wcscmp(a, L"sleep")) return Sleep(_wtoi(argv[2])), 0;
    if (!wcscmp(a, L"policies")) return policies();
    if (!wcscmp(a, L"native")) return native(wcstoul(argv[2], NULL, 16), wcstoul(argv[3], NULL, 16));
    if (!wcscmp(a, L"errors")) return errors();
    if (!wcscmp(a, L"handles")) return handles();
    if (!wcscmp(a, L"leak")) return leak();
    if (!wcscmp(a, L"exceptions")) return exceptions();
    if (!wcscmp(a, L"watching")) return watching();
    if (!wcscmp(a, L"jobs")) return jobs();
    if (!wcscmp(a, L"debug")) return debug();
    if (!wcscmp(a, L"churn")) return churn(_wtoi(argv[2]));
    if (!wcscmp(a, L"stack")) return stack();
    if (!wcscmp(a, L"load")) return load(argc, argv);
    if (!wcscmp(a, L"space")) return space(_wtoi(argv[2]));
    if (!wcscmp(a, L"reload")) return reload(_wtoi(argv[2]));
    if (!wcscmp(a, L"console")) return console();
    if (!wcscmp(a, L"one-by-one")) {
        DWORD error;
        for (;;) wait_for("child", start(L"exit 0", 0, NULL, &error), 0);
    }
    if (!wcscmp(a, L"envhash")) return envhash();
    if (!wcscmp(a, L"move")) return printf("%d %lu\n", MoveFileExW(argv[2], argv[3], 3), GetLastError()), 0;
    if (!wcscmp(a, L"delete")) return printf("%d\n", DeleteFileW(argv[2])), 0;
    fprintf(stderr, "what?\n");
    return 2;
}
