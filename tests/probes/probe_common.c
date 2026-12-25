#include "probe.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_ARGUMENTS 16

void broken(const char *why) {
    fprintf(stderr, "probe is broken: %s\n", why);
    exit(PROBE_BROKEN);
}

void want(outcome wanted, outcome got, const char *call) {
    static const char *const names[] = {"done", "missing", "denied", "other error"};
    if (got == wanted) return;
    fprintf(stderr, "probe is broken: %s was \"%s\" instead of \"%s\"\n", call, names[got],
            names[wanted]);
    exit(PROBE_BROKEN);
}

static outcome from_errno(void) {
    if (errno == ENOENT) return MISSING;
    if (errno == EACCES || errno == EPERM) return DENIED;
    return OTHER_ERROR;
}

static FILE *open_stream(const char *path, const char *mode);

outcome read_file(const char *path) {
    char buffer[256];
    FILE *f = open_stream(path, "rb");
    if (!f) return from_errno();
    while (fread(buffer, 1, sizeof buffer, f) == sizeof buffer) {
    }
    bool failed = ferror(f) != 0;
    fclose(f);
    return failed ? OTHER_ERROR : DONE;
}

outcome write_file(const char *path, const char *mode) {
    FILE *f = open_stream(path, mode);
    if (!f) return from_errno();
    fputs("written by a probe\n", f);
    return fclose(f) == 0 ? DONE : OTHER_ERROR;
}

const char *sibling(const char *self, const char *name) {
    static char path[4096];
    size_t directory = strlen(self);
    while (directory > 0 && self[directory - 1] != '/' && self[directory - 1] != '\\') directory--;
    if (directory == 0) broken("it was not started with its full path");
#ifdef _WIN32
    const char *suffix = strchr(name, '.') ? "" : ".exe";
#else
    const char *suffix = "";
#endif
    int n = snprintf(path, sizeof path, "%.*s%s%s", (int)directory, self, name, suffix);
    if (n < 0 || (size_t)n >= sizeof path) broken("the path is too long");
    return path;
}

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define MAX_TEXT 8192

static const wchar_t *wide(const char *text, wchar_t *out) {
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, out, MAX_TEXT)) {
        broken("a name is not valid UTF-8");
    }
    return out;
}

static outcome from_system(BOOL ok) {
    if (ok) return DONE;
    switch (GetLastError()) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
        return MISSING;
    case ERROR_ACCESS_DENIED:
        return DENIED;
    default:
        return OTHER_ERROR;
    }
}

static FILE *open_stream(const char *path, const char *mode) {
    wchar_t name[MAX_TEXT], how[MAX_TEXT];
    return _wfopen(wide(path, name), wide(mode, how));
}

outcome check_path(const char *path) {
    wchar_t name[MAX_TEXT];
    WIN32_FILE_ATTRIBUTE_DATA data;
    return from_system(GetFileAttributesExW(wide(path, name), GetFileExInfoStandard, &data));
}

outcome list_directory(const char *path) {
    char pattern[MAX_TEXT];
    wchar_t name[MAX_TEXT];
    WIN32_FIND_DATAW entry;
    snprintf(pattern, sizeof pattern, "%s\\*", path);
    HANDLE search = FindFirstFileW(wide(pattern, name), &entry);
    if (search == INVALID_HANDLE_VALUE) return from_system(FALSE);
    while (FindNextFileW(search, &entry)) {
    }
    FindClose(search);
    return DONE;
}

outcome make_directory(const char *path) {
    wchar_t name[MAX_TEXT];
    return from_system(CreateDirectoryW(wide(path, name), NULL));
}

outcome change_directory(const char *path) {
    wchar_t name[MAX_TEXT];
    return from_system(SetCurrentDirectoryW(wide(path, name)));
}

outcome rename_path(const char *from, const char *to) {
    wchar_t old_name[MAX_TEXT], new_name[MAX_TEXT];
    return from_system(
        MoveFileExW(wide(from, old_name), wide(to, new_name), MOVEFILE_REPLACE_EXISTING));
}

outcome delete_file(const char *path) {
    wchar_t name[MAX_TEXT];
    return from_system(DeleteFileW(wide(path, name)));
}

outcome delete_directory(const char *path) {
    wchar_t name[MAX_TEXT];
    return from_system(RemoveDirectoryW(wide(path, name)));
}

static void put(char *line, size_t *n, char c) {
    if (*n + 1 >= MAX_TEXT) broken("the command line is too long");
    line[(*n)++] = c;
    line[*n] = '\0';
}

/* Quotes so that the C runtime of the started program gets the argument back. */
static void add_argument(char *line, size_t *n, const char *argument) {
    size_t backslashes = 0;
    if (*n) put(line, n, ' ');
    put(line, n, '"');
    for (const char *p = argument;; p++) {
        if (*p == '\\') {
            backslashes++;
            continue;
        }
        size_t count = *p == '"' ? backslashes * 2 + 1 : *p ? backslashes : backslashes * 2;
        while (count--) put(line, n, '\\');
        backslashes = 0;
        if (!*p) break;
        put(line, n, *p);
    }
    put(line, n, '"');
}

static int start_with(const char *program, const char *const *arguments, void *environment) {
    char line[MAX_TEXT];
    wchar_t name[MAX_TEXT], command[MAX_TEXT];
    size_t n = 0;
    STARTUPINFOW startup = {sizeof startup};
    PROCESS_INFORMATION process;
    DWORD code;
    add_argument(line, &n, program);
    for (size_t i = 0; arguments[i]; i++) add_argument(line, &n, arguments[i]);
    wide(line, command);
    if (!CreateProcessW(wide(program, name), command, NULL, NULL, TRUE,
                        environment ? CREATE_UNICODE_ENVIRONMENT : 0, environment, NULL, &startup,
                        &process)) {
        return -1;
    }
    WaitForSingleObject(process.hProcess, INFINITE);
    if (!GetExitCodeProcess(process.hProcess, &code)) broken("no exit code");
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return (int)code;
}

int start(const char *program, const char *const *arguments) {
    return start_with(program, arguments, NULL);
}

int start_without_environment(const char *program, const char *const *arguments) {
    wchar_t nothing[2] = {0, 0};
    return start_with(program, arguments, nothing);
}

#else

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static outcome from_system(int result) {
    return result == 0 ? DONE : from_errno();
}

static FILE *open_stream(const char *path, const char *mode) {
    return fopen(path, mode);
}

outcome check_path(const char *path) {
    struct stat info;
    return from_system(stat(path, &info));
}

outcome list_directory(const char *path) {
    DIR *directory = opendir(path);
    if (!directory) return from_errno();
    while (readdir(directory)) {
    }
    closedir(directory);
    return DONE;
}

outcome make_directory(const char *path) {
    return from_system(mkdir(path, 0777));
}

outcome change_directory(const char *path) {
    return from_system(chdir(path));
}

outcome rename_path(const char *from, const char *to) {
    return from_system(rename(from, to));
}

outcome delete_file(const char *path) {
    return from_system(unlink(path));
}

outcome delete_directory(const char *path) {
    return from_system(rmdir(path));
}

static int start_with(const char *program, const char *const *arguments, char **environment) {
    char *argv[MAX_ARGUMENTS + 2] = {(char *)program};
    int failure[2], status, error = 0;
    for (size_t i = 0; arguments[i]; i++) {
        if (i == MAX_ARGUMENTS) broken("too many arguments");
        argv[i + 1] = (char *)arguments[i];
    }
    /* The pipe closes by itself when exec succeeds; otherwise it carries errno. */
    if (pipe(failure) != 0) broken("no pipe");
    pid_t child = fork();
    if (child < 0) broken("fork failed");
    if (child == 0) {
        close(failure[0]);
        if (fcntl(failure[1], F_SETFD, FD_CLOEXEC) == 0) {
            if (environment) execve(program, argv, environment);
            else execv(program, argv);
        }
        error = errno;
        if (write(failure[1], &error, sizeof error) < 0) _exit(126);
        _exit(127);
    }
    close(failure[1]);
    bool started = read(failure[0], &error, sizeof error) == 0;
    close(failure[0]);
    if (waitpid(child, &status, 0) != child) broken("waitpid failed");
    if (!started) return -1;
    return WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status);
}

int start(const char *program, const char *const *arguments) {
    return start_with(program, arguments, NULL);
}

int start_without_environment(const char *program, const char *const *arguments) {
    char *nothing[] = {NULL};
    return start_with(program, arguments, nothing);
}

#endif
