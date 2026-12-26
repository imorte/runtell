/*
 * A program with known behaviour. The first argument says what to do; everything
 * happens in the current directory. It prints what it sees, so that its output with
 * and without Runtell can be compared.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <io.h>
#include <objbase.h>
#include <process.h>
#include <shellapi.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <winternl.h>

/* Prints the result of a call and the last error, which must not depend on Runtell. */
#define SHOW(call)                                                                                 \
    do {                                                                                           \
        SetLastError(4242);                                                                        \
        long long result_ = (long long)(call);                                                     \
        DWORD error_ = GetLastError();                                                             \
        printf("%s: %s, error %lu\n", #call, result_ ? "yes" : "no", error_);                      \
    } while (0)

static BOOL close_file(HANDLE h) {
    return h != INVALID_HANDLE_VALUE && CloseHandle(h);
}

static HANDLE open_file(const wchar_t *name, DWORD access, DWORD disposition, DWORD flags) {
    return CreateFileW(name, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                       disposition, flags, NULL);
}

static BOOL create(const wchar_t *name, const char *text) {
    DWORD n;
    HANDLE h = open_file(name, GENERIC_WRITE, CREATE_ALWAYS, 0);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    BOOL ok = WriteFile(h, text, (DWORD)strlen(text), &n, NULL);
    CloseHandle(h);
    return ok;
}

static BOOL list(const wchar_t *pattern) {
    WIN32_FIND_DATAW found;
    int n = 0;
    HANDLE h = FindFirstFileW(pattern, &found);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    do n++;
    while (FindNextFileW(h, &found));
    DWORD error = GetLastError();
    FindClose(h);
    printf("%d entries, ", n);
    SetLastError(error);
    return TRUE;
}

/* ---- files ---- */

static int files(void) {
    WIN32_FILE_ATTRIBUTE_DATA data;
    SHOW(create(L"write.txt", "text"));
    SHOW(close_file(open_file(L"read.txt", GENERIC_READ, OPEN_EXISTING, 0)));
    SHOW(close_file(open_file(L"read-missing.txt", GENERIC_READ, OPEN_EXISTING, 0)));
    SHOW(close_file(open_file(L"no-dir\\read.txt", GENERIC_READ, OPEN_EXISTING, 0)));
    SHOW(close_file(open_file(L"both.txt", GENERIC_READ | GENERIC_WRITE, OPEN_EXISTING, 0)));
    SHOW(close_file(open_file(L"append.txt", FILE_APPEND_DATA, OPEN_ALWAYS, 0)));
    SHOW(close_file(open_file(L"both.txt", GENERIC_WRITE, CREATE_NEW, 0)));
    SHOW(GetFileAttributesW(L"stat.txt") != INVALID_FILE_ATTRIBUTES);
    SHOW(GetFileAttributesW(L"stat-missing.txt") != INVALID_FILE_ATTRIBUTES);
    SHOW(GetFileAttributesExW(L"stat-ex.txt", GetFileExInfoStandard, &data));
    SHOW(close_file(open_file(L"stat-open.txt", FILE_READ_ATTRIBUTES, OPEN_EXISTING, 0)));
    SHOW(list(L"list\\*"));
    SHOW(list(L"list-missing\\*"));
    SHOW(list(L"list\\one.txt"));
    SHOW(CreateDirectoryW(L"made", NULL));
    SHOW(CreateDirectoryW(L"made", NULL));
    SHOW(MoveFileW(L"made", L"moved"));
    SHOW(RemoveDirectoryW(L"moved"));
    SHOW(DeleteFileW(L"delete.txt"));
    SHOW(DeleteFileW(L"delete-missing.txt"));
    SHOW(MoveFileExW(L"rename.txt", L"renamed.txt", MOVEFILE_REPLACE_EXISTING));
    SHOW(CopyFileW(L"copy.txt", L"copied.txt", FALSE));
    SHOW(CreateHardLinkW(L"link.txt", L"copy.txt", NULL));
    SHOW(SetFileAttributesW(L"locked.txt", FILE_ATTRIBUTE_READONLY));
    SHOW(close_file(open_file(L"locked.txt", GENERIC_WRITE, OPEN_EXISTING, 0)));
    SHOW(close_file(open_file(L"temporary.txt", GENERIC_WRITE, CREATE_ALWAYS,
                              FILE_FLAG_DELETE_ON_CLOSE)));
    FILE *f = fopen("read-c.txt", "r");
    SHOW(f != NULL);
    if (f) fclose(f);
    /* Not files. */
    SHOW(close_file(open_file(L"NUL", GENERIC_READ | GENERIC_WRITE, OPEN_EXISTING, 0)));
    HANDLE pipe = CreateNamedPipeW(L"\\\\.\\pipe\\runtell-probe", PIPE_ACCESS_DUPLEX, 0, 1, 64, 64,
                                   0, NULL);
    SHOW(pipe != INVALID_HANDLE_VALUE);
    SHOW(close_file(open_file(L"\\\\.\\pipe\\runtell-probe", GENERIC_READ, OPEN_EXISTING, 0)));
    CloseHandle(pipe);
    return 0;
}

/* ---- libraries ---- */

static int libraries(void) {
    SHOW(LoadLibraryW(L"version.dll"));
    SHOW(LoadLibraryW(L"no-such-library.dll"));
    SHOW(LoadLibraryExW(L"winmm.dll", NULL, LOAD_LIBRARY_AS_DATAFILE));
    return 0;
}

/* ---- names ---- */

/* A file name that is not valid UTF-16, one in several scripts, and a long path. */
static int names(void) {
    static const wchar_t *const each[] = {
        L"\u0444\u0430\u0439\u043b \u00fc \u65e5\u672c \xd83d\xde00.txt",
        L"half \xd83d.txt",
    };
    wchar_t path[2000];
    for (int i = 0; i < 2; i++) SHOW(create(each[i], "x"));
    DWORD n = GetCurrentDirectoryW(1000, path + 4);
    memcpy(path, L"\\\\?\\", 4 * sizeof *path);
    for (int i = 0; i < 6; i++) {
        wcscat(path, L"\\");
        for (int k = 0; k < 10; k++) wcscat(path, L"0123456789");
        SHOW(CreateDirectoryW(path, NULL));
    }
    wcscat(path, L"\\deep.txt");
    SHOW(create(path, "x"));
    printf("%d\n", n > 0 && wcslen(path) > 600);
    return 0;
}

/* Opening relative to the handle of a directory, as Cygwin and .NET do. */
static int relative(void) {
    typedef NTSTATUS(NTAPI * open_function)(HANDLE *, ACCESS_MASK, OBJECT_ATTRIBUTES *,
                                            IO_STATUS_BLOCK *, ULONG, ULONG);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    open_function open = ntdll ? (open_function)(void *)GetProcAddress(ntdll, "NtOpenFile") : NULL;
    HANDLE directory = open_file(L"list", FILE_TRAVERSE | SYNCHRONIZE, OPEN_EXISTING,
                                 FILE_FLAG_BACKUP_SEMANTICS);
    HANDLE file;
    OBJECT_ATTRIBUTES attributes;
    IO_STATUS_BLOCK io;
    UNICODE_STRING name;
    if (!open || directory == INVALID_HANDLE_VALUE) return 1;
    name.Buffer = (wchar_t *)L"one.txt";
    name.Length = name.MaximumLength = 7 * sizeof(wchar_t);
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, directory, NULL);
    NTSTATUS status = open(&file, GENERIC_READ | SYNCHRONIZE, &attributes, &io, FILE_SHARE_READ,
                           FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE);
    printf("%08lx\n", (unsigned long)status);
    name.Buffer = (wchar_t *)L"six.txt";
    printf("%08lx\n", (unsigned long)open(&file, GENERIC_READ | SYNCHRONIZE, &attributes, &io,
                                          FILE_SHARE_READ, FILE_SYNCHRONOUS_IO_NONALERT));
    return status >= 0 ? 0 : 1;
}

/* One thread waits for a change in a directory, another one uses the same handle. */
static HANDLE watched;

static unsigned __stdcall watch(void *unused) {
    static DWORD buffer[1000];
    DWORD n;
    (void)unused;
    ReadDirectoryChangesW(watched, buffer, sizeof buffer, FALSE, FILE_NOTIFY_CHANGE_FILE_NAME, &n,
                          NULL, NULL);
    return 0;
}

static unsigned __stdcall open_in_watched(void *result) {
    typedef NTSTATUS(NTAPI * open_function)(HANDLE *, ACCESS_MASK, OBJECT_ATTRIBUTES *,
                                            IO_STATUS_BLOCK *, ULONG, ULONG);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    open_function open = ntdll ? (open_function)(void *)GetProcAddress(ntdll, "NtOpenFile") : NULL;
    static const wchar_t *const names[] = {L"one.txt", L"six.txt"};
    NTSTATUS *status = result;
    for (int i = 0; open && i < 2; i++) {
        OBJECT_ATTRIBUTES attributes;
        IO_STATUS_BLOCK io;
        UNICODE_STRING name;
        HANDLE file;
        RtlInitUnicodeString(&name, names[i]);
        InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, watched, NULL);
        status[i] = open(&file, GENERIC_READ | SYNCHRONIZE, &attributes, &io, FILE_SHARE_READ,
                         FILE_SYNCHRONOUS_IO_NONALERT);
    }
    return 0;
}

static int watching(void) {
    static NTSTATUS status[2];
    watched = open_file(L"list", FILE_LIST_DIRECTORY, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS);
    HANDLE waiting = (HANDLE)_beginthreadex(NULL, 0, watch, NULL, 0, NULL);
    Sleep(300); /* there is no way to see that it waits */
    HANDLE opening = (HANDLE)_beginthreadex(NULL, 0, open_in_watched, status, 0, NULL);
    DWORD opened = WaitForSingleObject(opening, 5000);
    printf("%s %08lx %08lx\n", opened == WAIT_OBJECT_0 ? "opened" : "hangs",
           (unsigned long)status[0], (unsigned long)status[1]);
    printf("%s\n", WaitForSingleObject(waiting, 0) == WAIT_TIMEOUT ? "still waiting" : "too early");
    create(L"list\\change.txt", "x");
    WaitForSingleObject(opening, 5000);
    return 0;
}

/* Whether something was there before is a part of the record. */
static int replace(void) {
    static const wchar_t *const old[] = {L"old-1.txt", L"old-2.txt", L"old-3.txt", L"old-4.txt",
                                         L"from-1.txt", L"from-2.txt", L"from-3.txt",
                                         L"case.txt"};
    for (int i = 0; i < 8; i++) create(old[i], "x");
    SHOW(create(L"new.txt", "text"));
    SHOW(create(L"old-1.txt", "text"));
    SHOW(close_file(open_file(L"old-2.txt", FILE_APPEND_DATA, OPEN_ALWAYS, 0)));
    SHOW(CopyFileW(L"old-1.txt", L"old-3.txt", FALSE));
    SHOW(MoveFileExW(L"from-1.txt", L"old-4.txt", MOVEFILE_REPLACE_EXISTING));
    SHOW(MoveFileExW(L"from-2.txt", L"new-2.txt", MOVEFILE_REPLACE_EXISTING));
    SHOW(MoveFileW(L"from-3.txt", L"new-3.txt"));
    SHOW(MoveFileExW(L"case.txt", L"CASE.txt", MOVEFILE_REPLACE_EXISTING));
    SHOW(CreateHardLinkW(L"new-4.txt", L"new.txt", NULL));
    return 0;
}

/* ---- processes ---- */

static int finish(BOOL ok, PROCESS_INFORMATION *info) {
    DWORD code = 0;
    if (!ok) {
        printf("cannot start: error %lu\n", GetLastError());
        return 1;
    }
    WaitForSingleObject(info->hProcess, INFINITE);
    GetExitCodeProcess(info->hProcess, &code);
    CloseHandle(info->hProcess);
    CloseHandle(info->hThread);
    printf("ended with %lu\n", code);
    return 0;
}

/* Everything after the name of the action is the command line of the child. */
static wchar_t *rest_of_line(int skip) {
    wchar_t *line = GetCommandLineW();
    for (int i = 0; i < skip; i++) {
        BOOL quoted = FALSE;
        for (; *line && (quoted || *line != L' '); line++) {
            if (*line == L'"') quoted = !quoted;
        }
        while (*line == L' ') line++;
    }
    return line;
}

static int spawn(void) {
    STARTUPINFOW startup = {sizeof startup};
    PROCESS_INFORMATION info;
    fflush(stdout);
    return finish(CreateProcessW(NULL, rest_of_line(2), NULL, NULL, TRUE, 0, NULL, NULL, &startup,
                                 &info),
                  &info);
}

/* The file is given apart from the command line. */
static int spawn_file(const wchar_t *file) {
    STARTUPINFOW startup = {sizeof startup};
    PROCESS_INFORMATION info;
    wchar_t line[] = L"anything a b";
    fflush(stdout);
    return finish(CreateProcessW(file, line, NULL, NULL, TRUE, 0, NULL, NULL, &startup, &info),
                  &info);
}

/* Each way of starting a program must be seen, exactly once. */
static int spawn_all(wchar_t *self) {
    STARTUPINFOW startup = {sizeof startup};
    STARTUPINFOA startup_a = {sizeof startup_a};
    PROCESS_INFORMATION info;
    HANDLE token = NULL;
    wchar_t line[1000];
    char self_a[500], line_a[1000];
    OpenProcessToken(GetCurrentProcess(), MAXIMUM_ALLOWED, &token);
    WideCharToMultiByte(CP_ACP, 0, self, -1, self_a, sizeof self_a, NULL, NULL);

    setvbuf(stdout, NULL, _IONBF, 0);
    swprintf(line, 1000, L"\"%ls\" exit 11", self);
    finish(CreateProcessW(self, line, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &info), &info);
    snprintf(line_a, sizeof line_a, "\"%s\" exit 12", self_a);
    finish(CreateProcessA(NULL, line_a, NULL, NULL, FALSE, 0, NULL, NULL, &startup_a, &info),
           &info);
    swprintf(line, 1000, L"\"%ls\" exit 13", self);
    finish(CreateProcessAsUserW(token, NULL, line, NULL, NULL, FALSE, 0, NULL, NULL, &startup,
                                &info),
           &info);
    swprintf(line, 1000, L"\"%ls\" exit 14", self);
    BOOL ok = CreateProcessW(NULL, line, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &startup,
                             &info);
    if (ok) printf("suspended %lu times\n", ResumeThread(info.hThread));
    finish(ok, &info);
    printf("_wspawnl %d\n", (int)_wspawnl(_P_WAIT, self, self, L"exit", L"15", NULL));
    swprintf(line, 1000, L"\"\"%ls\" exit 16\"", self);
    printf("_wsystem %d\n", _wsystem(line));

    SHELLEXECUTEINFOW execute = {sizeof execute};
    execute.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NO_CONSOLE | SEE_MASK_FLAG_NO_UI;
    execute.lpFile = self;
    execute.lpParameters = L"exit 17";
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ok = ShellExecuteExW(&execute);
    DWORD code = 0;
    if (ok) {
        WaitForSingleObject(execute.hProcess, INFINITE);
        GetExitCodeProcess(execute.hProcess, &code);
    }
    printf("ShellExecuteEx %d %lu\n", ok, code);
    return 0;
}

/* Needs administrator rights, so it is separate. */
static int spawn_token(wchar_t *self) {
    STARTUPINFOW startup = {sizeof startup};
    PROCESS_INFORMATION info;
    HANDLE token = NULL, copy = NULL;
    wchar_t line[1000];
    OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &token);
    DuplicateTokenEx(token, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, &copy);
    swprintf(line, 1000, L"\"%ls\" exit 18", self);
    return finish(CreateProcessWithTokenW(copy, 0, NULL, line, 0, NULL, NULL, &startup, &info),
                  &info);
}

/* A child with fewer rights than its parent, as in the sandbox of a browser. */
static int spawn_limited(wchar_t *self) {
    STARTUPINFOW startup = {sizeof startup};
    PROCESS_INFORMATION info;
    HANDLE token = NULL, limited = NULL;
    SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
    SID_AND_ATTRIBUTES administrators = {NULL, 0};
    wchar_t line[1000];
    OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &token);
    AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0,
                             0, 0, 0, &administrators.Sid);
    if (!CreateRestrictedToken(token, DISABLE_MAX_PRIVILEGE, 1, &administrators, 0, NULL, 0, NULL,
                               &limited)) {
        return 1;
    }
    swprintf(line, 1000, L"\"%ls\" exit 21", self);
    return finish(CreateProcessAsUserW(limited, NULL, line, NULL, NULL, FALSE, 0, NULL, NULL,
                                       &startup, &info),
                  &info);
}

/* What a program that goes around CreateProcess has to prepare. */
static void *make_parameters(UNICODE_STRING *name, wchar_t *line) {
    typedef NTSTATUS(NTAPI * make_function)(void **, UNICODE_STRING *, UNICODE_STRING *,
                                            UNICODE_STRING *, UNICODE_STRING *, void *,
                                            UNICODE_STRING *, UNICODE_STRING *, UNICODE_STRING *,
                                            UNICODE_STRING *, ULONG);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    make_function make =
        ntdll ? (make_function)(void *)GetProcAddress(ntdll, "RtlCreateProcessParametersEx") : NULL;
    UNICODE_STRING command;
    void *parameters;
    RtlInitUnicodeString(&command, line);
    if (!make ||
        make(&parameters, name, NULL, NULL, &command, NULL, NULL, NULL, NULL, NULL, 1) < 0) {
        return NULL;
    }
    return parameters;
}

/*
 * A child in which the last thing that Runtell writes into it is missing, as if this program
 * had been ended just then: the undo information of Detours, all but its headers.
 */
static int spawn_unfinished(wchar_t *self) {
    static const GUID undo = {
        0xbda26f34, 0xbc82, 0x4829, {0x9e, 0x64, 0x74, 0x2c, 0x04, 0xc8, 0x4f, 0xa0}};
    static BYTE data[1 << 16], zeros[1 << 16];
    const SIZE_T before = 2 * sizeof(DWORD); /* the length and a reserved field */
    STARTUPINFOW startup = {sizeof startup};
    PROCESS_INFORMATION info;
    MEMORY_BASIC_INFORMATION region;
    wchar_t line[1000];
    DWORD code = 0;
    swprintf(line, 1000, L"\"%ls\" exit 5", self);
    if (!CreateProcessW(NULL, line, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &startup,
                        &info)) {
        return 1;
    }
    for (BYTE *at = NULL; VirtualQueryEx(info.hProcess, at, &region, sizeof region);
         at = (BYTE *)region.BaseAddress + region.RegionSize) {
        const SIZE_T size = region.RegionSize;
        if (region.State != MEM_COMMIT || region.Type != MEM_PRIVATE || size > sizeof data ||
            !ReadProcessMemory(info.hProcess, region.BaseAddress, data, size, NULL)) {
            continue;
        }
        for (SIZE_T i = before; i + sizeof undo <= size; i++) {
            if (memcmp(data + i, &undo, sizeof undo) != 0) continue;
            WriteProcessMemory(info.hProcess, (BYTE *)region.BaseAddress + i - before, zeros,
                               size - i + before, NULL);
            printf("unfinished, ");
        }
    }
    ResumeThread(info.hThread);
    if (WaitForSingleObject(info.hProcess, 60000) != WAIT_OBJECT_0) {
        printf("never ends\n");
        TerminateProcess(info.hProcess, 1);
        return 1;
    }
    GetExitCodeProcess(info.hProcess, &code);
    printf("ended with %lu\n", code);
    return 0;
}

/*
 * The program asks only for the right to wait for the first thread. That must be enough to
 * let the process run, and it must not get more than that. Only works in a 64-bit program.
 */
static int spawn_waiting(wchar_t *self) {
    typedef NTSTATUS(NTAPI * create_function)(HANDLE *, HANDLE *, ACCESS_MASK, ACCESS_MASK, void *,
                                              void *, ULONG, ULONG, void *, void *, void *);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    create_function start =
        ntdll ? (create_function)(void *)GetProcAddress(ntdll, "NtCreateUserProcess") : NULL;
    wchar_t path[1000], line[1000];
    UNICODE_STRING name;
    HANDLE process = NULL, thread = NULL;
    PUBLIC_OBJECT_BASIC_INFORMATION rights = {0};
    struct {
        SIZE_T size;
        ULONG_PTR attribute;
        SIZE_T length;
        const wchar_t *value;
        SIZE_T *returned;
    } attributes = {sizeof attributes, 0x20005, 0, NULL, NULL}; /* the name of the program */
    struct {
        SIZE_T size;
        BYTE rest[0x50];
    } info = {sizeof info, {0}};
    swprintf(path, 1000, L"\\??\\%ls", self);
    swprintf(line, 1000, L"\"%ls\" create waiting.txt", self);
    RtlInitUnicodeString(&name, path);
    attributes.length = name.Length;
    attributes.value = path;
    void *parameters = make_parameters(&name, line);
    if (!start || !parameters) return 1;
    NTSTATUS status = start(&process, &thread, PROCESS_ALL_ACCESS, SYNCHRONIZE, NULL, NULL, 0, 0,
                            parameters, &info, &attributes);
    printf("%08lx\n", (unsigned long)status);
    if (status < 0) return 1;
    /* Nothing but a suspended thread takes that long, even on a busy machine. */
    bool ended = WaitForSingleObject(process, 60000) == WAIT_OBJECT_0;
    if (!ended) TerminateProcess(process, 1);
    NtQueryObject(thread, ObjectBasicInformation, &rights, sizeof rights, NULL);
    printf("%s, thread %d, rights %lx\n", ended ? "ended" : "hangs",
           WaitForSingleObject(thread, 1000) == WAIT_OBJECT_0, rights.GrantedAccess);
    return 0;
}

/* Goes around CreateProcess. */
static int spawn_native(wchar_t *self) {
    typedef struct information {
        ULONG size;
        HANDLE process;
        HANDLE thread;
        CLIENT_ID id;
        ULONG_PTR image[8];
    } information;
    typedef NTSTATUS(NTAPI * create_function)(UNICODE_STRING *, ULONG, void *, void *, void *,
                                              HANDLE, BOOLEAN, HANDLE, HANDLE, information *);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) return 1;
    create_function start = (create_function)(void *)GetProcAddress(ntdll, "RtlCreateUserProcess");
    wchar_t path[1000], line[1000];
    UNICODE_STRING name;
    information created = {0};
    DWORD code = 0;
    swprintf(path, 1000, L"\\??\\%ls", self);
    swprintf(line, 1000, L"\"%ls\" create native.txt", self);
    RtlInitUnicodeString(&name, path);
    void *parameters = make_parameters(&name, line);
    if (!start || !parameters) return 1;
    created.size = sizeof created;
    NTSTATUS status =
        start(&name, 0x40, parameters, NULL, NULL, NULL, FALSE, NULL, NULL, &created);
    printf("%08lx\n", (unsigned long)status);
    if (status < 0) return 1;
    ResumeThread(created.thread);
    WaitForSingleObject(created.process, INFINITE);
    GetExitCodeProcess(created.process, &code);
    printf("ended with %lx\n", code);
    return 0;
}

/* A child with rules about what may happen in it. */
static int spawn_with_policy(DWORD64 first, DWORD64 second, wchar_t *line) {
    STARTUPINFOEXW startup;
    PROCESS_INFORMATION info;
    DWORD64 policy[2] = {first, second};
    SIZE_T size = 0;
    memset(&startup, 0, sizeof startup);
    startup.StartupInfo.cb = sizeof startup;
    InitializeProcThreadAttributeList(NULL, 1, 0, &size);
    startup.lpAttributeList = malloc(size);
    if (!startup.lpAttributeList) return 1;
    InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &size);
    if (!UpdateProcThreadAttribute(startup.lpAttributeList, 0,
                                   PROC_THREAD_ATTRIBUTE_MITIGATION_POLICY, policy, sizeof policy,
                                   NULL, NULL)) {
        return 1;
    }
    return finish(CreateProcessW(NULL, line, NULL, NULL, FALSE, EXTENDED_STARTUPINFO_PRESENT, NULL,
                                 NULL, &startup.StartupInfo, &info),
                  &info);
}

/* It accepts only libraries signed by Microsoft, as the parts of browsers do. */
static int spawn_signed(void) {
    wchar_t line[] = L"C:\\Windows\\System32\\cmd.exe /c exit 19";
    return spawn_with_policy(
        PROCESS_CREATION_MITIGATION_POLICY_BLOCK_NON_MICROSOFT_BINARIES_ALWAYS_ON, 0, line);
}

/* Asks for administrator rights, as "Run as administrator" does. */
static int spawn_elevated(wchar_t *self) {
    SHELLEXECUTEINFOW execute = {sizeof execute};
    DWORD code = 0;
    execute.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NO_CONSOLE | SEE_MASK_FLAG_NO_UI;
    execute.lpVerb = L"runas";
    execute.lpFile = self;
    execute.lpParameters = L"exit 24";
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (!ShellExecuteExW(&execute)) {
        printf("cannot start: error %lu\n", GetLastError());
        return 1;
    }
    WaitForSingleObject(execute.hProcess, INFINITE);
    GetExitCodeProcess(execute.hProcess, &code);
    printf("ended with %lu\n", code);
    return 0;
}

/* Opens an app, which the shell cannot do itself. */
static int open_app(const wchar_t *how) {
    static const wchar_t app[] = L"ms-settings:";
    static const char app_a[] = "ms-settings:";
    SHELLEXECUTEINFOW wide = {sizeof wide};
    SHELLEXECUTEINFOA narrow = {sizeof narrow};
    BOOL ok = FALSE;
    wide.fMask = narrow.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    wide.nShow = narrow.nShow = SW_SHOWNORMAL;
    wide.lpFile = app;
    narrow.lpFile = app_a;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (wcscmp(how, L"ShellExecuteExW") == 0) ok = ShellExecuteExW(&wide);
    if (wcscmp(how, L"ShellExecuteExA") == 0) ok = ShellExecuteExA(&narrow);
    if (wcscmp(how, L"ShellExecuteW") == 0) {
        ok = (INT_PTR)ShellExecuteW(NULL, NULL, app, NULL, NULL, SW_SHOWNORMAL) > 32;
    }
    if (wcscmp(how, L"ShellExecuteA") == 0) {
        ok = (INT_PTR)ShellExecuteA(NULL, NULL, app_a, NULL, NULL, SW_SHOWNORMAL) > 32;
    }
    printf("%s\n", ok ? "opened" : "not possible");
    return 0;
}

/* Many short processes, one after the other. */
static int spawn_many(wchar_t *self, int count) {
    for (int i = 0; i < count; i++) {
        if (_wspawnl(_P_WAIT, self, self, L"exit", L"0", NULL) != 0) return 1;
    }
    return 0;
}

static wchar_t *spawner_child; /* the program that the threads start again and again */

static BOOL start_child(const wchar_t *arguments, DWORD flags) {
    STARTUPINFOW startup = {sizeof startup};
    PROCESS_INFORMATION info;
    wchar_t line[1000];
    swprintf(line, 1000, L"\"%ls\" %ls", spawner_child, arguments);
    if (!CreateProcessW(NULL, line, NULL, NULL, FALSE, flags, NULL, NULL, &startup, &info)) {
        return FALSE;
    }
    CloseHandle(info.hProcess);
    CloseHandle(info.hThread);
    return TRUE;
}

static unsigned __stdcall keep_starting(void *unused) {
    (void)unused;
    while (start_child(L"exit 0", 0)) {
    }
    return 0;
}

/*
 * Ends while its threads are starting programs. With `held` there is also one that it wants to
 * be suspended.
 */
static int spawner(int threads, int ms, const wchar_t *how, bool held) {
    if (held && !start_child(L"create held.txt", CREATE_SUSPENDED)) return 1;
    for (int i = 0; i < threads; i++) _beginthreadex(NULL, 0, keep_starting, NULL, 0, NULL);
    Sleep(ms);
    if (wcscmp(how, L"exit") == 0) ExitProcess(7);
    if (wcscmp(how, L"terminate") == 0) TerminateProcess(GetCurrentProcess(), 7);
    Sleep(10000);
    return 1;
}

/* Starts a program and kills it. */
static int kill_after(int ms) {
    STARTUPINFOW startup = {sizeof startup};
    PROCESS_INFORMATION info;
    if (!CreateProcessW(NULL, rest_of_line(3), NULL, NULL, FALSE, 0, NULL, NULL, &startup, &info)) {
        return 1;
    }
    Sleep(ms);
    TerminateProcess(info.hProcess, 9);
    return finish(TRUE, &info);
}

/*
 * The same, but its parent, which is Runtell, does not run in the meantime. So it hears that
 * the program has started when the program has already ended.
 */
static int spawner_overtakes(wchar_t *self, const wchar_t *threads, const wchar_t *ms) {
    typedef NTSTATUS(NTAPI * process_function)(HANDLE);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) return 1;
    process_function suspend = (process_function)(void *)GetProcAddress(ntdll, "NtSuspendProcess");
    process_function resume = (process_function)(void *)GetProcAddress(ntdll, "NtResumeProcess");
    ULONG_PTR about[6]; /* PROCESS_BASIC_INFORMATION; the last one is the parent */
    STARTUPINFOW startup = {sizeof startup};
    PROCESS_INFORMATION info;
    wchar_t line[1000];
    if (!suspend || !resume ||
        NtQueryInformationProcess(GetCurrentProcess(), ProcessBasicInformation, about,
                                  sizeof about, NULL) < 0) {
        return 1;
    }
    HANDLE parent = OpenProcess(PROCESS_SUSPEND_RESUME, FALSE, (DWORD)about[5]);
    swprintf(line, 1000, L"\"%ls\" spawner %ls %ls terminate \"%ls\"", self, threads, ms,
             spawner_child);
    if (!parent || suspend(parent) < 0) return 1;
    BOOL ok = CreateProcessW(NULL, line, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &info);
    if (ok) {
        WaitForSingleObject(info.hProcess, 20000);
        CloseHandle(info.hProcess);
        CloseHandle(info.hThread);
    }
    resume(parent);
    return ok ? 0 : 1;
}

/* Leaves a process behind, as something that starts a daemon does. */
static int leave(wchar_t *self, const wchar_t *rounds) {
    STARTUPINFOW startup = {sizeof startup};
    PROCESS_INFORMATION info;
    wchar_t line[1000];
    swprintf(line, 1000, L"\"%ls\" linger %ls", self, rounds);
    if (!CreateProcessW(NULL, line, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &startup,
                        &info)) {
        return 1;
    }
    for (int i = 0; i < 1000; i++) {
        if (GetFileAttributesW(L"linger.txt") != INVALID_FILE_ATTRIBUTES) return 0;
        Sleep(10);
    }
    return 1;
}

static int linger(int rounds) {
    for (int i = 0; i < rounds; i++) {
        create(L"linger.txt", "still here");
        Sleep(20);
    }
    return 0;
}

/* ---- threads ---- */

#define THREADS 8
#define ROUNDS 500

static unsigned __stdcall work(void *argument) {
    for (int i = 0; i < ROUNDS; i++) {
        wchar_t name[64];
        swprintf(name, 64, L"t%d-%d.txt", (int)(INT_PTR)argument, i);
        if (!create(name, "x") || GetFileAttributesW(name) == INVALID_FILE_ATTRIBUTES ||
            !DeleteFileW(name)) {
            return 1;
        }
    }
    return 0;
}

static int threads(void) {
    HANDLE each[THREADS];
    DWORD code, bad = 0;
    for (INT_PTR i = 0; i < THREADS; i++) {
        each[i] = (HANDLE)_beginthreadex(NULL, 0, work, (void *)i, 0, NULL);
    }
    WaitForMultipleObjects(THREADS, each, TRUE, INFINITE);
    for (int i = 0; i < THREADS; i++) {
        GetExitCodeThread(each[i], &code);
        bad += code;
    }
    return (int)bad;
}

/* ---- ends ---- */

static int crash(const wchar_t *how) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    create(L"before.txt", "x");
    if (wcscmp(how, L"access") == 0) *(volatile int *)NULL = 1;
    if (wcscmp(how, L"abort") == 0) abort();
    if (wcscmp(how, L"fail-fast") == 0) __fastfail(FAST_FAIL_FATAL_APP_EXIT);
    if (wcscmp(how, L"terminate") == 0) TerminateProcess(GetCurrentProcess(), 77);
    return 1;
}

/* ---- arguments ---- */

static int arguments(int argc, wchar_t **argv) {
    FILE *f = _wfopen(L"arguments.txt", L"wb");
    if (!f) return 1;
    for (int i = 2; i < argc; i++) {
        char text[4000];
        WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, text, sizeof text, NULL, NULL);
        fprintf(f, "[%s]\n", text);
    }
    fclose(f);
    return 0;
}

/* The command line exactly as it arrived. */
static int raw(void) {
    char text[4000];
    WideCharToMultiByte(CP_UTF8, 0, rest_of_line(2), -1, text, sizeof text, NULL, NULL);
    printf("<%s>\n", text);
    return 0;
}

/* ---- control ---- */

static volatile LONG interrupted;

static BOOL WINAPI on_control(DWORD event) {
    printf("control event %lu\n", event);
    fflush(stdout);
    interrupted = 1;
    return TRUE;
}

/* Waits for Ctrl+C or Ctrl+Break and ends with 33. */
static int wait_for_control(void) {
    SetConsoleCtrlHandler(on_control, TRUE);
    create(L"ready.txt", "x");
    for (int i = 0; i < 100 && !interrupted; i++) Sleep(100);
    return interrupted ? 33 : 34;
}

int wmain(int argc, wchar_t **argv) {
    const wchar_t *action = argc > 1 ? argv[1] : L"";
    if (wcscmp(action, L"files") == 0) return files();
    if (wcscmp(action, L"libraries") == 0) return libraries();
    if (wcscmp(action, L"names") == 0) return names();
    if (wcscmp(action, L"relative") == 0) return relative();
    if (wcscmp(action, L"watching") == 0) return watching();
    if (wcscmp(action, L"replace") == 0) return replace();
    if (wcscmp(action, L"raw") == 0) return raw();
    if (wcscmp(action, L"spawn") == 0) return spawn();
    if (wcscmp(action, L"spawn-file") == 0 && argc > 2) return spawn_file(argv[2]);
    if (wcscmp(action, L"spawn-all") == 0) return spawn_all(argv[0]);
    if (wcscmp(action, L"spawn-token") == 0) return spawn_token(argv[0]);
    if (wcscmp(action, L"spawn-limited") == 0) return spawn_limited(argv[0]);
    if (wcscmp(action, L"spawn-native") == 0) return spawn_native(argv[0]);
    if (wcscmp(action, L"spawn-unfinished") == 0) return spawn_unfinished(argv[0]);
    if (wcscmp(action, L"spawn-waiting") == 0) return spawn_waiting(argv[0]);
    if (wcscmp(action, L"spawn-signed") == 0) return spawn_signed();
    if (wcscmp(action, L"policy") == 0 && argc > 4) {
        return spawn_with_policy(wcstoull(argv[2], NULL, 0), wcstoull(argv[3], NULL, 0),
                                 rest_of_line(4));
    }
    if (wcscmp(action, L"spawner") == 0 && argc > 5) {
        spawner_child = argv[5];
        return spawner(_wtoi(argv[2]), _wtoi(argv[3]), argv[4], argc > 6);
    }
    if (wcscmp(action, L"spawner-overtakes") == 0 && argc > 4) {
        spawner_child = argv[4];
        return spawner_overtakes(argv[0], argv[2], argv[3]);
    }
    if (wcscmp(action, L"kill-after") == 0 && argc > 3) return kill_after(_wtoi(argv[2]));
    if (wcscmp(action, L"spawn-elevated") == 0) return spawn_elevated(argv[0]);
    if (wcscmp(action, L"open") == 0 && argc > 2) return open_app(argv[2]);
    if (wcscmp(action, L"spawn-many") == 0 && argc > 2) return spawn_many(argv[0], _wtoi(argv[2]));
    if (wcscmp(action, L"leave") == 0 && argc > 2) return leave(argv[0], argv[2]);
    if (wcscmp(action, L"linger") == 0 && argc > 2) return linger(_wtoi(argv[2]));
    if (wcscmp(action, L"threads") == 0) return threads();
    if (wcscmp(action, L"crash") == 0 && argc > 2) return crash(argv[2]);
    if (wcscmp(action, L"arguments") == 0) return arguments(argc, argv);
    if (wcscmp(action, L"control") == 0) return wait_for_control();
    if (wcscmp(action, L"create") == 0 && argc > 2) return create(argv[2], "x") ? 0 : 1;
    if (wcscmp(action, L"descriptor") == 0 && argc > 2) {
        return _write(_wtoi(argv[2]), "through", 7) == 7 ? 0 : 1;
    }
    if (wcscmp(action, L"exit") == 0 && argc > 2) return (int)wcstoll(argv[2], NULL, 0);
    fprintf(stderr, "probe: do not know what to do\n");
    return 2;
}
