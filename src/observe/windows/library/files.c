/*
 * Hooks for everything that names a file. They sit in ntdll, the lowest layer inside
 * a process, so it does not matter which library the program uses.
 */
#include "library.h"
#include "paths.h"

#include "detours.h"

#include <string.h>

#define READS (FILE_READ_DATA | FILE_EXECUTE | GENERIC_READ | GENERIC_EXECUTE | GENERIC_ALL | \
               MAXIMUM_ALLOWED)
#define WRITES (FILE_WRITE_DATA | FILE_APPEND_DATA | GENERIC_WRITE | GENERIC_ALL)
#define LISTS (FILE_LIST_DIRECTORY | GENERIC_READ | GENERIC_ALL | MAXIMUM_ALLOWED)

/* What the loader asks for when it opens a library, and nobody else. */
#define LOADER_ACCESS (SYNCHRONIZE | FILE_READ_DATA | FILE_EXECUTE)

/* ---- Reporting ---- */

rt_result rt_result_from(NTSTATUS status) {
    if (NT_SUCCESS(status)) return RT_RESULT_OK;
    switch (status) {
    case STATUS_OBJECT_NAME_NOT_FOUND:
    case STATUS_OBJECT_PATH_NOT_FOUND:
    case STATUS_OBJECT_NAME_INVALID:
    case STATUS_NO_SUCH_FILE:
    case STATUS_NO_SUCH_DEVICE:
    case STATUS_NO_MEDIA_IN_DEVICE:
    case STATUS_BAD_NETWORK_PATH:
    case STATUS_BAD_NETWORK_NAME:
        return RT_RESULT_MISSING;
    case STATUS_ACCESS_DENIED:
    case STATUS_NETWORK_ACCESS_DENIED:
    case STATUS_PRIVILEGE_NOT_HELD:
    case STATUS_CANNOT_DELETE:
    case STATUS_MEDIA_WRITE_PROTECTED:
        return RT_RESULT_DENIED;
    default:
        return RT_RESULT_ERROR;
    }
}

void rt_file_event(uint64_t time, rt_file_op op, rt_result result, const char *path,
                   const char *to, rt_existed existed) {
    rt_event e;
    memset(&e, 0, sizeof e);
    e.type = RT_EVENT_FILE;
    e.proc = GetCurrentProcessId();
    e.time_us = time;
    e.u.file.op = op;
    e.u.file.result = result;
    e.u.file.path = path;
    e.u.file.to = to;
    if (result == RT_RESULT_OK) e.u.file.existed = existed;
    rt_log_event(&e);
}

static void report_write(rt_paths *p, NTSTATUS status, rt_existed existed) {
    rt_utf8(p->first, p->wide, p->length);
    rt_file_event(rt_log_now(), RT_FILE_WRITE, rt_result_from(status), p->first, NULL, existed);
}

/* Anything else about a single file. */
static void report(rt_paths *p, rt_file_op op, NTSTATUS status) {
    rt_utf8(p->first, p->wide, p->length);
    rt_file_event(rt_log_now(), op, rt_result_from(status), p->first, NULL, RT_EXISTED_UNKNOWN);
}

/* An older or simpler file system does not know a request; the caller tries another. */
static bool not_supported(NTSTATUS status) {
    return status == STATUS_INVALID_INFO_CLASS || status == STATUS_INVALID_PARAMETER ||
           status == STATUS_NOT_SUPPORTED || status == STATUS_NOT_IMPLEMENTED ||
           status == STATUS_INVALID_DEVICE_REQUEST;
}

/* ---- What we remember about handles ---- */

/*
 * One bit for each handle. Cleared when a file is opened under this handle, so it does
 * not matter that we do not see it being closed. Handles are small multiples of 4;
 * with a very large one an action can be reported twice, but never go missing.
 */
#define TRACKED 65536

static volatile LONG listed[TRACKED / 32];  /* its entries have been reported */
static volatile LONG written[TRACKED / 32]; /* opened for writing, as was reported */

/* Returns true if the bit was not set before. */
static bool mark(volatile LONG *bits, HANDLE file) {
    size_t n = (uintptr_t)file / 4;
    if (n >= TRACKED) return true;
    return !(InterlockedOr(&bits[n / 32], (LONG)(1u << n % 32)) & (LONG)(1u << n % 32));
}

static void forget(HANDLE file) {
    size_t n = (uintptr_t)file / 4;
    if (n >= TRACKED) return;
    LONG mask = (LONG)(1u << n % 32);
    if (listed[n / 32] & mask) InterlockedAnd(&listed[n / 32], ~mask);
    if (written[n / 32] & mask) InterlockedAnd(&written[n / 32], ~mask);
}

/* ---- Opening and creating ---- */

typedef struct opening {
    ACCESS_MASK access;
    ULONG disposition;
    ULONG options;
    NTSTATUS status;
    HANDLE file;      /* if it worked */
    ULONG_PTR action; /* FILE_OPENED, FILE_CREATED, ... if it worked */
    bool searches;    /* it may be FindFirstFile, which uses NtOpenFile */
} opening;

static bool is_directory(HANDLE file) {
    IO_STATUS_BLOCK io;
    FILE_STANDARD_INFO info;
    return NT_SUCCESS(
               rt_nt.query_information(file, &io, &info, sizeof info, RT_INFO_STANDARD)) &&
           info.Directory;
}

/*
 * Files are deleted and renamed through a handle. If there is a handle, wait for what is
 * done with it. If not, this was the attempt.
 */
static void report_change_failed(rt_paths *p, const opening *o) {
    const wchar_t *to = NtCurrentTeb()->TlsSlots[rt_move_slot];
    if (to) {
        rt_utf8(p->first, p->wide, p->length);
        DWORD n = GetFullPathNameW(to, RT_PATH_UNITS, p->object.text, NULL);
        UNICODE_STRING name;
        name.Buffer = p->object.text;
        name.Length = name.MaximumLength = (USHORT)(n * sizeof(wchar_t));
        if (n && n < RT_PATH_UNITS && rt_path_of_dos_name(p, &name)) {
            rt_utf8(p->second, p->wide, p->length);
            rt_file_event(rt_log_now(), RT_FILE_RENAME, rt_result_from(o->status), p->first,
                          p->second, RT_EXISTED_UNKNOWN);
        }
        return;
    }
    /* This is how DeleteFile begins. If it may not, it asks for less and tries again. */
    if (o->access == (DELETE | FILE_READ_ATTRIBUTES) && o->status == STATUS_ACCESS_DENIED) return;
    /* It cannot follow the file of a unix socket like a link, and then takes the file itself. */
    if (o->status == STATUS_IO_REPARSE_TAG_NOT_HANDLED) return;
    report(p, RT_FILE_DELETE, o->status);
}

static void report_directory(rt_paths *p, const opening *o) {
    bool ok = NT_SUCCESS(o->status);
    if (ok ? o->action == FILE_CREATED : o->disposition != FILE_OPEN) {
        report(p, RT_FILE_MKDIR, o->status);
    } else if (o->access & LISTS) {
        /*
         * FindFirstFile opens the directory even if it is asked for a single file. So wait until
         * the entries are read. Everybody else has opened it to read it.
         */
        if (!ok || (!o->searches && mark(listed, o->file))) report(p, RT_FILE_LIST, o->status);
    } else if (o->access & DELETE) {
        if (!ok) report_change_failed(p, o);
    } else {
        report(p, RT_FILE_PROBE, o->status);
    }
}

static void report_file(rt_paths *p, const opening *o) {
    bool ok = NT_SUCCESS(o->status);
    bool changes = ok ? o->action != FILE_OPENED
                      : o->disposition != FILE_OPEN && o->disposition != FILE_OPEN_IF;
    if (o->access == LOADER_ACCESS && o->disposition == FILE_OPEN) {
        /* If it is open, wait: the loader tells us when the library is in place. */
        if (!ok) report(p, RT_FILE_LOAD, o->status);
        return;
    }
    bool reads = (o->access & READS) != 0, writes = (o->access & WRITES) || changes;
    /* CopyFile asks for every right to the new file, but there is nothing in it to read. */
    if (changes && o->access & DELETE) reads = false;
    /* With these a program changes who may do what. If it is open, wait until it does so. */
    if (!ok && !(o->access & DELETE) && o->access & (WRITE_DAC | WRITE_OWNER)) writes = true;
    if (reads || writes) {
        /* One action, so one time. A program that does both mostly means to write. */
        uint64_t time = rt_log_now();
        rt_result result = rt_result_from(o->status);
        rt_existed existed = o->action == FILE_CREATED ? RT_EXISTED_NO : RT_EXISTED_YES;
        rt_utf8(p->first, p->wide, p->length);
        if (writes) rt_file_event(time, RT_FILE_WRITE, result, p->first, NULL, existed);
        if (reads) rt_file_event(time, RT_FILE_READ, result, p->first, NULL, RT_EXISTED_UNKNOWN);
        if (writes && ok) mark(written, o->file);
    }
    if (ok && o->options & FILE_DELETE_ON_CLOSE) {
        report(p, RT_FILE_DELETE, o->status);
    } else if (!reads && !writes) {
        if (!(o->access & DELETE)) {
            report(p, RT_FILE_PROBE, o->status);
        } else if (!ok) {
            report_change_failed(p, o);
        }
    }
}

static void opened(const OBJECT_ATTRIBUTES *name, const opening *o) {
    bool ok = NT_SUCCESS(o->status);
    if (ok) forget(o->file);
    if (o->status == STATUS_ACCESS_VIOLATION || o->status == STATUS_INVALID_PARAMETER) return;
    rt_paths *p = rt_paths_take();
    if (!p) return;
    __try {
        /* The name can be a number, or missing: then it is the same file as RootDirectory. */
        bool nameless = o->options & FILE_OPEN_BY_FILE_ID ||
                        (name && name->RootDirectory &&
                         (!name->ObjectName || !name->ObjectName->Length));
        bool known = nameless ? ok && rt_path_of_handle(p, o->file) : rt_path_of_name(p, name);
        if (known && ok && p->redirected) known = rt_path_of_handle(p, o->file);
        if (known) {
            bool directory = (o->options & FILE_DIRECTORY_FILE) != 0;
            if (ok && !directory && !(o->options & FILE_NON_DIRECTORY_FILE) &&
                o->access & (READS | WRITES | DELETE)) {
                directory = is_directory(o->file);
            }
            if (directory) {
                report_directory(p, o);
            } else {
                report_file(p, o);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        /* The program changed or freed the name in the meantime. */
    }
    rt_paths_give(p);
}

static NTSTATUS NTAPI on_create_file(HANDLE *file, ACCESS_MASK access, OBJECT_ATTRIBUTES *name,
                                     IO_STATUS_BLOCK *io, LARGE_INTEGER *size, ULONG attributes,
                                     ULONG share, ULONG disposition, ULONG options, void *ea,
                                     ULONG ea_size) {
    NTSTATUS status = rt_nt.create_file(file, access, name, io, size, attributes, share,
                                        disposition, options, ea, ea_size);
    if (!rt_quiet()) {
        DWORD error = GetLastError();
        opening o = {access, disposition, options, status, NULL, FILE_OPENED, false};
        if (NT_SUCCESS(status)) {
            o.file = *file;
            o.action = io->Information;
        }
        opened(name, &o);
        SetLastError(error);
    }
    return status;
}

static NTSTATUS NTAPI on_open_file(HANDLE *file, ACCESS_MASK access, OBJECT_ATTRIBUTES *name,
                                   IO_STATUS_BLOCK *io, ULONG share, ULONG options) {
    NTSTATUS status = rt_nt.open_file(file, access, name, io, share, options);
    if (!rt_quiet()) {
        DWORD error = GetLastError();
        opening o = {access, FILE_OPEN, options, status, NULL, FILE_OPENED, true};
        if (NT_SUCCESS(status)) o.file = *file;
        opened(name, &o);
        SetLastError(error);
    }
    return status;
}

/* ---- Asking about a file by name ---- */

static void named(const OBJECT_ATTRIBUTES *name, rt_file_op op, NTSTATUS status) {
    if (rt_quiet() || status == STATUS_ACCESS_VIOLATION || not_supported(status)) return;
    DWORD error = GetLastError();
    rt_paths *p = rt_paths_take();
    __try {
        if (p && rt_path_of_name(p, name)) report(p, op, status);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        /* As above. */
    }
    if (p) rt_paths_give(p);
    SetLastError(error);
}

static NTSTATUS NTAPI on_query_attributes(const OBJECT_ATTRIBUTES *name, void *data) {
    NTSTATUS status = rt_nt.query_attributes(name, data);
    named(name, RT_FILE_PROBE, status);
    return status;
}

static NTSTATUS NTAPI on_query_full_attributes(const OBJECT_ATTRIBUTES *name, void *data) {
    NTSTATUS status = rt_nt.query_full_attributes(name, data);
    named(name, RT_FILE_PROBE, status);
    return status;
}

static NTSTATUS NTAPI on_query_by_name(const OBJECT_ATTRIBUTES *name, IO_STATUS_BLOCK *io,
                                       void *data, ULONG size, int class) {
    NTSTATUS status = rt_nt.query_by_name(name, io, data, size, class);
    named(name, RT_FILE_PROBE, status);
    return status;
}

static NTSTATUS NTAPI on_delete_file(OBJECT_ATTRIBUTES *name) {
    NTSTATUS status = rt_nt.delete_file(name);
    named(name, RT_FILE_DELETE, status);
    return status;
}

/* ---- Reading a directory ---- */

static bool has_wildcard(const UNICODE_STRING *pattern) {
    for (size_t i = 0; i < pattern->Length / sizeof(wchar_t); i++) {
        if (wcschr(L"*?<>\"", pattern->Buffer[i])) return true;
    }
    return false;
}

/*
 * FindFirstFile with a plain name is a common way to look at a single file, so that
 * counts as checking the file and not as listing its directory.
 */
static void queried(HANDLE directory, const UNICODE_STRING *pattern, NTSTATUS status) {
    if (rt_quiet() || status == STATUS_ACCESS_VIOLATION || not_supported(status)) return;
    DWORD error = GetLastError();
    rt_paths *p = NULL;
    __try {
        bool single = pattern && pattern->Length && !has_wildcard(pattern);
        if ((mark(listed, directory) || single) && (p = rt_paths_take()) != NULL &&
            rt_path_of_handle(p, directory)) {
            if (single) {
                if (rt_path_append(p, pattern->Buffer, pattern->Length / sizeof(wchar_t))) {
                    report(p, RT_FILE_PROBE, status);
                }
            } else {
                bool empty = status == STATUS_NO_SUCH_FILE || status == STATUS_NO_MORE_FILES ||
                             status == STATUS_BUFFER_OVERFLOW;
                report(p, RT_FILE_LIST, empty ? STATUS_SUCCESS : status);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        /* As above. */
    }
    if (p) rt_paths_give(p);
    SetLastError(error);
}

static NTSTATUS NTAPI on_query_directory(HANDLE file, HANDLE event, void *apc, void *apc_context,
                                         IO_STATUS_BLOCK *io, void *data, ULONG size, int class,
                                         BOOLEAN single, UNICODE_STRING *pattern,
                                         BOOLEAN restart) {
    NTSTATUS status = rt_nt.query_directory(file, event, apc, apc_context, io, data, size, class,
                                            single, pattern, restart);
    queried(file, pattern, status);
    return status;
}

static NTSTATUS NTAPI on_query_directory_ex(HANDLE file, HANDLE event, void *apc,
                                            void *apc_context, IO_STATUS_BLOCK *io, void *data,
                                            ULONG size, int class, ULONG flags,
                                            UNICODE_STRING *pattern) {
    NTSTATUS status = rt_nt.query_directory_ex(file, event, apc, apc_context, io, data, size,
                                               class, flags, pattern);
    queried(file, pattern, status);
    return status;
}

/* ---- Changing a file through its handle ---- */

/* The new name is complete, or relative to a directory, or stands for the same directory. */
static bool new_path(rt_paths *p, const FILE_RENAME_INFO *info, ULONG size) {
    size_t start = offsetof(FILE_RENAME_INFO, FileName);
    if (size < start || info->FileNameLength > size - start) return false;
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES attributes;
    name.Buffer = (wchar_t *)info->FileName;
    name.Length = name.MaximumLength = (USHORT)info->FileNameLength;
    if (!name.Length || name.Buffer[0] == L':') return false; /* renames a stream of the file */
    if (info->RootDirectory || name.Buffer[0] == L'\\') {
        InitializeObjectAttributes(&attributes, &name, 0, info->RootDirectory, NULL);
        return rt_path_of_name(p, &attributes);
    }
    while (p->length && p->wide[p->length - 1] != L'\\') p->length--;
    return rt_path_append(p, name.Buffer, name.Length / sizeof(wchar_t));
}

/* Attributes of 0 and times of 0 or -1 mean "leave it". */
static bool changes_nothing(const FILE_BASIC_INFO *info) {
    const LARGE_INTEGER *times[] = {&info->CreationTime, &info->LastAccessTime,
                                    &info->LastWriteTime, &info->ChangeTime};
    for (int i = 0; i < 4; i++) {
        if (times[i]->QuadPart != 0 && times[i]->QuadPart != -1) return false;
    }
    return info->FileAttributes == 0;
}

/*
 * Runs the original with the path taken before, because afterwards the handle has
 * another name or none.
 */
static NTSTATUS change(HANDLE file, IO_STATUS_BLOCK *io, void *data, ULONG size, int class) {
    rt_paths *p = rt_paths_take();
    bool known = false, renames = false, links = false;
    rt_file_op op = RT_FILE_WRITE;
    rt_existed existed = RT_EXISTED_YES;

    __try {
        switch (class) {
        case RT_INFO_BASIC:
            known = size >= sizeof(FILE_BASIC_INFO) && !changes_nothing(data);
            break;
        case RT_INFO_DISPOSITION:
            op = RT_FILE_DELETE;
            known = size >= sizeof(BOOLEAN) && *(BOOLEAN *)data;
            break;
        case RT_INFO_DISPOSITION_EX:
            op = RT_FILE_DELETE;
            known = size >= sizeof(ULONG) && *(ULONG *)data & FILE_DISPOSITION_FLAG_DELETE;
            break;
        case RT_INFO_SHORT_NAME:
            known = true;
            break;
        case RT_INFO_LINK:
        case RT_INFO_LINK_BYPASS:
        case RT_INFO_LINK_EX:
        case RT_INFO_LINK_EX_BYPASS:
            known = links = true;
            break;
        default:
            known = renames = true;
            op = RT_FILE_RENAME;
        }
        known = known && p && rt_path_of_handle(p, file);
        if (known && (renames || links)) {
            rt_utf8(p->first, p->wide, p->length);
            known = new_path(p, data, size);
            /* The first byte says whether the new name may be in use. */
            existed = known && *(const BYTE *)data ? rt_path_look(p) : RT_EXISTED_NO;
            rt_utf8(p->second, p->wide, p->length);
            /* A new spelling of the same name finds the file itself. */
            if (_stricmp(p->first, p->second) == 0) existed = RT_EXISTED_NO;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        known = false;
    }

    NTSTATUS status = rt_nt.set_information(file, io, data, size, class);
    if (known && !not_supported(status)) {
        if (renames) {
            rt_file_event(rt_log_now(), op, rt_result_from(status), p->first, p->second, existed);
        } else if (op == RT_FILE_DELETE) {
            report(p, op, status);
        } else if (class != RT_INFO_BASIC || (NT_SUCCESS(status) && mark(written, file))) {
            report_write(p, status, existed);
        }
    }
    if (p) rt_paths_give(p);
    return status;
}

static NTSTATUS NTAPI on_set_information(HANDLE file, IO_STATUS_BLOCK *io, void *data, ULONG size,
                                         int class) {
    switch (class) {
    case RT_INFO_BASIC:
    case RT_INFO_DISPOSITION:
    case RT_INFO_DISPOSITION_EX:
    case RT_INFO_SHORT_NAME:
    case RT_INFO_LINK:
    case RT_INFO_LINK_BYPASS:
    case RT_INFO_LINK_EX:
    case RT_INFO_LINK_EX_BYPASS:
    case RT_INFO_RENAME:
    case RT_INFO_RENAME_BYPASS:
    case RT_INFO_RENAME_EX:
    case RT_INFO_RENAME_EX_BYPASS:
        break;
    default:
        return rt_nt.set_information(file, io, data, size, class);
    }
    if (rt_quiet()) return rt_nt.set_information(file, io, data, size, class);
    DWORD error = GetLastError();
    NTSTATUS status = change(file, io, data, size, class);
    SetLastError(error);
    return status;
}

static bool is_file(HANDLE object) {
    union {
        PUBLIC_OBJECT_TYPE_INFORMATION type; /* followed by its name */
        char space[256];
    } u;
    return NT_SUCCESS(
               rt_nt.query_object(object, ObjectTypeInformation, &u, sizeof u, NULL)) &&
           u.type.TypeName.Length == 4 * sizeof(wchar_t) &&
           rt_starts_with(u.type.TypeName.Buffer, 4, L"file");
}

/* The owner and the permissions of anything, not only of files. */
static NTSTATUS NTAPI on_set_security(HANDLE object, SECURITY_INFORMATION what, void *descriptor) {
    NTSTATUS status = rt_nt.set_security(object, what, descriptor);
    if (!NT_SUCCESS(status) || rt_quiet() || !is_file(object)) return status;
    DWORD error = GetLastError();
    rt_paths *p = rt_paths_take();
    if (p && rt_path_of_handle(p, object) && mark(written, object)) {
        report_write(p, status, RT_EXISTED_YES);
    }
    if (p) rt_paths_give(p);
    SetLastError(error);
    return status;
}

/* ---- MoveFile ---- */

/*
 * Which of these three does the work differs between versions of Windows. The others
 * call it, so it does no harm to be in all of them.
 */
static BOOL(WINAPI *move_file_ex)(const wchar_t *from, const wchar_t *to, DWORD flags);
static BOOL(WINAPI *move_file_with_progress)(const wchar_t *from, const wchar_t *to,
                                             LPPROGRESS_ROUTINE progress, void *context,
                                             DWORD flags);
static BOOL(WINAPI *move_file_transacted)(const wchar_t *from, const wchar_t *to,
                                          LPPROGRESS_ROUTINE progress, void *context, DWORD flags,
                                          HANDLE transaction);

static void *begin_move(const wchar_t *to) {
    void **slot = &NtCurrentTeb()->TlsSlots[rt_move_slot], *old = *slot;
    *slot = (void *)to;
    return old;
}

static BOOL end_move(BOOL result, void *old) {
    NtCurrentTeb()->TlsSlots[rt_move_slot] = old;
    return result;
}

static BOOL WINAPI on_move_file_ex(const wchar_t *from, const wchar_t *to, DWORD flags) {
    void *old = begin_move(to);
    return end_move(move_file_ex(from, to, flags), old);
}

static BOOL WINAPI on_move_file_with_progress(const wchar_t *from, const wchar_t *to,
                                              LPPROGRESS_ROUTINE progress, void *context,
                                              DWORD flags) {
    void *old = begin_move(to);
    return end_move(move_file_with_progress(from, to, progress, context, flags), old);
}

static BOOL WINAPI on_move_file_transacted(const wchar_t *from, const wchar_t *to,
                                           LPPROGRESS_ROUTINE progress, void *context, DWORD flags,
                                           HANDLE transaction) {
    void *old = begin_move(to);
    return end_move(move_file_transacted(from, to, progress, context, flags, transaction), old);
}

/* ---- */

static void find(HMODULE module, const char *name, void *function) {
    FARPROC found = GetProcAddress(module, name);
    CopyMemory(function, &found, sizeof found);
}

static LONG attach(void *original, void *hook) {
    void **function = original;
    return *function ? DetourAttach(function, hook) : NO_ERROR;
}

LONG rt_files_attach(void) {
    LONG error = attach(&rt_nt.create_file, on_create_file);
    if (!error) error = attach(&rt_nt.open_file, on_open_file);
    if (!error) error = attach(&rt_nt.query_attributes, on_query_attributes);
    if (!error) error = attach(&rt_nt.query_full_attributes, on_query_full_attributes);
    if (!error) error = attach(&rt_nt.query_by_name, on_query_by_name);
    if (!error) error = attach(&rt_nt.query_directory, on_query_directory);
    if (!error) error = attach(&rt_nt.query_directory_ex, on_query_directory_ex);
    if (!error) error = attach(&rt_nt.set_information, on_set_information);
    if (!error) error = attach(&rt_nt.delete_file, on_delete_file);
    if (!error) error = attach(&rt_nt.set_security, on_set_security);

    HMODULE base = GetModuleHandleW(L"kernelbase.dll");
    if (error || !base) return error;
    find(base, "MoveFileExW", &move_file_ex);
    find(base, "MoveFileWithProgressW", &move_file_with_progress);
    find(base, "MoveFileWithProgressTransactedW", &move_file_transacted);
    error = attach(&move_file_ex, on_move_file_ex);
    if (!error) error = attach(&move_file_with_progress, on_move_file_with_progress);
    if (!error) error = attach(&move_file_transacted, on_move_file_transacted);
    return error;
}
