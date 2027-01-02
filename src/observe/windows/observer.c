/*
 * Runs the command with our library in it and in every process it starts. The library
 * reports files and new processes, this side reports how processes ended.
 */
#include "runtell/observer.h"

#include "child.h"
#include "command.h"
#include "log.h"
#include "text.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tlhelp32.h>

#ifdef _WIN64
#define OUR_LIBRARY L"\\" L"runtell64.dll"
#else
#define OUR_LIBRARY L"\\" L"runtell32.dll"
#endif

/* How long to wait for processes that the command left behind, in milliseconds. */
#define PATIENCE 200

#define KEY_JOB 1   /* a message about the job */
#define KEY_ENDED 2 /* the command has ended */

typedef struct process {
    DWORD pid;
    HANDLE handle; /* keeps the process id from being used again */
} process;

typedef struct process_list {
    process *items;
    size_t count;
    size_t capacity;
} process_list;

typedef struct run {
    wchar_t *session;
    wchar_t *directory; /* where the command runs */
    HMODULE library;
    rt_inject_function inject;
    rt_payload payload;
    HANDLE live;
    HANDLE job;
    HANDLE port;
    HANDLE wait;
    process root;
    process_list running;
} run;

/* ---- Lists of processes ---- */

static size_t find_process(const process_list *list, DWORD pid) {
    size_t i = 0;
    while (i < list->count && list->items[i].pid != pid) i++;
    return i;
}

static bool add_process(process_list *list, DWORD pid, HANDLE handle) {
    if (list->count == list->capacity) {
        size_t bigger = list->capacity ? list->capacity * 2 : 64;
        process *items = realloc(list->items, bigger * sizeof *items);
        if (!items) return false;
        list->items = items;
        list->capacity = bigger;
    }
    list->items[list->count].pid = pid;
    list->items[list->count++].handle = handle;
    return true;
}

static void remove_process(process_list *list, size_t i) {
    if (list->items[i].handle) CloseHandle(list->items[i].handle);
    list->items[i] = list->items[--list->count];
}

/* ---- Preparing ---- */

/* Our own absolute path, in a form that also works when it is longer than MAX_PATH. */
static wchar_t *absolute(const char *path) {
    wchar_t *wide = rt_wide(path), *full = NULL;
    DWORD n = wide ? GetFullPathNameW(wide, 0, NULL, NULL) : 0;
    if (n) full = malloc(n * sizeof *full);
    if (full && GetFullPathNameW(wide, n, full, NULL) >= n) {
        free(full);
        full = NULL;
    }
    free(wide);
    for (size_t i = full ? wcslen(full) : 0; i > 3 && full[i - 1] == L'\\'; i--) full[i - 1] = 0;
    return full;
}

static wchar_t *join(const wchar_t *a, const wchar_t *b) {
    wchar_t *s = malloc((wcslen(a) + wcslen(b) + 1) * sizeof *s);
    return s ? wcscat(wcscpy(s, a), b) : NULL;
}

/* C:\dir -> \??\C:\dir, \\server\share -> \??\UNC\server\share, \\?\C:\dir -> \??\C:\dir */
static bool session_name(wchar_t *out, const wchar_t *session) {
    const wchar_t *prefix = L"\\??\\";
    if (wcsncmp(session, L"\\\\?\\", 4) == 0) {
        session += 4;
    } else if (wcsncmp(session, L"\\\\", 2) == 0) {
        prefix = L"\\??\\UNC\\";
        session += 2;
    }
    if (wcslen(prefix) + wcslen(session) >= RT_SESSION_MAX) return false;
    wcscat(wcscpy(out, prefix), session);
    return true;
}

/*
 * The path of a library goes into the import table of programs, which has no room for
 * Unicode. A path that is not ASCII is replaced with its short form if it has one, and
 * else with a name that is made for it, see make_alias.
 */
static bool plain_path(char *out, const wchar_t *directory, const char *name) {
    size_t length = wcslen(directory), total = length + 1 + strlen(name);
    if (total >= RT_LIBRARY_MAX) return false;
    for (size_t i = 0; i < length; i++) {
        if (directory[i] >= 128) return false;
        out[i] = (char)directory[i];
    }
    out[length] = '\\';
    strcpy(out + length + 1, name);
    if (GetFileAttributesA(out) != INVALID_FILE_ATTRIBUTES) return true;
    out[0] = '\0';
    return false;
}

static void library_path(char *out, const wchar_t *directory, const char *name) {
    wchar_t brief[RT_LIBRARY_MAX];
    if (plain_path(out, directory, name)) return;
    out[0] = '\0';
    DWORD n = GetShortPathNameW(directory, brief, RT_LIBRARY_MAX);
    if (n && n < RT_LIBRARY_MAX && !plain_path(out, brief, name)) out[0] = '\0';
}

/*
 * A disk may give its folders no short names. Then the directory gets a name in ASCII
 * for as long as the user is logged on: a link among the names of devices, like the
 * drive letter that `subst` makes. Nothing is written to a disk. The name follows from
 * the path, so every run finds the link of the run before. Nobody removes it: a program
 * that is about to start may need it to find our library.
 */
static bool make_alias(wchar_t *out, const wchar_t *directory) {
    wchar_t target[MAX_PATH];
    uint64_t hash = 14695981039346656037ull; /* FNV-1a */
    for (const wchar_t *c = directory; *c; c++) hash = (hash ^ *c) * 1099511628211ull;
    swprintf(out, RT_LIBRARY_MAX, L"%hs%016llx", RT_LIBRARY_ALIAS, (unsigned long long)hash);
    const wchar_t *name = out + 4; /* without \\.\ */
    if (QueryDosDeviceW(name, target, MAX_PATH) || GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
        return true;
    }
    return DefineDosDeviceW(DDD_NO_BROADCAST_SYSTEM, name, directory) != 0;
}

/*
 * Whether a program starts that gets our library through the link. Windows ends one that
 * cannot load a library before it runs, and LoadLibrary is no proof: it takes spellings
 * that the import table of a program does not. So this starts a program that does nothing,
 * Runtell itself asked for its version, with nobody to hear it. The library does nothing
 * there either, because the payload has no size.
 */
static bool starts(const run *r) {
    static wchar_t self[32768];
    wchar_t line[] = L"runtell --version";
    SECURITY_ATTRIBUTES inherit = {sizeof inherit, NULL, TRUE};
    STARTUPINFOW startup;
    PROCESS_INFORMATION info;
    rt_payload payload = r->payload;
    DWORD code = 0, n = GetModuleFileNameW(NULL, self, sizeof self / sizeof *self);
    if (!n || n >= sizeof self / sizeof *self) return false;
    HANDLE nothing = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0,
                                 NULL);
    if (nothing == INVALID_HANDLE_VALUE) return false;
    memset(&startup, 0, sizeof startup);
    startup.cb = sizeof startup;
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = startup.hStdOutput = startup.hStdError = nothing;
    payload.size = 0;
    bool ok = CreateProcessW(self, line, NULL, NULL, TRUE, CREATE_SUSPENDED, NULL, NULL, &startup,
                             &info) != 0;
    CloseHandle(nothing);
    if (!ok) return false;
    ok = r->inject(info.hProcess, info.dwProcessId, &payload) == RT_LOADED;
    if (!ok) TerminateProcess(info.hProcess, 0);
    ResumeThread(info.hThread);
    /* Windows ends a program that it could not start with an error status as its code. */
    ok = ok && WaitForSingleObject(info.hProcess, 10000) == WAIT_OBJECT_0 &&
         GetExitCodeProcess(info.hProcess, &code) && code < 0xC0000000u;
    TerminateProcess(info.hProcess, 0); /* if it is still there */
    CloseHandle(info.hThread);
    CloseHandle(info.hProcess);
    return ok;
}

/* Our library is there, but no program could be told where. */
static rt_status no_name(const char *directory, const wchar_t *wide, rt_error *err) {
    const char *why = "is too long", *where = "with a shorter path";
    while (*wide && *wide < 128) wide++;
    if (*wide) {
        why = "has letters outside ASCII and the disk gives it no short name";
        where = "with plain Latin letters";
    }
    return rt_fail(err, RT_ERR_IO, 0,
                   "cannot use Runtell's own folder: its path %s; move Runtell to a folder %s "
                   "(it is in %s)",
                   why, where, directory);
}

static rt_status load_library(run *r, const char *directory, rt_error *err) {
    wchar_t *wide = absolute(directory), *path = wide ? join(wide, OUR_LIBRARY) : NULL;
    wchar_t alias[RT_LIBRARY_MAX];
    const char *ours = r->payload.library32;
    bool linked = false;
    if (wide) {
        library_path(r->payload.library32, wide, RT_LIBRARY_32);
        library_path(r->payload.library64, wide, RT_LIBRARY_64);
    }
#ifdef _WIN64
    ours = r->payload.library64;
#endif
    const bool there = path && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
    if (there && !ours[0] && make_alias(alias, wide)) {
        plain_path(r->payload.library32, alias, RT_LIBRARY_32);
        plain_path(r->payload.library64, alias, RT_LIBRARY_64);
        linked = true;
    }
    if (path && ours[0]) r->library = LoadLibraryW(path);
    if (r->library) {
        FARPROC f = GetProcAddress(r->library, (const char *)(uintptr_t)RT_INJECT_ORDINAL);
        CopyMemory(&r->inject, &f, sizeof f);
    }
    if (linked && r->inject && !starts(r)) {
        r->payload.library32[0] = r->payload.library64[0] = '\0';
    }
    rt_status status = there && !ours[0] ? no_name(directory, wide, err) : RT_OK;
    free(path);
    free(wide);
    return status;
}

static rt_status prepare(run *r, const rt_run_options *options, rt_error *err) {
    memset(r, 0, sizeof *r);
    r->session = absolute(options->session_dir);
    r->directory = absolute(".");
    r->payload.size = sizeof r->payload;
    if (!r->session) {
        return rt_fail(err, RT_ERR_IO, 0, "%s: not a directory", options->session_dir);
    }
    if (!session_name(r->payload.session, r->session)) {
        return rt_fail(err, RT_ERR_IO, 0, "%s: the path is too long", options->session_dir);
    }
    rt_status status = load_library(r, options->library_dir, err);
    if (status != RT_OK) return status;
    wchar_t *live = join(r->session, RT_LIVE_FILE);
    r->live = INVALID_HANDLE_VALUE;
    if (live) {
        r->live = CreateFileW(live, GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE,
                              NULL);
    }
    free(live);
    HANDLE section = NULL;
    if (r->live != INVALID_HANDLE_VALUE && rt_nt_load()) {
        section = rt_log_create(r->payload.session, RT_SEGMENT_MORE, GetCurrentProcessId());
    }
    if (!section || !rt_log_start(r->payload.session, section)) {
        return rt_fail(err, RT_ERR_IO, 0, "cannot write to %s", options->session_dir);
    }
    return RT_OK;
}

/* ---- Running ---- */

/*
 * The system says when a process of the job starts or ends. That is the only way to
 * learn how a process ended that crashed or was killed.
 */
static void create_job(run *r) {
    JOBOBJECT_ASSOCIATE_COMPLETION_PORT port;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits;
    r->port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 1);
    r->job = CreateJobObjectW(NULL, NULL);
    if (!r->port || !r->job) return;
    /* A process that asks to leave the job can do so, as if there was none. */
    memset(&limits, 0, sizeof limits);
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_BREAKAWAY_OK;
    SetInformationJobObject(r->job, JobObjectExtendedLimitInformation, &limits, sizeof limits);
    port.CompletionKey = (void *)KEY_JOB;
    port.CompletionPort = r->port;
    SetInformationJobObject(r->job, JobObjectAssociateCompletionPortInformation, &port,
                            sizeof port);
    r->payload.job = (uint32_t)(uintptr_t)r->job;
}

static void CALLBACK on_ended(void *context, BOOLEAN timeout) {
    (void)timeout;
    PostQueuedCompletionStatus(((run *)context)->port, 0, KEY_ENDED, NULL);
}

/* The console sends Ctrl+C to the command as well. Only Runtell must survive it. */
static BOOL WINAPI on_control(DWORD event) {
    return event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT;
}

static rt_status cannot_start(const char *name, DWORD error, rt_error *err) {
    wchar_t wide[200];
    char text[sizeof wide / sizeof *wide * 3] = "";
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
        return rt_fail(err, RT_ERR_NOT_FOUND, 0, "%s: command not found", name);
    }
    if (error == ERROR_ELEVATION_REQUIRED) {
        return rt_fail(err, RT_ERR_NOT_RUNNABLE, 0,
                       "%s: needs administrator rights; run Runtell as administrator", name);
    }
    if (error == ERROR_BAD_EXE_FORMAT || error == ERROR_EXE_MACHINE_TYPE_MISMATCH) {
        return rt_fail(err, RT_ERR_NOT_RUNNABLE, 0,
                       "%s: not a program that this version of Windows can start", name);
    }
    DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL,
                             error, 0, wide, sizeof wide / sizeof *wide, NULL);
    while (n && (wide[n - 1] <= L' ' || wide[n - 1] == L'.')) n--;
    n = (DWORD)WideCharToMultiByte(CP_UTF8, 0, wide, (int)n, text, sizeof text - 1, NULL, NULL);
    text[n] = '\0';
    return rt_fail(err, RT_ERR_NOT_RUNNABLE, 0, "%s: cannot start: %s (error %lu)", name, text,
                   error);
}

static rt_status start(run *r, const rt_run_options *options, const rt_command *command,
                       rt_error *err) {
    PROCESS_INFORMATION info;
    STARTUPINFOW startup;
    /*
     * The command gets everything that Runtell got when it was started, including
     * descriptors beyond the standard three: they are in lpReserved2.
     */
    GetStartupInfoW(&startup);
    startup.cb = sizeof startup;
    startup.lpTitle = NULL;
    startup.dwFlags &= STARTF_USESHOWWINDOW;
    startup.dwFlags |= STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);

    if (!CreateProcessW(command->program, command->line, NULL, NULL, TRUE,
                        CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT, NULL, NULL, &startup,
                        &info)) {
        return cannot_start(options->argv[0], GetLastError(), err);
    }
    r->root.pid = info.dwProcessId;
    r->root.handle = info.hProcess;
    const rt_start how = {false, command->script, RT_OWN_VARIABLES, NULL};
    rt_child_adopt(info.hProcess, info.dwProcessId, 0, &how, &r->payload, r->inject);
    if (!r->port || !RegisterWaitForSingleObject(&r->wait, info.hProcess, on_ended, r, INFINITE,
                                                 WT_EXECUTEONLYONCE)) {
        r->wait = NULL;
    }
    /* Windows does not let anybody delete or rename a directory that a process is in. */
    wchar_t system[MAX_PATH];
    UINT n = GetSystemDirectoryW(system, MAX_PATH);
    if (n && n < MAX_PATH) SetCurrentDirectoryW(system);
    ResumeThread(info.hThread);
    CloseHandle(info.hThread);
    return RT_OK;
}

static void report_exit(const process *p, uint64_t time) {
    DWORD code;
    rt_event e;
    if (!GetExitCodeProcess(p->handle, &code)) return;
    memset(&e, 0, sizeof e);
    e.type = RT_EVENT_EXIT;
    e.proc = p->pid;
    e.time_us = time;
    e.u.exit.code = (int64_t)code;
    rt_log_event(&e);
}

/* ---- What a process has left ---- */

/* `head` gets the first two words. */
static void shrink(const wchar_t *path, uint32_t head[2]) {
    DWORD n = 0;
    HANDLE file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                              OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) return;
    if (!ReadFile(file, head, 2 * sizeof *head, &n, NULL) || n != 2 * sizeof *head) {
        head[0] = head[1] = 0;
    } else if (head[0] < RT_SEGMENT_SIZE) {
        FILE_END_OF_FILE_INFO end;
        end.EndOfFile.QuadPart = head[0] ? head[0] : sizeof *head; /* report_unseen looks at it */
        SetFileInformationByHandle(file, FileEndOfFileInfo, &end, sizeof end);
    }
    CloseHandle(file);
}

/*
 * The path of the next segment of a process, to be freed, or NULL after the last one. Start
 * with `search` = NULL.
 */
static wchar_t *next_segment(const run *r, HANDLE *search, wchar_t kind, DWORD pid) {
    WIN32_FIND_DATAW found;
    wchar_t name[MAX_PATH + 1] = L"\\", *path;
    if (!*search) {
        swprintf(name + 1, MAX_PATH, L"%lc%lx-*.ev", kind, pid);
        path = join(r->session, name);
        *search = path ? FindFirstFileW(path, &found) : INVALID_HANDLE_VALUE;
        free(path);
        if (*search == INVALID_HANDLE_VALUE) return NULL;
    } else if (!FindNextFileW(*search, &found)) {
        FindClose(*search);
        return NULL;
    }
    wcscpy(name + 1, found.cFileName);
    path = join(r->session, name);
    if (!path) FindClose(*search);
    return path;
}

/*
 * Gives back the disk space that a process took but did not use. While it runs, each of
 * its segments takes RT_SEGMENT_SIZE. They are not sparse files: if the disk was full,
 * writing to one could crash the program or lose events without a word.
 *
 * Windows refuses to shrink a file that some process, such as a clone, still has mapped.
 *
 * Returns how many processes this one was creating when it ended, see rt_log_creating.
 */
static uint32_t shrink_segments(const run *r, DWORD pid) {
    static const wchar_t kinds[] = {RT_SEGMENT_FIRST, RT_SEGMENT_HELD, RT_SEGMENT_MORE};
    uint32_t creating = 0;
    for (size_t i = 0; i < sizeof kinds / sizeof *kinds; i++) {
        HANDLE search = NULL;
        wchar_t *path;
        while ((path = next_segment(r, &search, kinds[i], pid)) != NULL) {
            uint32_t head[2] = {0, 0};
            shrink(path, head);
            free(path);
            if (kinds[i] != RT_SEGMENT_MORE) creating += head[1];
        }
    }
    return creating;
}

/* If the segment has its full size, it is not one of an earlier process with the same id. */
static bool has_segment(const run *r, wchar_t kind, DWORD pid) {
    HANDLE search = NULL;
    wchar_t *path;
    bool full = false;
    while ((path = next_segment(r, &search, kind, pid)) != NULL) {
        WIN32_FILE_ATTRIBUTE_DATA info;
        full = full || (GetFileAttributesExW(path, GetFileExInfoStandard, &info) &&
                        info.nFileSizeLow == RT_SEGMENT_SIZE);
        free(path);
    }
    return full;
}

/* From now on Runtell waits for the end of this process, if it does not do so already. */
static void watch(run *r, DWORD pid) {
    if (find_process(&r->running, pid) < r->running.count) return;
    HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (handle && !add_process(&r->running, pid, handle)) {
        CloseHandle(handle);
        rt_log_gap(RT_GAP_DROPPED, RT_LOST_CHILDREN);
    }
}

/* The first thing that a new process does is to make a list of its libraries. */
static bool has_never_run(HANDLE process) {
    PROCESS_BASIC_INFORMATION basic;
    PEB peb;
    return NT_SUCCESS(rt_nt.query_process(process, ProcessBasicInformation, &basic, sizeof basic,
                                          NULL)) &&
           ReadProcessMemory(process, basic.PebBaseAddress, &peb, sizeof peb, NULL) && !peb.Ldr;
}

/* `all` has the threads of all processes. */
static void let_go(HANDLE all, DWORD pid) {
    THREADENTRY32 thread;
    thread.dwSize = sizeof thread;
    for (BOOL more = Thread32First(all, &thread); more; more = Thread32Next(all, &thread)) {
        if (thread.th32OwnerProcessID != pid) continue;
        HANDLE handle = OpenThread(THREAD_SUSPEND_RESUME, FALSE, thread.th32ThreadID);
        if (!handle) continue;
        ResumeThread(handle);
        CloseHandle(handle);
    }
}

/* When the process was created, or 0 if it has ended. */
static uint64_t running_since(HANDLE process) {
    FILETIME created, ended, kernel, user;
    DWORD code;
    if (!GetExitCodeProcess(process, &code) || code != STILL_ACTIVE ||
        !GetProcessTimes(process, &created, &ended, &kernel, &user)) {
        return 0;
    }
    return (uint64_t)created.dwHighDateTime << 32 | created.dwLowDateTime;
}

/*
 * Our library creates processes suspended. If `parent` was ended before it could let go of
 * one, that would never run, and would keep open everything it has inherited, such as a pipe
 * that somebody reads. So do what the library was about to do. A process that the program
 * itself wanted to be suspended stays so.
 */
static void adopt_orphans(run *r, DWORD parent) {
    PROCESSENTRY32W child;
    HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS | TH32CS_SNAPTHREAD, 0);
    if (all == INVALID_HANDLE_VALUE) return;
    /* Another process can have the same id by now, and that still takes care of its own. */
    HANDLE next = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, parent);
    const uint64_t next_since = next ? running_since(next) : 0;
    if (next) CloseHandle(next);
    child.dwSize = sizeof child;
    for (BOOL more = Process32FirstW(all, &child); more; more = Process32NextW(all, &child)) {
        DWORD pid = child.th32ProcessID;
        if (child.th32ParentProcessID != parent) continue;
        HANDLE process = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
        if (!process) continue;
        if (has_never_run(process) && !has_segment(r, RT_SEGMENT_HELD, pid) &&
            (!next_since || running_since(process) < next_since)) {
            if (!has_segment(r, RT_SEGMENT_FIRST, pid)) {
                /* What only its parent knew is lost. */
                const rt_start how = {false, NULL, RT_OWN_VARIABLES, NULL};
                rt_child_adopt(process, pid, parent, &how, &r->payload, r->inject);
            }
            watch(r, pid);
            let_go(all, pid);
        }
        CloseHandle(process);
    }
    CloseHandle(all);
}

static void clean_up_after(run *r, DWORD pid) {
    if (shrink_segments(r, pid)) adopt_orphans(r, pid);
}

/* ---- Waiting ---- */

static void on_job_message(run *r, DWORD message, DWORD pid) {
    uint64_t time = rt_log_now();
    if (pid == r->root.pid) return;
    if (message == JOB_OBJECT_MSG_NEW_PROCESS) {
        watch(r, pid);
    } else if (message == JOB_OBJECT_MSG_EXIT_PROCESS ||
               message == JOB_OBJECT_MSG_ABNORMAL_EXIT_PROCESS) {
        size_t i = find_process(&r->running, pid);
        /* If we were slow, it had ended before we could open it, but may have left something. */
        bool known = i < r->running.count;
        if (known) {
            WaitForSingleObject(r->running.items[i].handle, 1000); /* it is about to end */
            report_exit(&r->running.items[i], time);
        }
        clean_up_after(r, pid);
        if (known) remove_process(&r->running, i);
    }
}

/* Returns the time when processes that the command left behind were given up. */
static uint64_t wait_for_command(run *r) {
    uint64_t end = 0;
    ULONGLONG deadline = 0;
    while (r->wait && (!end || r->running.count > 0)) {
        DWORD message, patience = INFINITE;
        ULONG_PTR key;
        OVERLAPPED *detail;
        if (end) {
            ULONGLONG now = GetTickCount64();
            patience = now < deadline ? (DWORD)(deadline - now) : 0;
        }
        if (!GetQueuedCompletionStatus(r->port, &message, &key, &detail, patience)) break;
        if (key == KEY_ENDED) {
            end = rt_log_now();
            clean_up_after(r, r->root.pid);
            deadline = GetTickCount64() + PATIENCE;
        } else {
            on_job_message(r, message, (DWORD)(uintptr_t)detail);
        }
    }
    WaitForSingleObject(r->root.handle, INFINITE);
    if (!end) end = rt_log_now();
    report_exit(&r->root, end);

    uint64_t until = rt_log_now();
    for (size_t i = r->running.count; i-- > 0;) {
        if (WaitForSingleObject(r->running.items[i].handle, 0) != WAIT_OBJECT_0) continue;
        report_exit(&r->running.items[i], until);
        remove_process(&r->running, i);
    }
    return until;
}

/* ---- Reporting ---- */

/* What the others do from now on is not known. */
static void report_running(const run *r, uint64_t time) {
    static wchar_t wide[32768];
    static char path[RT_UTF8_SIZE(32768)];
    for (size_t i = 0; i < r->running.count; i++) {
        DWORD length = sizeof wide / sizeof *wide;
        rt_event e;
        memset(&e, 0, sizeof e);
        e.type = RT_EVENT_GAP;
        e.proc = r->running.items[i].pid;
        e.time_us = time;
        e.u.gap.reason = RT_GAP_RUNNING;
        e.u.gap.lost = RT_LOST_ACTIONS;
        if (QueryFullProcessImageNameW(r->running.items[i].handle, 0, wide, &length)) {
            rt_utf8(path, wide, length);
            e.u.gap.what = path;
        }
        rt_log_event(&e);
    }
}

/*
 * The command can delete our files, for example if it cleans up the temporary directory.
 * Runtell's own ones have been there from the beginning, so they are gone then, too.
 */
static bool has_lost_files(const run *r) {
    HANDLE search = NULL;
    wchar_t *live = join(r->session, RT_LIVE_FILE);
    wchar_t *own = next_segment(r, &search, RT_SEGMENT_MORE, GetCurrentProcessId());
    bool lost = !own || !live || GetFileAttributesW(live) == INVALID_FILE_ATTRIBUTES;
    if (own) FindClose(search);
    free(own);
    free(live);
    return lost;
}

/* The first segment of a process is empty only if our library did not start in it. */
static void report_unseen(const run *r) {
    WIN32_FIND_DATAW found;
    wchar_t *pattern = join(r->session, L"\\*.ev");
    HANDLE search = pattern ? FindFirstFileW(pattern, &found) : INVALID_HANDLE_VALUE;
    free(pattern);
    if (search == INVALID_HANDLE_VALUE) return;
    do {
        wchar_t name[MAX_PATH + 1] = L"\\", *rest;
        uint32_t used = 1;
        if (found.cFileName[0] == RT_SEGMENT_MORE) continue;
        wcscat(name, found.cFileName);
        wchar_t *path = join(r->session, name);
        FILE *f = path ? _wfopen(path, L"rbN") : NULL;
        if (f && fread(&used, sizeof used, 1, f) != 1) used = 1;
        if (f) fclose(f);
        free(path);
        DWORD pid = wcstoul(found.cFileName + 1, &rest, 16);
        if (used != 0 || *rest != L'-') continue;
        /* One that is still running may just not have come that far. */
        if (find_process(&r->running, pid) < r->running.count) continue;
        rt_event e;
        memset(&e, 0, sizeof e);
        e.type = RT_EVENT_GAP;
        e.proc = pid;
        e.time_us = wcstoull(rest + 1, NULL, 16) + 1;
        e.u.gap.reason = RT_GAP_INJECT;
        e.u.gap.lost = RT_LOST_ACTIONS;
        rt_log_event(&e);
    } while (FindNextFileW(search, &found));
    FindClose(search);
}

/*
 * The job also has processes that nobody reported: children of a program that we
 * could not observe, and the ones that Detours starts. Their end means nothing.
 *
 * Processes that are still running go on writing events while we read. Those after
 * `until` are left out, so that nothing follows the gap that marks the end.
 */
typedef struct filter {
    rt_sink sink;
    process_list known;
    uint64_t root;
    uint64_t until;
    bool dropped; /* there is a gap for lost events */
} filter;

static void report_dropped(filter *f, uint64_t time, unsigned lost) {
    rt_event gap;
    memset(&gap, 0, sizeof gap);
    gap.type = RT_EVENT_GAP;
    gap.proc = f->root;
    gap.time_us = time;
    gap.u.gap.reason = RT_GAP_DROPPED;
    gap.u.gap.lost = lost;
    f->sink.event(f->sink.context, &gap);
}

static void pass(void *context, const rt_event *event) {
    filter *f = context;
    bool lost = event->type == RT_EVENT_GAP && event->u.gap.reason == RT_GAP_DROPPED;
    rt_event own;
    if (event->time_us > f->until && !lost) return;
    if (lost) f->dropped = true;
    if (event->proc == GetCurrentProcessId()) {
        own = *event; /* a gap that Runtell noticed itself */
        own.proc = f->root;
        event = &own;
    }
    if (event->type == RT_EVENT_GAP && event->u.gap.reason == RT_GAP_RUNNING &&
        find_process(&f->known, (DWORD)event->proc) == f->known.count) {
        return;
    }
    if (event->type == RT_EVENT_PROCESS || event->type == RT_EVENT_EXIT) {
        DWORD pid = (DWORD)event->proc;
        size_t i = find_process(&f->known, pid);
        bool known = i < f->known.count;
        /* By its parent and then, because that was ended, by us. */
        if (event->type == RT_EVENT_PROCESS && known) return;
        if (event->type == RT_EVENT_PROCESS && !add_process(&f->known, pid, NULL)) {
            report_dropped(f, event->time_us, RT_LOST_CHILDREN); /* its end will be missing */
        }
        if (event->type == RT_EVENT_EXIT && !known) return;
        if (event->type == RT_EVENT_EXIT) remove_process(&f->known, i);
    }
    f->sink.event(f->sink.context, event);
}

static void finish(run *r) {
    rt_log_stop();
    if (r->live != INVALID_HANDLE_VALUE) CloseHandle(r->live);
    if (r->wait) UnregisterWaitEx(r->wait, INVALID_HANDLE_VALUE);
    if (r->root.handle) CloseHandle(r->root.handle);
    if (r->job) CloseHandle(r->job);
    if (r->port) CloseHandle(r->port);
    while (r->running.count) remove_process(&r->running, 0);
    free(r->running.items);
    if (r->library) FreeLibrary(r->library);
    free(r->directory);
    free(r->session);
}

static rt_status run_command(const rt_run_options *options, rt_sink sink, rt_run_result *result,
                             rt_error *err) {
    static run r; /* too large for the stack; there is only one run at a time */
    rt_command command = {NULL, NULL, NULL};
    rt_status status = rt_command_prepare(options->argv, &command, err);
    if (status != RT_OK) return status;
    status = prepare(&r, options, err);

    uint64_t start_us = rt_log_now();
    SetConsoleCtrlHandler(on_control, TRUE);
    if (status == RT_OK) {
        create_job(&r);
        status = start(&r, options, &command, err);
    }
    rt_command_free(&command);
    if (status == RT_OK) {
        DWORD code = 0;
        filter f = {sink, {NULL, 0, 0}, r.root.pid, 0, false};
        rt_sink through = {pass, &f};
        uint64_t until = wait_for_command(&r);
        if (r.directory) SetCurrentDirectoryW(r.directory);
        f.until = until - start_us;
        GetExitCodeProcess(r.root.handle, &code);
        result->code = (int64_t)code;
        result->signal = 0;
        bool lost = has_lost_files(&r);
        /* From here on nobody creates new segments. */
        CloseHandle(r.live);
        r.live = INVALID_HANDLE_VALUE;
        report_unseen(&r);
        report_running(&r, until);
        rt_log_stop();
        /* The command has run, so its exit code counts. What is lost becomes a gap. */
        rt_segments_replay(options->session_dir, start_us, f.root, through, NULL);
        if (lost && !f.dropped) report_dropped(&f, f.until, RT_LOST_ALL);
        free(f.known.items);
    }
    finish(&r);
    SetConsoleCtrlHandler(on_control, FALSE);
    return status;
}

const rt_observer *rt_observer_native(void) {
    static const rt_observer observer = {"windows", RT_LOST_ALL, run_command};
    return &observer;
}
