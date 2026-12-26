#include "platform.h"

#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>

const char *rt_os_name(void) {
    return "windows";
}

const char *rt_arch_name(void) {
#if defined(_M_ARM64)
    return "arm64";
#elif defined(_M_X64) || defined(__x86_64__)
    return "x86_64";
#else
    return "other";
#endif
}

/* ---- Strings ---- */

#define MAX_LONG_PATH 32768

static char *to_utf8(const wchar_t *wide) {
    int n = WideCharToMultiByte(CP_UTF8, 0, wide, -1, NULL, 0, NULL, NULL);
    char *text = n > 0 ? malloc((size_t)n) : NULL;
    if (text) WideCharToMultiByte(CP_UTF8, 0, wide, -1, text, n, NULL, NULL);
    return text;
}

static wchar_t *to_wide(const char *text) {
    int n = MultiByteToWideChar(CP_UTF8, 0, text, -1, NULL, 0);
    wchar_t *wide = n > 0 ? malloc((size_t)n * sizeof *wide) : NULL;
    if (wide) MultiByteToWideChar(CP_UTF8, 0, text, -1, wide, n);
    return wide;
}

/* Returns `a` followed by `b`. */
static wchar_t *join(const wchar_t *a, const wchar_t *b) {
    size_t n = wcslen(a) + wcslen(b) + 1;
    wchar_t *both = malloc(n * sizeof *both);
    if (both) {
        wcscpy(both, a);
        wcscat(both, b);
    }
    return both;
}

static rt_status fail_with_code(rt_error *err, const char *what, DWORD code) {
    char reason[160] = "";
    DWORD n = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, code,
                             0, reason, sizeof reason, NULL);
    while (n > 0 && (reason[n - 1] == '\n' || reason[n - 1] == '\r')) reason[--n] = '\0';
    return rt_fail(err, RT_ERR_IO, 0, "%s: %s", what, n ? reason : "unknown error");
}

/* Windows shows them only to the same user and to administrators. */
char **rt_take_arguments(int argc, char **argv) {
    (void)argc;
    return argv;
}

/* ---- Directories ---- */

char *rt_current_directory(void) {
    wchar_t *path = malloc(MAX_LONG_PATH * sizeof *path);
    DWORD n = path ? GetCurrentDirectoryW(MAX_LONG_PATH, path) : 0;
    char *text = n > 0 && n < MAX_LONG_PATH ? to_utf8(path) : NULL;
    free(path);
    return text;
}

static void add_wide(rt_paths *paths, rt_place place, const wchar_t *directory) {
    char *text = to_utf8(directory);
    if (text) rt_paths_add(paths, place, text);
    free(text);
}

/* %TEMP% is often a short name such as C:\Users\RUNNER~1, and programs report either. */
static void add_place(rt_paths *paths, rt_place place, const wchar_t *directory) {
    wchar_t *other = malloc(MAX_LONG_PATH * sizeof *other);
    if (directory[0] && other) {
        add_wide(paths, place, directory);
        DWORD n = GetLongPathNameW(directory, other, MAX_LONG_PATH);
        if (n > 0 && n < MAX_LONG_PATH && _wcsicmp(other, directory) != 0) {
            add_wide(paths, place, other);
        }
        HANDLE h = CreateFileW(directory, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            n = GetFinalPathNameByHandleW(h, other, MAX_LONG_PATH, FILE_NAME_NORMALIZED);
            if (n > 0 && n < MAX_LONG_PATH) add_wide(paths, place, other);
            CloseHandle(h);
        }
    }
    free(other);
}

void rt_find_places(rt_paths *paths) {
    wchar_t *path = malloc(MAX_LONG_PATH * sizeof *path);
    paths->style = RT_PATHS_WINDOWS;
    if (!path) return;
    DWORD n = GetCurrentDirectoryW(MAX_LONG_PATH, path);
    if (n > 0 && n < MAX_LONG_PATH) add_place(paths, RT_PLACE_PROJECT, path);
    n = GetEnvironmentVariableW(L"USERPROFILE", path, MAX_LONG_PATH);
    if (n > 0 && n < MAX_LONG_PATH) add_place(paths, RT_PLACE_HOME, path);
    n = GetTempPathW(MAX_LONG_PATH, path);
    if (n > 0 && n < MAX_LONG_PATH) add_place(paths, RT_PLACE_TMP, path);
    free(path);
}

char *rt_library_directory(void) {
    char *result = NULL;
    wchar_t *path = malloc(MAX_LONG_PATH * sizeof *path);
    DWORD n = path ? GetModuleFileNameW(NULL, path, MAX_LONG_PATH) : 0;
    if (n > 0 && n < MAX_LONG_PATH) {
        for (int i = 0; i < 2; i++) { /* the program, then bin */
            wchar_t *slash = wcsrchr(path, L'\\');
            if (slash) *slash = L'\0';
        }
        wchar_t *directory = join(path, L"\\lib\\runtell");
        if (directory) result = to_utf8(directory);
        free(directory);
    }
    free(path);
    return result;
}

/* ---- Files for the owner only ---- */

typedef union user_token {
    TOKEN_USER user;
    char space[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
} user_token;

static bool get_user(user_token *out) {
    HANDLE token;
    DWORD size;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    BOOL ok = GetTokenInformation(token, TokenUser, out, sizeof *out, &size);
    CloseHandle(token);
    return ok != 0;
}

/*
 * Permissions that name just the current user. Inherited ones are cut off. Returns false
 * if that is impossible; otherwise the caller frees attributes->lpSecurityDescriptor.
 */
static bool only_for_me(SECURITY_ATTRIBUTES *attributes) {
    user_token user;
    wchar_t *sid = NULL;
    wchar_t rules[512];
    memset(attributes, 0, sizeof *attributes);
    attributes->nLength = sizeof *attributes;
    if (!get_user(&user) || !ConvertSidToStringSidW(user.user.User.Sid, &sid)) return false;
    /*
     * O: = the owner, for an administrator it would be the group otherwise. D:P = nothing
     * inherited, OICI = files and directories inside get the same.
     */
    swprintf(rules, sizeof rules / sizeof *rules, L"O:%lsD:P(A;OICI;FA;;;%ls)", sid, sid);
    LocalFree(sid);
    return ConvertStringSecurityDescriptorToSecurityDescriptorW(
               rules, SDDL_REVISION_1, &attributes->lpSecurityDescriptor, NULL) != 0;
}

/* A name that nobody else uses. Creating it still has to fail if it exists. */
static void unique_name(wchar_t *out, size_t size, const wchar_t *prefix) {
    static unsigned counter;
    LARGE_INTEGER ticks;
    QueryPerformanceCounter(&ticks);
    swprintf(out, size, L"%ls%lx-%llx", prefix, GetCurrentProcessId(),
             (unsigned long long)ticks.QuadPart + counter++);
}

/* ---- Session directory and signals ---- */

/*
 * Ctrl+C reaches the command as well, so we only wait for it to end. When the console
 * closes, Windows ends us as soon as this returns, so it does not: that leaves a few
 * seconds to clean up.
 */
static BOOL WINAPI on_console_event(DWORD event) {
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT) Sleep(INFINITE);
    return TRUE;
}

void rt_hold_signals(void) {
    SetConsoleCtrlHandler(on_console_event, TRUE);
}

static const wchar_t session_prefix[] = L"runtell-";

static void remove_tree(const wchar_t *directory) {
    WIN32_FIND_DATAW found;
    wchar_t *pattern = join(directory, L"\\*");
    HANDLE h = pattern ? FindFirstFileW(pattern, &found) : INVALID_HANDLE_VALUE;
    free(pattern);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(found.cFileName, L".") == 0 || wcscmp(found.cFileName, L"..") == 0) continue;
            wchar_t *parent = join(directory, L"\\");
            wchar_t *path = parent ? join(parent, found.cFileName) : NULL;
            bool is_directory = (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            bool is_link = (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
            if (path && is_directory && !is_link) remove_tree(path);
            else if (path && is_directory) RemoveDirectoryW(path);
            else if (path) DeleteFileW(path);
            free(path);
            free(parent);
        } while (FindNextFileW(h, &found));
        FindClose(h);
    }
    RemoveDirectoryW(directory);
}

static const wchar_t files_name[] = L"\\session";
static const wchar_t lock_name[] = L"\\runtell.lock";
static const char lock_text[] = "This directory belongs to a Runtell that is running.\r\n";

static bool is_gone(const wchar_t *path) {
    return GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES;
}

/* ---- What killed runs have left ---- */

/* A budget for all of it, so that a slow disk or a crowded directory delays nobody. */
#define CLEANING_MS 50

/* "runtell-1a2b-3c4d5e", see unique_name. */
static bool is_session_name(const wchar_t *name) {
    size_t prefix = wcslen(session_prefix);
    if (wcsncmp(name, session_prefix, prefix) != 0) return false;
    size_t process = wcsspn(name + prefix, L"0123456789abcdef");
    const wchar_t *rest = name + prefix + process;
    if (process == 0 || process > 8 || *rest != L'-') return false;
    size_t ticks = wcsspn(rest + 1, L"0123456789abcdef");
    return ticks > 0 && ticks <= 16 && !rest[1 + ticks];
}

static bool is_mine(const wchar_t *path) {
    user_token user;
    PSECURITY_DESCRIPTOR descriptor = NULL;
    PSID owner = NULL;
    if (!get_user(&user)) return false;
    DWORD code = GetNamedSecurityInfoW(path, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &owner,
                                       NULL, NULL, NULL, &descriptor);
    bool mine = code == ERROR_SUCCESS && owner && EqualSid(owner, user.user.User.Sid);
    LocalFree(descriptor);
    return mine;
}

/*
 * A living Runtell has its lock file open without sharing it, from the moment the file
 * exists. If we can open it in the same way, its Runtell is gone, and no other one can
 * start cleaning here.
 */
static HANDLE take_lock(const wchar_t *path) {
    char text[sizeof lock_text];
    DWORD n = 0;
    BY_HANDLE_FILE_INFORMATION info;
    HANDLE lock = CreateFileW(path, GENERIC_READ | DELETE, 0, NULL, OPEN_EXISTING,
                              FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (lock == INVALID_HANDLE_VALUE) return lock;
    if (GetFileInformationByHandle(lock, &info) &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) &&
        ReadFile(lock, text, sizeof text, &n, NULL) && n == strlen(lock_text) &&
        memcmp(text, lock_text, n) == 0) {
        return lock;
    }
    CloseHandle(lock);
    return INVALID_HANDLE_VALUE;
}

static void remove_if_left(const wchar_t *path) {
    FILE_DISPOSITION_INFO disposition = {TRUE};
    wchar_t *files = join(path, files_name);
    wchar_t *lock_path = join(path, lock_name);
    HANDLE lock = INVALID_HANDLE_VALUE;
    if (files && lock_path && is_mine(path)) lock = take_lock(lock_path);
    if (lock != INVALID_HANDLE_VALUE) {
        DWORD kind = GetFileAttributesW(files);
        bool directory = kind != INVALID_FILE_ATTRIBUTES && (kind & FILE_ATTRIBUTE_DIRECTORY) &&
                         !(kind & FILE_ATTRIBUTE_REPARSE_POINT);
        if (directory) remove_tree(files);
        /* A program that is still running can keep files. Then the lock stays, too. */
        bool gone = is_gone(files);
        if (gone) {
            SetFileInformationByHandle(lock, FileDispositionInfo, &disposition, sizeof disposition);
        }
        CloseHandle(lock);
        if (gone) RemoveDirectoryW(path);
    }
    free(lock_path);
    free(files);
}

/* `temporary` ends with a backslash. */
static void remove_left_sessions(const wchar_t *temporary) {
    WIN32_FIND_DATAW found;
    ULONGLONG start = GetTickCount64();
    memset(&found, 0, sizeof found);
    wchar_t *pattern = join(temporary, L"runtell-*");
    HANDLE h = pattern ? FindFirstFileW(pattern, &found) : INVALID_HANDLE_VALUE;
    free(pattern);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        bool directory = (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                         !(found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
        wchar_t *path = directory && is_session_name(found.cFileName)
                            ? join(temporary, found.cFileName)
                            : NULL;
        if (path) remove_if_left(path);
        free(path);
    } while (GetTickCount64() - start < CLEANING_MS && FindNextFileW(h, &found));
    FindClose(h);
}

/* ---- The session of this run ---- */

static HANDLE make_lock(const wchar_t *path) {
    const DWORD size = (DWORD)strlen(lock_text);
    DWORD written;
    HANDLE lock = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL,
                              NULL);
    /* If this fails the directory is just never taken for a left one. */
    if (lock != INVALID_HANDLE_VALUE) WriteFile(lock, lock_text, size, &written, NULL);
    return lock;
}

/* Returns 0 or an error code. */
static DWORD make_session(rt_session *session, const wchar_t *path, SECURITY_ATTRIBUTES *mine) {
    if (!CreateDirectoryW(path, mine)) return GetLastError();
    DWORD code = ERROR_NOT_ENOUGH_MEMORY;
    wchar_t *files = join(path, files_name);
    wchar_t *lock_path = join(path, lock_name);
    session->path = to_utf8(path);
    session->directory = files ? to_utf8(files) : NULL;
    if (session->path && session->directory && lock_path) {
        code = CreateDirectoryW(files, NULL) ? 0 : GetLastError();
        if (code == 0) session->lock = (intptr_t)make_lock(lock_path);
    }
    if (code) {
        RemoveDirectoryW(path);
        free(session->directory);
        free(session->path);
    }
    free(lock_path);
    free(files);
    return code;
}

rt_status rt_session_create(rt_session *session, rt_error *err) {
    static const char what[] = "cannot make a temporary directory";
    SECURITY_ATTRIBUTES attributes;
    wchar_t name[64];
    DWORD code = ERROR_NOT_ENOUGH_MEMORY;
    if (!only_for_me(&attributes)) return fail_with_code(err, what, GetLastError());
    wchar_t *temp = malloc(MAX_LONG_PATH * sizeof *temp);
    wchar_t *base = malloc(MAX_LONG_PATH * sizeof *base);
    DWORD n = temp && base ? GetTempPathW(MAX_LONG_PATH, temp) : 0;
    if (n > 0 && n < MAX_LONG_PATH) {
        n = GetLongPathNameW(temp, base, MAX_LONG_PATH);
        const wchar_t *parent = n > 0 && n < MAX_LONG_PATH ? base : temp;
        code = ERROR_ALREADY_EXISTS;
        for (int i = 0; i < 100 && code == ERROR_ALREADY_EXISTS; i++) {
            unique_name(name, sizeof name / sizeof *name, session_prefix);
            wchar_t *path = join(parent, name);
            code = path ? make_session(session, path, &attributes) : ERROR_NOT_ENOUGH_MEMORY;
            free(path);
        }
        if (code == 0) remove_left_sessions(parent);
    } else if (temp && base) {
        code = GetLastError();
    }
    free(base);
    free(temp);
    LocalFree(attributes.lpSecurityDescriptor);
    return code == 0 ? RT_OK : fail_with_code(err, what, code);
}

bool rt_session_remove(rt_session *session) {
    wchar_t *path = to_wide(session->path);
    wchar_t *files = to_wide(session->directory);
    bool gone = false;
    /* A process that has just ended can hold its files for another moment. */
    for (int i = 0; path && files && i < 20 && !gone; i++) {
        if (i) Sleep(25);
        remove_tree(files);
        gone = is_gone(files);
    }
    /* If something is left, the lock stays, so that the next run finds it. */
    if ((HANDLE)session->lock != INVALID_HANDLE_VALUE) CloseHandle((HANDLE)session->lock);
    if (gone) remove_tree(path);
    free(files);
    free(path);
    free(session->directory);
    free(session->path);
    memset(session, 0, sizeof *session);
    return gone;
}

/* ---- The record ---- */

static const char cannot_write[] = "cannot write this file";

static bool read_at(void *file, uint64_t at, void *buffer, size_t size) {
    OVERLAPPED place;
    DWORD n;
    memset(&place, 0, sizeof place);
    place.Offset = (DWORD)at;
    place.OffsetHigh = (DWORD)(at >> 32);
    return ReadFile(file, buffer, (DWORD)size, &n, &place) && n == size;
}

/* Reading one of these would download it. Older headers do not know all of them. */
#define ONLY_IN_THE_CLOUD (FILE_ATTRIBUTE_OFFLINE | 0x00040000 | 0x00400000)

/* Pipes and devices: even asking for their attributes would open them. */
static bool is_device_path(const char *path) {
    return strncmp(path, "\\\\.\\", 4) == 0 || strncmp(path, "//./", 4) == 0;
}

bool rt_measure_file(const char *path, bool whole, uint64_t *size, char *hash) {
    WIN32_FILE_ATTRIBUTE_DATA found;
    if (is_device_path(path)) return false;
    wchar_t *wide = to_wide(path);
    if (!wide) return false;
    bool ok = GetFileAttributesExW(wide, GetFileExInfoStandard, &found) != 0 &&
              !(found.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE |
                                          ONLY_IN_THE_CLOUD));
    if (ok) *size = (uint64_t)found.nFileSizeHigh << 32 | found.nFileSizeLow;
    if (ok && hash) {
        HANDLE file = CreateFileW(wide, GENERIC_READ,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        ok = file != INVALID_HANDLE_VALUE;
        ok = ok && GetFileType(file) == FILE_TYPE_DISK &&
             rt_content_fingerprint(read_at, file, *size, whole, hash);
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    }
    free(wide);
    return ok;
}

void rt_survive_write_errors(void) {
}

static bool identify(const char *path, BY_HANDLE_FILE_INFORMATION *info) {
    wchar_t *wide = is_device_path(path) ? NULL : to_wide(path);
    if (!wide) return false;
    HANDLE h = CreateFileW(wide, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    free(wide);
    if (h == INVALID_HANDLE_VALUE) return false;
    const bool ok = GetFileType(h) == FILE_TYPE_DISK && GetFileInformationByHandle(h, info);
    CloseHandle(h);
    return ok;
}

bool rt_is_same_file(const char *a, const char *b) {
    BY_HANDLE_FILE_INFORMATION x, y;
    return identify(a, &x) && identify(b, &y) && x.dwVolumeSerialNumber == y.dwVolumeSerialNumber &&
           x.nFileIndexHigh == y.nFileIndexHigh && x.nFileIndexLow == y.nFileIndexLow;
}

static void forget(rt_output *o) {
    free(o->path);
    free(o->temporary);
    memset(o, 0, sizeof *o);
}

/* Closes the handle if this fails. */
static FILE *to_file(HANDLE h) {
    int fd = _open_osfhandle((intptr_t)h, _O_BINARY);
    FILE *file = fd >= 0 ? _fdopen(fd, "wb") : NULL;
    if (!file && fd >= 0) _close(fd);
    else if (!file) CloseHandle(h);
    return file;
}

/* A pipe, the console or NUL. Returns NULL for ordinary files. */
static FILE *open_device(const wchar_t *path) {
    HANDLE h = CreateFileW(path, GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    if (GetFileType(h) != FILE_TYPE_DISK) return to_file(h);
    CloseHandle(h);
    return NULL;
}

static char *absolute_path(const wchar_t *path) {
    DWORD n = GetFullPathNameW(path, 0, NULL, NULL);
    wchar_t *full = n > 0 ? malloc(n * sizeof *full) : NULL;
    char *text = full && GetFullPathNameW(path, n, full, NULL) < n ? to_utf8(full) : NULL;
    free(full);
    return text;
}

rt_status rt_output_check(rt_output *o, const char *path, rt_error *err) {
    memset(o, 0, sizeof *o);
    wchar_t *target = to_wide(path);
    if (!target) return rt_fail(err, RT_ERR_IO, 0, "%s: bad file name", cannot_write);
    DWORD kind = GetFileAttributesW(target);
    bool directory = kind != INVALID_FILE_ATTRIBUTES && (kind & FILE_ATTRIBUTE_DIRECTORY);
    if (!directory) o->file = open_device(target);
    /* While the command runs, Runtell can lose the directory that `path` starts from. */
    if (!directory && !o->file) o->path = absolute_path(target);
    free(target);
    if (directory) return rt_fail(err, RT_ERR_IO, 0, "%s: it is a directory", cannot_write);
    if (o->file) return RT_OK;
    if (!o->path) return rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
    rt_status status = rt_output_open(o, err);
    if (status != RT_OK) {
        forget(o);
        return status;
    }
    /* Not kept, or the command would see it. */
    wchar_t *temporary = to_wide(o->temporary);
    fclose(o->file);
    o->file = NULL;
    if (temporary) DeleteFileW(temporary);
    free(temporary);
    return RT_OK;
}

rt_status rt_output_open(rt_output *o, rt_error *err) {
    SECURITY_ATTRIBUTES attributes;
    wchar_t suffix[64];
    DWORD code = ERROR_NOT_ENOUGH_MEMORY;
    if (!o->path) return RT_OK;
    if (!only_for_me(&attributes)) return fail_with_code(err, cannot_write, GetLastError());
    unique_name(suffix, sizeof suffix / sizeof *suffix, L".");
    wchar_t *target = to_wide(o->path);
    wchar_t *temporary = target ? join(target, suffix) : NULL;
    free(o->temporary);
    o->temporary = temporary ? to_utf8(temporary) : NULL;
    if (o->temporary) {
        HANDLE h = CreateFileW(temporary, GENERIC_WRITE, 0, &attributes, CREATE_NEW,
                               FILE_ATTRIBUTE_NORMAL, NULL);
        code = GetLastError();
        if (h != INVALID_HANDLE_VALUE) {
            code = ERROR_NOT_ENOUGH_MEMORY;
            o->file = to_file(h);
            if (!o->file) DeleteFileW(temporary);
        }
    }
    LocalFree(attributes.lpSecurityDescriptor);
    free(temporary);
    free(target);
    return o->file ? RT_OK : fail_with_code(err, cannot_write, code);
}

rt_status rt_output_close(rt_output *o, bool keep, rt_error *err) {
    rt_status status = RT_OK;
    bool opened = o->file != NULL;
    if (opened && fclose(o->file) != 0 && keep) {
        status = rt_fail(err, RT_ERR_IO, 0, "%s: %s", cannot_write, strerror(errno));
    }
    if (opened && o->path) {
        bool kept = false;
        wchar_t *path = to_wide(o->path);
        wchar_t *temporary = to_wide(o->temporary);
        if (keep && status == RT_OK) {
            kept = path && temporary && MoveFileExW(temporary, path, MOVEFILE_REPLACE_EXISTING);
            if (!kept) status = fail_with_code(err, cannot_write, GetLastError());
        }
        if (!kept && temporary) DeleteFileW(temporary);
        free(path);
        free(temporary);
    }
    forget(o);
    return status;
}

/* ---- Terminal ---- */

static UINT old_code_page;

bool rt_terminal_begin(FILE *stream) {
    DWORD mode;
    HANDLE h = (HANDLE)_get_osfhandle(_fileno(stream));
    if (h == INVALID_HANDLE_VALUE || !GetConsoleMode(h, &mode)) return false;
    /* Our output is UTF-8. The setting belongs to the console and outlives us. */
    old_code_page = GetConsoleOutputCP();
    SetConsoleOutputCP(CP_UTF8);
    const char *no_color = getenv("NO_COLOR");
    if (no_color && no_color[0]) return false;
    return (mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING) ||
           SetConsoleMode(h, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
}

void rt_terminal_end(void) {
    if (old_code_page) SetConsoleOutputCP(old_code_page);
    old_code_page = 0;
}
