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
 * Unicode. A path that is not ASCII is replaced with its short form if it has one.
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

static void load_library(run *r, const char *directory) {
    wchar_t *wide = absolute(directory), *path = wide ? join(wide, OUR_LIBRARY) : NULL;
    const char *ours = r->payload.library32;
    if (wide) {
        library_path(r->payload.library32, wide, RT_LIBRARY_32);
        library_path(r->payload.library64, wide, RT_LIBRARY_64);
    }
#ifdef _WIN64
    ours = r->payload.library64;
#endif
    if (path && ours[0]) r->library = LoadLibraryW(path);
    if (r->library) {
        FARPROC f = GetProcAddress(r->library, (const char *)(uintptr_t)RT_INJECT_ORDINAL);
        CopyMemory(&r->inject, &f, sizeof f);
    }
    free(path);
    free(wide);
}

static rt_status prepare(run *r, const rt_run_options *options, rt_error *err) {
    memset(r, 0, sizeof *r);
    r->session = absolute(options->session_dir);
    r->payload.size = sizeof r->payload;
    if (!r->session) {
        return rt_fail(err, RT_ERR_IO, 0, "%s: not a directory", options->session_dir);
    }
    if (!session_name(r->payload.session, r->session)) {
        return rt_fail(err, RT_ERR_IO, 0, "%s: the path is too long", options->session_dir);
    }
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
    load_library(r, options->library_dir);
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
    rt_child_adopt(info.hProcess, info.dwProcessId, 0, &r->payload, r->inject);
    if (!r->port || !RegisterWaitForSingleObject(&r->wait, info.hProcess, on_ended, r, INFINITE,
                                                 WT_EXECUTEONLYONCE)) {
        r->wait = NULL;
    }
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

static void shrink(const wchar_t *path) {
    uint32_t used = 0;
    DWORD n = 0;
    HANDLE file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                              OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) return;
    if (ReadFile(file, &used, sizeof used, &n, NULL) && n == sizeof used &&
        used < RT_SEGMENT_SIZE) {
        FILE_END_OF_FILE_INFO end;
        end.EndOfFile.QuadPart = used ? used : sizeof used; /* report_unseen looks at it */
        SetFileInformationByHandle(file, FileEndOfFileInfo, &end, sizeof end);
    }
    CloseHandle(file);
}

/*
 * Gives back the disk space that a process took but did not use. While it runs, each of
 * its segments takes RT_SEGMENT_SIZE. They are not sparse files: if the disk was full,
 * writing to one could crash the program or lose events without a word.
 *
 * Windows refuses to shrink a file that some process, such as a clone, still has mapped.
 */
static void shrink_segments(const run *r, DWORD pid) {
    static const wchar_t kinds[] = {RT_SEGMENT_FIRST, RT_SEGMENT_MORE};
    for (size_t i = 0; i < sizeof kinds / sizeof *kinds; i++) {
        wchar_t name[MAX_PATH + 1];
        WIN32_FIND_DATAW found;
        swprintf(name, MAX_PATH, L"\\%lc%lx-*.ev", kinds[i], pid);
        wchar_t *path = join(r->session, name);
        HANDLE search = path ? FindFirstFileW(path, &found) : INVALID_HANDLE_VALUE;
        free(path);
        if (search == INVALID_HANDLE_VALUE) continue;
        do {
            wcscpy(name + 1, found.cFileName);
            path = join(r->session, name);
            if (path) shrink(path);
            free(path);
        } while (FindNextFileW(search, &found));
        FindClose(search);
    }
}

static void on_job_message(run *r, DWORD message, DWORD pid) {
    uint64_t time = rt_log_now();
    if (pid == r->root.pid) return;
    if (message == JOB_OBJECT_MSG_NEW_PROCESS) {
        HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
        if (handle && !add_process(&r->running, pid, handle)) {
            CloseHandle(handle);
            rt_log_gap(RT_GAP_DROPPED, RT_LOST_CHILDREN);
        }
    } else if (message == JOB_OBJECT_MSG_EXIT_PROCESS ||
               message == JOB_OBJECT_MSG_ABNORMAL_EXIT_PROCESS) {
        size_t i = find_process(&r->running, pid);
        if (i == r->running.count) return;
        WaitForSingleObject(r->running.items[i].handle, 1000); /* it is about to end */
        report_exit(&r->running.items[i], time);
        shrink_segments(r, pid); /* before another process can get this id */
        remove_process(&r->running, i);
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
        e.u.gap.lost = RT_LOST_ALL;
        if (QueryFullProcessImageNameW(r->running.items[i].handle, 0, wide, &length)) {
            rt_utf8(path, wide, length);
            e.u.gap.what = path;
        }
        rt_log_event(&e);
    }
}

/* The first segment of a process is empty only if our library did not start in it. */
static void report_unseen(const run *r) {
    WIN32_FIND_DATAW found;
    wchar_t *pattern = join(r->session, L"\\p*.ev");
    HANDLE search = pattern ? FindFirstFileW(pattern, &found) : INVALID_HANDLE_VALUE;
    free(pattern);
    if (search == INVALID_HANDLE_VALUE) return;
    do {
        wchar_t name[MAX_PATH + 1] = L"\\", *rest;
        uint32_t used = 1;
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
        e.u.gap.lost = RT_LOST_ALL;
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
} filter;

static void pass(void *context, const rt_event *event) {
    filter *f = context;
    bool lost = event->type == RT_EVENT_GAP && event->u.gap.reason == RT_GAP_DROPPED;
    rt_event own;
    if (event->time_us > f->until && !lost) return;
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
        if (event->type == RT_EVENT_PROCESS && !known && !add_process(&f->known, pid, NULL)) {
            rt_event gap; /* its end will be missing */
            memset(&gap, 0, sizeof gap);
            gap.type = RT_EVENT_GAP;
            gap.proc = f->root;
            gap.time_us = event->time_us;
            gap.u.gap.reason = RT_GAP_DROPPED;
            gap.u.gap.lost = RT_LOST_CHILDREN;
            f->sink.event(f->sink.context, &gap);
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
    free(r->session);
}

static rt_status run_command(const rt_run_options *options, rt_sink sink, rt_run_result *result,
                             rt_error *err) {
    static run r; /* too large for the stack; there is only one run at a time */
    rt_command command = {NULL, NULL};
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
        filter f = {sink, {NULL, 0, 0}, r.root.pid, 0};
        rt_sink through = {pass, &f};
        uint64_t until = wait_for_command(&r);
        f.until = until - start_us;
        GetExitCodeProcess(r.root.handle, &code);
        result->code = (int64_t)code;
        result->signal = 0;
        /* From here on nobody creates new segments. */
        CloseHandle(r.live);
        r.live = INVALID_HANDLE_VALUE;
        report_unseen(&r);
        report_running(&r, until);
        rt_log_stop();
        /* The command has run, so its exit code counts. What is lost becomes a gap. */
        rt_segments_replay(options->session_dir, start_us, f.root, through, NULL);
        free(f.known.items);
    }
    finish(&r);
    SetConsoleCtrlHandler(on_control, FALSE);
    return status;
}

const rt_observer *rt_observer_native(void) {
    static const rt_observer observer = {"windows", run_command};
    return &observer;
}
