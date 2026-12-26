/*
 * Runs programs under the Windows observer, through the `observe` tool, and checks the
 * events. Every test has a directory of its own and prints all it saw if it fails.
 *
 * usage: test_windows <test> <observe.exe> <library dir> <probe dir> <scratch dir>
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "runtell/record.h"
#include "text.h"

#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <sddl.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <tlhelp32.h>
#include <winternl.h>

#define COUNT(a) (sizeof(a) / sizeof *(a))
#define MOST_ARGUMENTS 32

static const wchar_t *observe, *library_dir;
static wchar_t probe64[MAX_PATH], probe32[MAX_PATH];
static wchar_t base[MAX_PATH]; /* the directory of the test */
static wchar_t home[MAX_PATH]; /* where its commands run */
static char home_utf8[MAX_PATH * 3];
static int failures;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #condition);                         \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static void die(const char *what) {
    printf("%s: error %lu\n", what, GetLastError());
    exit(1);
}

/* ---- Files ---- */

static const wchar_t *join(const wchar_t *directory, const wchar_t *name) {
    static wchar_t buffers[8][MAX_PATH * 2];
    static int next;
    wchar_t *path = buffers[next++ % 8];
    swprintf(path, MAX_PATH * 2, L"%ls\\%ls", directory, name);
    return path;
}

static const wchar_t *in_home(const wchar_t *name) {
    return join(home, name);
}

static void save(const wchar_t *name, const char *text) {
    FILE *f = _wfopen(in_home(name), L"wbN");
    if (!f) die("save");
    fputs(text, f);
    fclose(f);
}

static char *load(const wchar_t *path) {
    char *text = calloc(1, 1 << 20);
    FILE *f = _wfopen(path, L"rbN");
    if (!text) die("memory");
    if (!f) return text;
    fread(text, 1, (1 << 20) - 1, f);
    fclose(f);
    return text;
}

static int remove_tree(const wchar_t *path) {
    wchar_t pattern[4000];
    WIN32_FIND_DATAW found;
    int left = 0;
    swprintf(pattern, 4000, L"%ls\\*", path);
    HANDLE h = FindFirstFileW(pattern, &found);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(found.cFileName, L".") == 0 || wcscmp(found.cFileName, L"..") == 0) continue;
            swprintf(pattern, 4000, L"%ls\\%ls", path, found.cFileName);
            if (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
                /* npm links directories; what the link leads to stays. */
                if (!RemoveDirectoryW(pattern) && !DeleteFileW(pattern)) left++;
            } else if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                left += remove_tree(pattern);
            } else {
                SetFileAttributesW(pattern, FILE_ATTRIBUTE_NORMAL);
                if (!DeleteFileW(pattern)) left++;
            }
        } while (FindNextFileW(h, &found));
        FindClose(h);
    }
    if (!RemoveDirectoryW(path)) left++;
    return left;
}

/* ---- Running ---- */

static void quote(wchar_t *line, const wchar_t *text) {
    size_t backslashes = 0;
    line += wcslen(line);
    if (*text && !wcspbrk(text, L" \t\"")) {
        wcscpy(line, text);
        return;
    }
    *line++ = L'"';
    for (; *text; text++) {
        if (*text == L'"') {
            for (size_t i = 0; i <= backslashes; i++) *line++ = L'\\';
        }
        backslashes = *text == L'\\' ? backslashes + 1 : 0;
        *line++ = *text;
    }
    while (backslashes--) *line++ = L'\\';
    wcscpy(line, L"\"");
}

/* Runs a command line with its output going to a file in the directory of the test. */
static DWORD run_line(wchar_t *line, const wchar_t *output, HANDLE token, double *ms) {
    STARTUPINFOW startup = {sizeof startup};
    PROCESS_INFORMATION info;
    SECURITY_ATTRIBUTES inherit = {sizeof inherit, NULL, TRUE};
    LARGE_INTEGER frequency, before, after;
    DWORD code = 0;
    HANDLE file = CreateFileW(join(base, output), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              &inherit, CREATE_ALWAYS, 0, NULL);
    HANDLE nothing = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                                 OPEN_EXISTING, 0, NULL);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = nothing;
    startup.hStdOutput = startup.hStdError = file;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&before);
    BOOL ok = token ? CreateProcessAsUserW(token, NULL, line, NULL, NULL, TRUE, 0, NULL, home,
                                           &startup, &info)
                    : CreateProcessW(NULL, line, NULL, NULL, TRUE, 0, NULL, home, &startup, &info);
    if (!ok) die("cannot start");
    if (WaitForSingleObject(info.hProcess, 120000) != WAIT_OBJECT_0) {
        printf("still running after two minutes: %ls\n", line);
        TerminateProcess(info.hProcess, 1);
    }
    GetExitCodeProcess(info.hProcess, &code);
    QueryPerformanceCounter(&after);
    if (ms) *ms = (double)(after.QuadPart - before.QuadPart) * 1000 / (double)frequency.QuadPart;
    CloseHandle(info.hProcess);
    CloseHandle(info.hThread);
    CloseHandle(file);
    CloseHandle(nothing);
    return code;
}

typedef struct outcome {
    DWORD tool_code; /* of `observe` itself: 0 if the command was started */
    char *output;
    rt_record record;
    double ms;
    int left; /* files that could not be deleted afterwards */
    unsigned long long disk; /* bytes that the session directory took in the end */
} outcome;

static unsigned long long disk_space(const wchar_t *path) {
    wchar_t directory[MAX_PATH];
    WIN32_FIND_DATAW found;
    unsigned long long sum = 0;
    wcscpy(directory, path);
    HANDLE search = FindFirstFileW(join(directory, L"*"), &found);
    if (search == INVALID_HANDLE_VALUE) return 0;
    do {
        FILE_STANDARD_INFO info;
        HANDLE file = CreateFileW(join(directory, found.cFileName), FILE_READ_ATTRIBUTES,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                                  OPEN_EXISTING, 0, NULL);
        if (file == INVALID_HANDLE_VALUE) continue; /* a directory */
        if (GetFileInformationByHandleEx(file, FileStandardInfo, &info, sizeof info)) {
            sum += (unsigned long long)info.AllocationSize.QuadPart;
        }
        CloseHandle(file);
    } while (FindNextFileW(search, &found));
    FindClose(search);
    return sum;
}

/* `command` is a command line, passed on as it is. */
static outcome run_typed(HANDLE token, const wchar_t *command) {
    static wchar_t line[50000];
    outcome o;
    memset(&o, 0, sizeof o);
    CreateDirectoryW(join(base, L"session"), NULL);
    line[0] = L'\0';
    const wchar_t *fixed[] = {observe, library_dir, join(base, L"session"), join(base, L"out.rec")};
    for (size_t i = 0; i < COUNT(fixed); i++) {
        quote(line, fixed[i]);
        wcscat(line, L" ");
    }
    wcscat(line, command);
    o.tool_code = run_line(line, L"out.txt", token, &o.ms);
    o.output = load(join(base, L"out.txt"));
    FILE *f = _wfopen(join(base, L"out.rec"), L"rbN");
    rt_error err = {RT_OK, 0, ""};
    if (o.tool_code == 0 && (!f || rt_record_read(f, &o.record, &err) != RT_OK)) {
        printf("bad record: %s\n", err.message);
        failures++;
    }
    if (f) fclose(f);
    o.disk = disk_space(join(base, L"session"));
    o.left = remove_tree(join(base, L"session"));
    return o;
}

static void quote_all(wchar_t *line, const wchar_t *const *argv) {
    line[0] = L'\0';
    for (int i = 0; argv[i]; i++) {
        if (i) wcscat(line, L" ");
        quote(line, argv[i]);
    }
}

static outcome run_as(HANDLE token, const wchar_t *const *argv) {
    static wchar_t command[40000];
    quote_all(command, argv);
    return run_typed(token, command);
}

static outcome run_list(const wchar_t *first, ...) {
    const wchar_t *argv[MOST_ARGUMENTS + 1] = {first};
    va_list args;
    va_start(args, first);
    for (int i = 1; i < MOST_ARGUMENTS && (argv[i] = va_arg(args, const wchar_t *)) != NULL; i++) {
    }
    va_end(args);
    return run_as(NULL, argv);
}
#define RUN(...) run_list(__VA_ARGS__, NULL)

static void release(outcome *o) {
    free(o->output);
    rt_record_free(&o->record);
}

/* ---- Looking at events ---- */

static const char *base_name(const char *path) {
    const char *slash = strrchr(path, '\\');
    return slash ? slash + 1 : path;
}

static void print_event(const rt_event *e) {
    printf("  %8llu %6llu ", (unsigned long long)e->time_us, (unsigned long long)e->proc);
    if (e->type == RT_EVENT_PROCESS) {
        printf("process parent %llu %s", (unsigned long long)e->u.process.parent,
               e->u.process.path);
        for (int i = 0; e->u.process.argv && e->u.process.argv[i]; i++) {
            printf(" [%.200s]", e->u.process.argv[i]);
        }
        printf("\n");
    } else if (e->type == RT_EVENT_EXIT) {
        printf("exit %lld\n", (long long)e->u.exit.code);
    } else if (e->type == RT_EVENT_FILE) {
        static const char *const existed[] = {"", " (new)", " (old)"};
        printf("%s %s %s%s%s%s\n", rt_file_op_name(e->u.file.op),
               rt_result_name(e->u.file.result), e->u.file.path, e->u.file.to ? " -> " : "",
               e->u.file.to ? e->u.file.to : "", existed[e->u.file.existed]);
    } else if (e->type == RT_EVENT_GAP) {
        printf("gap %s lost %u %s\n", rt_gap_reason_name(e->u.gap.reason), e->u.gap.lost,
               e->u.gap.what ? e->u.gap.what : "");
    }
}

static void dump(const outcome *o, size_t most) {
    printf("observe ended with %lu, command with %lld, %zu events, %d files left\n", o->tool_code,
           (long long)o->record.code, o->record.count, o->left);
    printf("--- output\n%.5000s\n--- events\n", o->output);
    for (size_t i = 0; i < o->record.count && i < most; i++) print_event(&o->record.events[i]);
}

/* One line for every event about a file in the directory of the test, in order. */
static char *own_files(const outcome *o, bool once) {
    size_t length = strlen(home_utf8), capacity = 1 << 20, used = 0;
    char *text = calloc(1, capacity);
    if (!text) die("memory");
    for (size_t i = 0; i < o->record.count; i++) {
        const rt_event *e = &o->record.events[i];
        if (e->type != RT_EVENT_FILE || strncmp(e->u.file.path, home_utf8, length) != 0 ||
            e->u.file.path[length] != '\\') {
            continue;
        }
        const char *to = e->u.file.to;
        if (to && strncmp(to, home_utf8, length) == 0) to += length + 1;
        size_t n = (size_t)snprintf(text + used, capacity - used, "%s %s %s%s%s\n",
                                    rt_file_op_name(e->u.file.op), rt_result_name(e->u.file.result),
                                    e->u.file.path + length + 1, to ? " -> " : "", to ? to : "");
        /* Is it further ahead already? */
        if (once && strstr(text, text + used) != text + used) {
            text[used] = '\0';
            continue;
        }
        used += n;
        if (used > capacity / 2) break;
    }
    return text;
}

static void compare_files(const outcome *o, bool once, const char *expected) {
    char *seen = own_files(o, once);
    if (strcmp(seen, expected) != 0) {
        printf("--- expected\n%s--- seen\n%s---\n", expected, seen);
        failures++;
    }
    free(seen);
}

static void check_files(const outcome *o, const char *expected) {
    compare_files(o, false, expected);
}

static size_t count_type(const outcome *o, rt_event_type type) {
    size_t n = 0;
    for (size_t i = 0; i < o->record.count; i++) n += o->record.events[i].type == type;
    return n;
}

/*
 * One line for every process, in the order they were started: its name, its arguments
 * and its exit code, indented under its parent, and any gap.
 */
static char *tree(const outcome *o) {
    size_t capacity = 1 << 20, used = 0;
    char *text = calloc(1, capacity);
    if (!text) die("memory");
    for (size_t i = 0; i < o->record.count && used < capacity / 2; i++) {
        const rt_event *e = &o->record.events[i];
        if (e->type == RT_EVENT_GAP) {
            used += (size_t)snprintf(text + used, capacity - used, "gap %s %u\n",
                                     rt_gap_reason_name(e->u.gap.reason), e->u.gap.lost);
        }
        if (e->type != RT_EVENT_PROCESS) continue;
        uint64_t parent = e->u.process.parent;
        for (size_t k = i; parent && k-- > 0;) {
            const rt_event *p = &o->record.events[k];
            if (p->type != RT_EVENT_PROCESS || p->proc != parent) continue;
            used += (size_t)snprintf(text + used, capacity - used, "  ");
            parent = p->u.process.parent;
        }
        used += (size_t)snprintf(text + used, capacity - used, "%s", base_name(e->u.process.path));
        for (int k = 1; e->u.process.argv && e->u.process.argv[k]; k++) {
            used += (size_t)snprintf(text + used, capacity - used, " %.100s",
                                     base_name(e->u.process.argv[k]));
        }
        size_t k = i + 1;
        while (k < o->record.count && (o->record.events[k].type != RT_EVENT_EXIT ||
                                       o->record.events[k].proc != e->proc)) {
            k++;
        }
        if (k < o->record.count) {
            used += (size_t)snprintf(text + used, capacity - used, " = %lld\n",
                                     (long long)o->record.events[k].u.exit.code);
        } else {
            used += (size_t)snprintf(text + used, capacity - used, " = ?\n");
        }
    }
    return text;
}

static void check_tree(const outcome *o, const char *expected) {
    char *seen = tree(o);
    if (strcmp(seen, expected) != 0) {
        printf("--- expected\n%s--- seen\n%s---\n", expected, seen);
        failures++;
    }
    free(seen);
}

static size_t count_file(const outcome *o, rt_file_op op, rt_result result, const char *path) {
    size_t n = 0;
    for (size_t i = 0; i < o->record.count; i++) {
        const rt_event *e = &o->record.events[i];
        n += e->type == RT_EVENT_FILE && e->u.file.op == op && e->u.file.result == result &&
             _stricmp(e->u.file.path, path) == 0;
    }
    return n;
}

/* ---- The tests ---- */

static void prepare_files(void) {
    static const wchar_t *const each[] = {L"read.txt",   L"both.txt",  L"stat.txt",
                                          L"stat-ex.txt", L"stat-open.txt", L"list\\one.txt",
                                          L"list\\two.txt", L"delete.txt", L"rename.txt",
                                          L"copy.txt",   L"locked.txt", L"read-c.txt"};
    remove_tree(home);
    CreateDirectoryW(home, NULL);
    CreateDirectoryW(in_home(L"list"), NULL);
    for (size_t i = 0; i < COUNT(each); i++) save(each[i], "content");
}

static const char files_expected[] = "write ok write.txt\n"
                                     "read ok read.txt\n"
                                     "read missing read-missing.txt\n"
                                     "read missing no-dir\\read.txt\n"
                                     "write ok both.txt\n"
                                     "read ok both.txt\n"
                                     "write ok append.txt\n"
                                     "write error both.txt\n"
                                     "probe ok stat.txt\n"
                                     "probe missing stat-missing.txt\n"
                                     "probe ok stat-ex.txt\n"
                                     "probe ok stat-open.txt\n"
                                     "list ok list\n"
                                     "list missing list-missing\n"
                                     "probe ok list\\one.txt\n"
                                     "mkdir ok made\n"
                                     "mkdir error made\n"
                                     "rename ok made -> moved\n"
                                     "delete ok moved\n"
                                     "delete ok delete.txt\n"
                                     "delete missing delete-missing.txt\n"
                                     "rename ok rename.txt -> renamed.txt\n"
                                     "read ok copy.txt\n"
                                     "write ok copied.txt\n"
                                     "probe ok copy.txt\n"
                                     "write ok link.txt\n"
                                     "probe ok locked.txt\n"
                                     "write ok locked.txt\n"
                                     "write denied locked.txt\n"
                                     "write ok temporary.txt\n"
                                     "delete ok temporary.txt\n"
                                     "read ok read-c.txt\n";

/* The same with and without Runtell, and with it every action exactly once. */
static void files_of(const wchar_t *probe) {
    static wchar_t line[1000];
    prepare_files();
    swprintf(line, 1000, L"\"%ls\" files", probe);
    CHECK(run_line(line, L"plain.txt", NULL, NULL) == 0);
    char *plain = load(join(base, L"plain.txt"));

    prepare_files();
    outcome o = RUN(probe, L"files");
    int before = failures;
    CHECK(o.tool_code == 0 && o.record.code == 0 && o.left == 0);
    CHECK(strcmp(o.output, plain) == 0);
    check_files(&o, files_expected);
    CHECK(count_type(&o, RT_EVENT_GAP) == 0);
    for (size_t i = 0; i < o.record.count; i++) {
        const rt_event *e = &o.record.events[i];
        if (e->type != RT_EVENT_FILE) continue;
        if (e->u.file.path[1] != ':' || strstr(e->u.file.path, "NUL") ||
            strstr(e->u.file.path, "pipe")) {
            printf("not a file: %s\n", e->u.file.path);
            failures++;
        }
    }
    if (failures != before) {
        printf("--- output without Runtell\n%s", plain);
        dump(&o, 400);
    }
    free(plain);
    release(&o);
}

static void test_files(void) {
    files_of(probe64);
}

static void libraries_of(const wchar_t *probe, const char *system) {
    char path[MAX_PATH];
    int before = failures;
    outcome o = RUN(probe, L"libraries");
    static const char *const once[] = {"ntdll.dll", "kernel32.dll", "kernelbase.dll",
                                       "version.dll"};
    CHECK(o.tool_code == 0 && o.record.code == 0);
    for (size_t i = 0; i < COUNT(once); i++) {
        snprintf(path, sizeof path, "C:\\Windows\\%s\\%s", system, once[i]);
        size_t n = count_file(&o, RT_FILE_LOAD, RT_RESULT_OK, path);
        size_t reads = count_file(&o, RT_FILE_READ, RT_RESULT_OK, path);
        if (n != 1 || reads != 0) {
            printf("%s: loaded %zu times, read %zu times\n", path, n, reads);
            failures++;
        }
    }
    snprintf(path, sizeof path, "C:\\Windows\\%s\\winmm.dll", system);
    CHECK(count_file(&o, RT_FILE_READ, RT_RESULT_OK, path) == 1);
    CHECK(count_file(&o, RT_FILE_LOAD, RT_RESULT_OK, path) == 0);
    snprintf(path, sizeof path, "C:\\Windows\\%s\\no-such-library.dll", system);
    CHECK(count_file(&o, RT_FILE_LOAD, RT_RESULT_MISSING, path) +
              count_file(&o, RT_FILE_PROBE, RT_RESULT_MISSING, path) >=
          1);
    if (failures != before) dump(&o, 400);
    release(&o);
}

static void test_libraries(void) {
    libraries_of(probe64, "System32");
}

static void test_names(void) {
    char expected[8000], deep[2000] = "";
    size_t used;
    outcome o = RUN(probe64, L"names");
    int before = failures;
    /* "файл ü 日本 😀.txt" and a lone surrogate. */
    used = (size_t)snprintf(
        expected, sizeof expected,
        "write ok \xd1\x84\xd0\xb0\xd0\xb9\xd0\xbb \xc3\xbc \xe6\x97\xa5\xe6\x9c\xac "
        "\xf0\x9f\x98\x80.txt\n"
        "write ok half \xed\xa0\xbd.txt\n");
    for (int i = 0; i < 6; i++) {
        if (i) strcat(deep, "\\");
        for (int k = 0; k < 10; k++) strcat(deep, "0123456789");
        used += (size_t)snprintf(expected + used, sizeof expected - used, "mkdir ok %s\n", deep);
    }
    snprintf(expected + used, sizeof expected - used, "write ok %s\\deep.txt\n", deep);
    CHECK(o.tool_code == 0 && o.record.code == 0);
    check_files(&o, expected);
    if (failures != before) dump(&o, 100);
    release(&o);
}

static void test_relative(void) {
    prepare_files();
    outcome o = RUN(probe64, L"relative");
    int before = failures;
    CHECK(o.tool_code == 0 && o.record.code == 0);
    check_files(&o, "probe ok list\nread ok list\\one.txt\nread missing list\\six.txt\n");
    if (failures != before) dump(&o, 100);
    release(&o);
}

/* Runs an action of the probe without Runtell and with it. The output must be the same. */
static outcome compare_action(const wchar_t *action) {
    static wchar_t line[1000];
    prepare_files();
    swprintf(line, 1000, L"\"%ls\" %ls", probe64, action);
    DWORD code = run_line(line, L"plain.txt", NULL, NULL);
    char *plain = load(join(base, L"plain.txt"));
    prepare_files();
    outcome o = RUN(probe64, action);
    CHECK(o.tool_code == 0 && o.record.code == code && o.left == 0);
    if (strcmp(o.output, plain) != 0) {
        printf("%ls\n--- without Runtell\n%s--- with it\n%s---\n", action, plain, o.output);
        failures++;
    }
    free(plain);
    return o;
}

/* Asking the directory for its name would wait for as long as the other thread does. */
static void test_watching(void) {
    int before = failures;
    outcome o = compare_action(L"watching");
    CHECK(strncmp(o.output, "opened 00000000 c0000034\r\nstill waiting\r\n", 41) == 0);
    check_files(&o, "read ok list\\one.txt\nread missing list\\six.txt\n"
                    "write ok list\\change.txt\n");
    if (failures != before) dump(&o, 100);
    release(&o);
}

/* Whether there was something at the path before the last write to it or rename to it. */
static rt_existed existed(const outcome *o, const char *name) {
    size_t length = strlen(home_utf8);
    rt_existed last = RT_EXISTED_UNKNOWN;
    for (size_t i = 0; i < o->record.count; i++) {
        const rt_event *e = &o->record.events[i];
        if (e->type != RT_EVENT_FILE || e->u.file.result != RT_RESULT_OK) continue;
        const char *path = e->u.file.op == RT_FILE_WRITE ? e->u.file.path : e->u.file.to;
        if (path && strncmp(path, home_utf8, length) == 0 && strcmp(path + length + 1, name) == 0) {
            last = e->u.file.existed;
        }
    }
    return last;
}

static void test_existed(void) {
    static const char *const fresh[] = {"new.txt", "new-2.txt", "new-3.txt", "new-4.txt",
                                        "CASE.txt"};
    static const char *const old[] = {"old-1.txt", "old-2.txt", "old-3.txt", "old-4.txt"};
    int before = failures;
    outcome o = compare_action(L"replace");
    for (size_t i = 0; i < COUNT(fresh); i++) CHECK(existed(&o, fresh[i]) == RT_EXISTED_NO);
    for (size_t i = 0; i < COUNT(old); i++) CHECK(existed(&o, old[i]) == RT_EXISTED_YES);
    for (size_t i = 0; i < o.record.count; i++) {
        const rt_event *e = &o.record.events[i];
        if (e->type != RT_EVENT_FILE) continue;
        bool wants = e->u.file.result == RT_RESULT_OK &&
                     (e->u.file.op == RT_FILE_WRITE || e->u.file.op == RT_FILE_RENAME);
        CHECK((e->u.file.existed != RT_EXISTED_UNKNOWN) == wants);
    }
    if (failures != before) dump(&o, 200);
    release(&o);
}

/* How often a file in the directory of the test was changed, whatever else happened to it. */
static size_t count_writes(const outcome *o, const char *name) {
    char path[MAX_PATH * 4];
    snprintf(path, sizeof path, "%s\\%s", home_utf8, name);
    return count_file(o, RT_FILE_WRITE, RT_RESULT_OK, path);
}

/* The owner, the permissions and the short name belong to a file like its text. */
static void test_changes(void) {
    static const struct {
        const wchar_t *argv[8];
        bool writes;
    } each[] = {
        {{L"icacls.exe", L"p.txt", L"/grant", L"*S-1-1-0:R", L"/q"}, true},
        {{L"icacls.exe", L"p.txt"}, false},
        {{L"takeown.exe", L"/f", L"p.txt"}, true},
        {{L"fsutil.exe", L"file", L"setshortname", L"p.txt", L"SHORT.TXT"}, true},
        {{L"attrib.exe", L"+h", L"p.txt"}, true},
        {{L"attrib.exe", L"p.txt"}, false},
    };
    for (size_t i = 0; i < COUNT(each); i++) {
        int before = failures;
        save(L"p.txt", "x");
        outcome o = run_as(NULL, each[i].argv);
        CHECK(o.tool_code == 0);
        if (o.record.code != 0) {
            printf("%ls is not possible here: %s", each[i].argv[0], o.output);
        } else {
            CHECK((count_writes(&o, "p.txt") > 0) == each[i].writes);
            /* It only changes what is there. */
            CHECK(!each[i].writes || existed(&o, "p.txt") == RT_EXISTED_YES);
        }
        if (failures != before) dump(&o, 200);
        release(&o);
        SetFileAttributesW(in_home(L"p.txt"), FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(in_home(L"p.txt"));
    }
}

static void test_processes(void) {
    int before = failures;
    outcome o = RUN(probe64, L"spawn", probe64, L"spawn", probe64, L"create", L"deep.txt");
    CHECK(o.tool_code == 0 && o.record.code == 0 && o.left == 0);
    check_tree(&o, "probe64.exe spawn probe64.exe spawn probe64.exe create deep.txt = 0\n"
                   "  probe64.exe spawn probe64.exe create deep.txt = 0\n"
                   "    probe64.exe create deep.txt = 0\n");
    check_files(&o, "write ok deep.txt\n");
    if (failures != before) dump(&o, 200);
    release(&o);

    before = failures;
    wchar_t line[1000];
    swprintf(line, 1000, L"\"%ls\" spawn-all", probe64);
    CHECK(run_line(line, L"plain.txt", NULL, NULL) == 0);
    char *plain = load(join(base, L"plain.txt"));
    o = RUN(probe64, L"spawn-all");
    CHECK(o.tool_code == 0 && o.record.code == 0 && o.left == 0);
    CHECK(strcmp(o.output, plain) == 0);
    check_tree(&o, "probe64.exe spawn-all = 0\n"
                   "  probe64.exe exit 11 = 11\n"
                   "  probe64.exe exit 12 = 12\n"
                   "  probe64.exe exit 13 = 13\n"
                   "  probe64.exe exit 14 = 14\n"
                   "  probe64.exe exit 15 = 15\n"
                   "  cmd.exe /c probe64.exe\" exit 16 = 16\n"
                   "    probe64.exe exit 16 = 16\n"
                   "  probe64.exe exit 17 = 17\n");
    if (failures != before) {
        printf("--- output without Runtell\n%s", plain);
        dump(&o, 0);
    }
    free(plain);
    release(&o);

    /* A descriptor beyond the standard three reaches the command, as npm and node need. */
    CreateDirectoryW(join(base, L"session"), NULL);
    int fd = _wopen(in_home(L"descriptor.txt"), _O_CREAT | _O_WRONLY | _O_BINARY, _S_IWRITE);
    wchar_t number[20];
    swprintf(number, 20, L"%d", fd);
    CHECK(_wspawnl(_P_WAIT, observe, L"observe", library_dir, join(base, L"session"),
                   join(base, L"out.rec"), probe64, L"descriptor", number, NULL) == 0);
    _close(fd);
    plain = load(in_home(L"descriptor.txt"));
    CHECK(strcmp(plain, "through") == 0);
    free(plain);
    remove_tree(join(base, L"session"));

    before = failures;
    o = RUN(probe64, L"spawn-token");
    check_tree(&o, "probe64.exe spawn-token = 0\n"
                   "  probe64.exe exit 18 = 18\n");
    if (failures != before) dump(&o, 0);
    release(&o);

    before = failures;
    swprintf(line, 1000, L"\"%ls\" spawn-native", probe64);
    run_line(line, L"plain.txt", NULL, NULL);
    plain = load(join(base, L"plain.txt"));
    o = RUN(probe64, L"spawn-native");
    CHECK(strcmp(o.output, plain) == 0);
    printf("%s", plain);
    check_tree(&o, "probe64.exe spawn-native = 0\n"
                   "  probe64.exe create native.txt = 0\n");
    check_files(&o, "write ok native.txt\n");
    if (failures != before) dump(&o, 100);
    free(plain);
    release(&o);
}

static void test_waiting(void) {
    int before = failures;
    outcome o = compare_action(L"spawn-waiting");
    check_tree(&o, "probe64.exe spawn-waiting = 0\n"
                   "  probe64.exe create waiting.txt = 0\n");
    check_files(&o, "write ok waiting.txt\n");
    if (failures != before) dump(&o, 100);
    release(&o);
}

/* ---- Programs that end while they start others ---- */

/* They can also end while they write to the new process. It must run with what is there. */
static void test_unfinished(void) {
    const wchar_t *probes[] = {probe64, probe32};
    for (int i = 0; i < 2; i++) {
        if (GetFileAttributesW(probes[i]) == INVALID_FILE_ATTRIBUTES) continue;
        int before = failures;
        outcome o = RUN(probes[i], L"spawn-unfinished");
        CHECK(o.tool_code == 0 && o.record.code == 0);
        CHECK(strcmp(o.output, "unfinished, ended with 5\r\n") == 0);
        if (failures != before) dump(&o, 100);
        release(&o);
    }
}

/* How often somebody has to let go of a process before it runs. */
static int suspended(HANDLE all, DWORD pid) {
    THREADENTRY32 entry;
    int most = 0;
    entry.dwSize = sizeof entry;
    for (BOOL more = Thread32First(all, &entry); more; more = Thread32Next(all, &entry)) {
        if (entry.th32OwnerProcessID != pid) continue;
        HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME, FALSE, entry.th32ThreadID);
        if (!thread) continue;
        int count = (int)SuspendThread(thread); /* as it was before */
        if (count >= 0) ResumeThread(thread);
        if (count > most) most = count;
        CloseHandle(thread);
    }
    return most;
}

/* Everything that tells whether a process waits for somebody to let it go or is only slow. */
static void describe(HANDLE process, DWORD pid, int count, const outcome *o) {
    PROCESS_BASIC_INFORMATION basic;
    PEB peb = {0};
    FILETIME created, ended, kernel = {0}, user = {0};
    bool read = NtQueryInformationProcess(process, ProcessBasicInformation, &basic, sizeof basic,
                                          NULL) >= 0 &&
                ReadProcessMemory(process, basic.PebBaseAddress, &peb, sizeof peb, NULL);
    GetProcessTimes(process, &created, &ended, &kernel, &user);
    printf("left: %lu, suspended %d times, %s, %lu us of processor time\n", pid, count,
           !read ? "cannot be read" : peb.Ldr ? "has run" : "has never run",
           (kernel.dwLowDateTime + user.dwLowDateTime) / 10);
    for (size_t i = 0; o && i < o->record.count; i++) {
        if (o->record.events[i].proc == pid) print_event(&o->record.events[i]);
    }
}

/*
 * Ends all programs with this name and returns how many there were that would never have
 * ended: the one that started them is gone, so nobody lets go of those that are suspended.
 * All others get the time they need, which can be long if the machine is busy.
 */
static int left_behind(const wchar_t *name, const outcome *o) {
    int stuck = 0;
    for (int i = 0;; i++) {
        PROCESSENTRY32W entry;
        int slow = 0;
        HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS | TH32CS_SNAPTHREAD, 0);
        if (all == INVALID_HANDLE_VALUE) die("snapshot");
        entry.dwSize = sizeof entry;
        for (BOOL more = Process32FirstW(all, &entry); more; more = Process32NextW(all, &entry)) {
            if (_wcsicmp(entry.szExeFile, name) != 0) continue;
            HANDLE process = OpenProcess(PROCESS_ALL_ACCESS, FALSE, entry.th32ProcessID);
            if (!process) continue; /* it has just ended */
            int count = suspended(all, entry.th32ProcessID);
            if (count || i == 1200) {
                describe(process, entry.th32ProcessID, count, o);
                TerminateProcess(process, 1);
                stuck++;
            } else if (WaitForSingleObject(process, 0) == WAIT_TIMEOUT) {
                slow++;
            }
            CloseHandle(process);
        }
        CloseHandle(all);
        if (!slow) return stuck;
        Sleep(50);
    }
}

/* Processes of which neither the end is known nor that they went on. */
static size_t count_forgotten(const outcome *o) {
    size_t n = 0;
    for (size_t i = 0; i < o->record.count; i++) {
        if (o->record.events[i].type != RT_EVENT_PROCESS) continue;
        bool known = false;
        for (size_t k = i + 1; k < o->record.count && !known; k++) {
            const rt_event *e = &o->record.events[k];
            known = e->proc == o->record.events[i].proc &&
                    (e->type == RT_EVENT_EXIT ||
                     (e->type == RT_EVENT_GAP && e->u.gap.reason == RT_GAP_RUNNING));
        }
        n += !known;
    }
    return n;
}

/*
 * Runtell keeps every new process suspended for a moment. If its parent ends just then, it
 * must run all the same. That is a matter of luck, so try it often and compare.
 */
static void test_orphans(void) {
    static const wchar_t name[] = L"left64.exe";
    static const struct {
        const wchar_t *threads, *how; /* how the parent ends */
        bool wow64;
    } each[] = {{L"4", L"exit", false}, {L"4", L"kill", false}, {L"1", L"exit", false},
                {L"1", L"terminate", false}, {L"4", L"kill", true}};
    const int rounds = 8;
    wchar_t child[MAX_PATH];
    wcscpy(child, in_home(name));
    if (!CopyFileW(probe64, child, FALSE)) die("copy");
    for (size_t i = 0; i < COUNT(each); i++) {
        const wchar_t *probe = each[i].wow64 ? probe32 : probe64;
        int left[2] = {0, 0}, before = failures;
        size_t forgotten = 0, seen = 0;
        if (GetFileAttributesW(probe) == INVALID_FILE_ATTRIBUTES) continue;
        for (int with = 0; with < 2; with++) {
            for (int round = 0; round < rounds; round++) {
                wchar_t ms[20], line[2000];
                bool kill = wcscmp(each[i].how, L"kill") == 0;
                swprintf(ms, 20, L"%d", 40 + 5 * round);
                const wchar_t *killed[] = {probe64, L"kill-after", ms, probe, L"spawner",
                                           each[i].threads, L"10000", L"wait", child, NULL};
                const wchar_t *ending[] = {probe, L"spawner", each[i].threads, ms, each[i].how,
                                           child, NULL};
                const wchar_t *const *argv = kill ? killed : ending;
                if (!with) {
                    quote_all(line, argv);
                    CHECK(run_line(line, L"plain.txt", NULL, NULL) == (kill ? 0u : 7u));
                    left[0] += left_behind(name, NULL);
                    continue;
                }
                outcome o = run_as(NULL, argv);
                CHECK(o.tool_code == 0 && o.record.code == (kill ? 0 : 7));
                left[1] += left_behind(name, &o);
                forgotten += count_forgotten(&o);
                seen += count_type(&o, RT_EVENT_PROCESS);
                if (failures != before && round < 2) dump(&o, 50);
                release(&o);
            }
        }
        printf("%ls threads, %ls%ls: %d left without Runtell, %d with it; %zu processes seen, "
               "the end of %zu unknown\n",
               each[i].threads, each[i].how, each[i].wow64 ? L", 32-bit" : L"", left[0], left[1],
               seen, forgotten);
        CHECK(left[1] <= left[0]);
        CHECK(forgotten == 0);
    }

    /* Runtell can be so slow that it hears of the program only when that has ended. */
    for (int round = 0; round < 5; round++) {
        outcome o = RUN(probe64, L"spawner-overtakes", L"4", L"60", child);
        CHECK(o.tool_code == 0 && o.record.code == 0);
        CHECK(left_behind(name, &o) == 0);
        release(&o);
    }

    /* A process that the program itself wants to be suspended stays so. */
    for (int round = 0; round < 5; round++) {
        outcome o = RUN(probe64, L"spawner", L"4", L"60", L"terminate", child, L"held");
        CHECK(o.tool_code == 0 && o.record.code == 7);
        CHECK(left_behind(name, &o) == 1);
        release(&o);
        CHECK(GetFileAttributesW(in_home(L"held.txt")) == INVALID_FILE_ATTRIBUTES);
    }
}

/* A 32-bit program does everything the 64-bit one does, and each can start the other. */
static void test_wow64(void) {
    files_of(probe32);
    libraries_of(probe32, "SysWOW64");
    int before = failures;
    outcome o = RUN(probe64, L"spawn", probe32, L"spawn", probe64, L"spawn", probe32, L"create",
                    L"mixed.txt");
    CHECK(o.tool_code == 0 && o.record.code == 0 && o.left == 0);
    check_tree(&o,
               "probe64.exe spawn probe32.exe spawn probe64.exe spawn probe32.exe create "
               "mixed.txt = 0\n"
               "  probe32.exe spawn probe64.exe spawn probe32.exe create mixed.txt = 0\n"
               "    probe64.exe spawn probe32.exe create mixed.txt = 0\n"
               "      probe32.exe create mixed.txt = 0\n");
    check_files(&o, "write ok mixed.txt\n");
    if (failures != before) dump(&o, 200);
    release(&o);
}

/* The child is a program by Microsoft that refuses our library. It must run all the same. */
static void test_signed(void) {
    int before = failures;
    outcome o = RUN(probe64, L"spawn-signed");
    CHECK(o.tool_code == 0 && o.record.code == 0 && o.left == 0);
    CHECK(strcmp(o.output, "ended with 19\r\n") == 0);
    check_tree(&o, "probe64.exe spawn-signed = 0\n"
                   "  cmd.exe /c exit 19 = 19\n"
                   "gap protected 15\n");
    if (failures != before) dump(&o, 100);
    release(&o);
}

static void test_threads(void) {
    int before = failures;
    outcome o = RUN(probe64, L"threads");
    size_t n[RT_FILE_RENAME + 1] = {0};
    CHECK(o.tool_code == 0 && o.record.code == 0 && o.left == 0);
    for (size_t i = 0; i < o.record.count; i++) {
        const rt_event *e = &o.record.events[i];
        if (e->type == RT_EVENT_FILE && e->u.file.result == RT_RESULT_OK &&
            strncmp(e->u.file.path, home_utf8, strlen(home_utf8)) == 0) {
            n[e->u.file.op]++;
        }
    }
    CHECK(n[RT_FILE_WRITE] == 4000 && n[RT_FILE_PROBE] == 4000 && n[RT_FILE_DELETE] == 4000);
    CHECK(count_type(&o, RT_EVENT_GAP) == 0);
    printf("write %zu, probe %zu, delete %zu\n", n[RT_FILE_WRITE], n[RT_FILE_PROBE],
           n[RT_FILE_DELETE]);
    if (failures != before) dump(&o, 100);
    release(&o);
}

/* Nothing that was done before the end is lost, and the end itself is known. */
static void test_crash(void) {
    static const struct {
        const wchar_t *how;
        uint32_t code;
    } each[] = {{L"access", 0xc0000005},
                {L"abort", 0xc0000409},
                {L"fail-fast", 0xc0000409},
                {L"terminate", 77}};
    for (size_t i = 0; i < COUNT(each); i++) {
        char expected[300];
        int before = failures;
        outcome o = RUN(probe64, L"spawn", probe64, L"crash", each[i].how);
        CHECK(o.tool_code == 0 && o.record.code == 0 && o.left == 0);
        snprintf(expected, sizeof expected,
                 "probe64.exe spawn probe64.exe crash %ls = 0\n"
                 "  probe64.exe crash %ls = %lu\n",
                 each[i].how, each[i].how, (unsigned long)each[i].code);
        check_tree(&o, expected);
        check_files(&o, "write ok before.txt\n");
        if (failures != before) dump(&o, 100);
        release(&o);
    }
    outcome o = RUN(probe64, L"exit", L"-1");
    CHECK(o.tool_code == 0 && o.record.code == 0xffffffff);
    release(&o);
}

/* ---- Arguments ---- */

/* The arguments arrive in a program as they were given, directly or through a batch file. */
static void check_arguments(const wchar_t *program, const wchar_t *const *given) {
    const wchar_t *argv[MOST_ARGUMENTS + 1];
    static char expected[40000];
    int n = 0, before = failures;
    size_t used = 0;
    argv[n++] = program;
    if (program == probe64) argv[n++] = L"arguments";
    expected[0] = '\0';
    for (int i = 0; given[i]; i++) {
        used += (size_t)snprintf(expected + used, sizeof expected - used, "[");
        used += rt_utf8(expected + used, given[i], wcslen(given[i]));
        used += (size_t)snprintf(expected + used, sizeof expected - used, "]\n");
        argv[n++] = given[i];
    }
    argv[n] = NULL;
    outcome o = run_as(NULL, argv);
    char *seen = load(in_home(L"arguments.txt"));
    CHECK(o.tool_code == 0 && o.record.code == 0);
    if (strcmp(seen, expected) != 0) {
        printf("%ls\n--- expected\n%s--- seen\n%s---\n", program, expected, seen);
        failures++;
    }
    CHECK(GetFileAttributesW(in_home(L"injected")) == INVALID_FILE_ATTRIBUTES);
    if (failures != before) dump(&o, 10);
    DeleteFileW(in_home(L"arguments.txt"));
    DeleteFileW(in_home(L"injected"));
    free(seen);
    release(&o);
}

static void test_arguments(void) {
    static const wchar_t *const each[][8] = {
        {L"plain", L"two words", L"", L"tab\there", L"last"},
        {L"C:\\dir\\", L"C:\\two words\\", L"back\\slash", L"end\\\\", L"\\\"", L"a\\\\\"b"},
        {L"a\"b", L"\"quoted\"", L"\"", L"\"\"", L"say \"hi there\" now"},
        {L"a&echo x>injected", L"a|echo x>injected", L"&echo x>injected&", L"(a)", L"<in", L"^"},
        {L"\"&echo x>injected&\"", L"a\"&echo x>injected", L"\\\"&echo x>injected&\\\"",
         L"\" & echo x>injected & \"", L"^\"&echo x>injected"},
        {L"%PATH%", L"100%", L"%", L"%%", L"%CD%&echo x>injected", L"\"%OS%\"", L"%cd:~,%"},
        {L"!PATH!", L"a^b", L"^^", L"a,b;c=d", L"@echo", L"~tilde", L"'single'"},
        {L"\u0444\u0430\u0439\u043b", L"\u65e5\u672c \u8a9e", L"\u00a0", L"caf\u00e9"},
    };
    char script[MAX_PATH * 2];
    snprintf(script, sizeof script, "@echo off\r\n\"%ls\" arguments %%*\r\n", probe64);
    save(L"script.cmd", script);
    save(L"two words.bat", script);
    for (size_t i = 0; i < COUNT(each); i++) {
        check_arguments(probe64, each[i]);
        check_arguments(in_home(L"script.cmd"), each[i]);
        check_arguments(in_home(L"two words.bat"), each[i]);
    }
    /* A line break would end the command. It must be refused, not passed on. */
    outcome o = RUN(in_home(L"script.cmd"), L"a\necho x>injected");
    CHECK(o.tool_code == 126);
    CHECK(GetFileAttributesW(in_home(L"arguments.txt")) == INVALID_FILE_ATTRIBUTES);
    release(&o);
}

/* Every program reads its command line in its own way, so it has to be the one that was typed. */
static void test_typed(void) {
    static const wchar_t *const each[] = {
        L"FIND \"foo\" f.txt",
        L"cmd /d /c echo \"ab\"",
        L"cmd /d /c if \"\"==\"\" echo empty",
        L"cmd /d /c \"echo \"a b\" & echo c\"",
        L"cmd /d /c for %i in (\"a\",\"b\") do @echo %i",
        L"PROBE raw a  \"b\" \"c d\" e\"f g\"h /x=\"y z\" \"\" 'q' \"tab\t\" ",
        L"PROBE raw \"a\\\\\" b\\\"c \"d\"\"e\" \u0444 half\xd83d",
        L".\\show.cmd a b",
        L".\\show.cmd  a=b c,d  -Dx=y",
        L".\\show.cmd [x] {y} a!b ~z 'q' two;three",
        L".\\show.cmd \"a&b\" /x=\"y z\" \"\" x\"(1)|<2>^\"",
        L".\\show.cmd caf\u00e9 \u0444 100%",
        L"\"a^b\\show.cmd\" 6 x",
        L"\"100%\\show.cmd\" 6 \"x\"",
    };
    static const char show[] = "@echo off\r\necho 1[%1] 2[%2] 3[%3] all[%*]\r\n";
    CreateDirectoryW(in_home(L"a^b"), NULL);
    CreateDirectoryW(in_home(L"100%"), NULL);
    save(L"f.txt", "foo bar\r\nbaz\r\n");
    save(L"show.cmd", show);
    save(L"a^b\\show.cmd", show);
    save(L"100%\\show.cmd", show);
    for (size_t i = 0; i < COUNT(each); i++) {
        wchar_t line[2000], again[2000], system[MAX_PATH] = L"";
        GetSystemDirectoryW(system, MAX_PATH);
        if (wcsncmp(each[i], L"PROBE", 5) == 0) {
            swprintf(line, 2000, L"\"%ls\"%ls", probe64, each[i] + 5);
        } else if (wcsncmp(each[i], L"FIND", 4) == 0) {
            /* In the PATH of Git Bash another program with this name comes first. */
            swprintf(line, 2000, L"\"%ls\\find.exe\"%ls", system, each[i] + 4);
        } else {
            wcscpy(line, each[i]);
        }
        wcscpy(again, line); /* CreateProcess writes to it */
        DWORD code = run_line(again, L"plain.txt", NULL, NULL);
        char *plain = load(join(base, L"plain.txt"));
        outcome o = run_typed(NULL, line);
        if (o.tool_code != 0 || o.record.code != code || strcmp(o.output, plain) != 0) {
            char typed[2000 * 3];
            rt_utf8(typed, each[i], wcslen(each[i]));
            printf("%s\n--- without Runtell, exit code %lu\n%s", typed, code, plain);
            printf("--- with it, exit code %lld\n%s---\n", (long long)o.record.code, o.output);
            failures++;
        }
        free(plain);
        release(&o);
    }

    /* A batch file cannot be made to run what is meant to be an argument. */
    static const struct {
        const wchar_t *typed;
        const char *shown;
    } unsafe[] = {
        {L"a&echo.>injected", "all[\"a&echo.>injected\"]"},
        {L"a|sort>injected b", "all[\"a|sort>injected\" b]"},
        {L"\"a\\\"&echo.>injected\"", "all[\"a\"\"&echo.>injected\"]"},
        {L"\"a\"&echo.>injected&\"b\"", "all[\"a&echo.>injected&b\"]"},
        {L"a^ &echo.>injected", "all[\"a^\" \"&echo.>injected\"]"},
        {L")&echo.>injected", "all[\")&echo.>injected\"]"},
        {L"%OS% %PATH%\"%OS%\"", "all[%OS% %PATH%\"%OS%\"]"},
        {L"a%cd:~,%&echo.>injected", "all[\"a%cd:~,%&echo.>injected\"]"},
    };
    for (size_t i = 0; i < COUNT(unsafe); i++) {
        wchar_t line[1000];
        swprintf(line, 1000, L".\\show.cmd %ls", unsafe[i].typed);
        outcome o = run_typed(NULL, line);
        if (o.tool_code != 0 || !strstr(o.output, unsafe[i].shown) ||
            GetFileAttributesW(in_home(L"injected")) != INVALID_FILE_ATTRIBUTES) {
            printf("%ls: expected %s\n%s\n", line, unsafe[i].shown, o.output);
            failures++;
        }
        DeleteFileW(in_home(L"injected"));
        release(&o);
    }
}

/* Our own splitting of command lines against the one in Windows. */
static void test_split(void) {
    static const wchar_t letters[] = L"\"\"\"\\\\\\  \tab";
    unsigned long long seed = 20261225;
    for (int round = 0; round < 200000 && failures < 10; round++) {
        wchar_t line[16];
        char utf8[64];
        int n = 0, length;
        seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
        length = 1 + (int)((seed >> 40) % 14);
        for (int i = 0; i < length; i++) {
            seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
            line[i] = letters[(seed >> 40) % (COUNT(letters) - 1)];
        }
        line[length] = L'\0';
        wchar_t **expected = CommandLineToArgvW(line, &n);
        const char **seen = rt_split_arguments(line, (size_t)length, false);
        if (!expected || !seen) die("split");
        bool same = true;
        for (int i = 0; i < n && same; i++) {
            rt_utf8(utf8, expected[i], wcslen(expected[i]));
            same = seen[i] && strcmp(seen[i], utf8) == 0;
        }
        if (!same || seen[n]) {
            printf("split differently: %ls\n", line);
            failures++;
        }
        LocalFree(expected);
        rt_free_arguments(seen);
    }

    /* cmd.exe reads its own command line differently. */
    static const struct {
        const wchar_t *line;
        const char *arguments[5];
    } shell[] = {
        {L"cmd.exe /d /s /c \"\"C:\\a b\\x.cmd\" \"1 2\"\"",
         {"cmd.exe", "/d", "/s", "/c", "\"C:\\a b\\x.cmd\" \"1 2\""}},
        {L"\"C:\\x\\cmd.exe\" /C  dir  \"a b\" ", {"C:\\x\\cmd.exe", "/C", "dir  \"a b\""}},
        {L"cmd /k", {"cmd", "/k"}},
        {L"cmd", {"cmd"}},
    };
    for (size_t i = 0; i < COUNT(shell); i++) {
        const char **seen = rt_split_arguments(shell[i].line, wcslen(shell[i].line), true);
        if (!seen) die("split");
        for (int k = 0; k < 5; k++) {
            const char *expected = shell[i].arguments[k];
            if (!expected ? seen[k] != NULL : !seen[k] || strcmp(seen[k], expected) != 0) {
                printf("%ls: argument %d is %s\n", shell[i].line, k, seen[k] ? seen[k] : "missing");
                failures++;
            }
            if (!seen[k]) break;
        }
        rt_free_arguments(seen);
    }
}

/* ---- Finding the command ---- */

static void test_lookup(void) {
    wchar_t path[4000];
    CreateDirectoryW(in_home(L"tools"), NULL);
    save(L"tools\\tool", "#!/bin/sh\n");
    save(L"tools\\tool.cmd", "@exit /b 21\r\n");
    save(L"tools\\script-only", "#!/bin/sh\n");
    save(L"tools\\data.txt", "text");
    save(L"tools\\broken.exe", "not a program");
    save(L"here.cmd", "@exit /b 22\r\n");
    swprintf(path, 4000, L"%ls;C:\\Windows\\System32", in_home(L"tools"));
    SetEnvironmentVariableW(L"PATH", path);

    static const struct {
        const wchar_t *command;
        DWORD tool_code;
        int64_t code;
    } each[] = {
        {L"tool", 0, 21},          {L"TOOL.CMD", 0, 21},        {L"tools\\tool", 0, 21},
        {L"tools/tool", 0, 21},    {L".\\here", 0, 22},         {L"here", 127, 0},
        {L"no-such-tool", 127, 0}, {L"tools\\nothing", 127, 0}, {L"script-only", 126, 0},
        {L"data.txt", 126, 0},     {L"broken", 126, 0},         {L"tools", 127, 0},
        {L"whoami", 0, 0},
    };
    for (size_t i = 0; i < COUNT(each); i++) {
        outcome o = RUN(each[i].command);
        if (o.tool_code != each[i].tool_code || o.record.code != each[i].code) {
            printf("%ls: observe %lu, command %lld; %s\n", each[i].command, o.tool_code,
                   (long long)o.record.code, o.output);
            failures++;
        } else if (o.tool_code) {
            printf("%s", o.output);
        }
        release(&o);
    }
}

/* ---- Processes that stay behind, and Ctrl+C ---- */

/* Something in the session directory cannot be read: the rest and the exit code stay. */
static void test_damaged(void) {
    int before = failures;
    CreateDirectoryW(join(base, L"session"), NULL);
    CreateDirectoryW(join(base, L"session\\unreadable.ev"), NULL);
    outcome o = RUN(probe64, L"spawn", probe64, L"crash", L"terminate");
    CHECK(o.tool_code == 0 && o.record.code == 0 && o.left == 0);
    CHECK(strcmp(o.output, "ended with 77\r\n") == 0);
    check_tree(&o, "probe64.exe spawn probe64.exe crash terminate = 0\n"
                   "  probe64.exe crash terminate = 77\n"
                   "gap dropped 15\n");
    check_files(&o, "write ok before.txt\n");
    if (failures != before) dump(&o, 100);
    release(&o);
}

/* The command deletes what Runtell has written, as many do to clean up. */
static void test_deleted(void) {
    static const wchar_t *const patterns[] = {L"*", L"*.ev"};
    for (size_t i = 0; i < COUNT(patterns); i++) {
        wchar_t line[3000];
        int before = failures;
        swprintf(line, 3000,
                 L"cmd.exe /d /c \"del /q /f /s \"%ls\\%ls\" >nul 2>&1 & \"%ls\" create after.txt "
                 L"& \"%ls\" exit 6\"",
                 join(base, L"session"), patterns[i], probe64, probe64);
        outcome o = run_typed(NULL, line);
        CHECK(o.tool_code == 0 && o.record.code == 6 && o.left == 0);
        CHECK(GetFileAttributesW(in_home(L"after.txt")) != INVALID_FILE_ATTRIBUTES);
        size_t dropped = 0;
        for (size_t k = 0; k < o.record.count; k++) {
            const rt_event *e = &o.record.events[k];
            dropped += e->type == RT_EVENT_GAP && e->u.gap.reason == RT_GAP_DROPPED;
        }
        CHECK(dropped == 1);
        if (failures != before) dump(&o, 100);
        release(&o);
    }
}

/* The command may delete or rename the directory in which Runtell was started. */
static void test_directory(void) {
    static const wchar_t *const commands[] = {L"rd inner", L"ren inner other"};
    wchar_t outside[MAX_PATH], runtell[MAX_PATH], line[2000];
    wcscpy(outside, home);
    wcscpy(runtell, join(library_dir, L"..\\..\\bin\\runtell.exe"));
    for (size_t i = 0; i < COUNT(commands); i++) {
        /* On its own, and as the whole program with a record that has nowhere to go. */
        for (int whole = 0; whole < 2; whole++) {
            swprintf(home, MAX_PATH, L"%ls\\inner", outside);
            CreateDirectoryW(home, NULL);
            swprintf(line, 2000, L"cmd.exe /d /c \"cd .. & %ls\"", commands[i]);
            if (whole) {
                wchar_t with[2000];
                swprintf(with, 2000, L"\"%ls\" -o runtell-test.rec %ls", runtell, line);
                CHECK(run_line(with, L"out.txt", NULL, NULL) == 0);
            } else {
                outcome o = run_typed(NULL, line);
                CHECK(o.tool_code == 0 && o.record.code == 0 && o.output[0] == '\0');
                release(&o);
            }
            CHECK(GetFileAttributesW(home) == INVALID_FILE_ATTRIBUTES);
            RemoveDirectoryW(home);
            wcscpy(home, outside);
            RemoveDirectoryW(in_home(L"other"));
        }
    }
    CHECK(GetFileAttributesW(L"C:\\Windows\\System32\\runtell-test.rec") ==
          INVALID_FILE_ATTRIBUTES);

    /* If it is still there, the record goes there. */
    swprintf(line, 2000, L"\"%ls\" -o runtell-test.rec \"%ls\" exit 5", runtell, probe64);
    CHECK(run_line(line, L"out.txt", NULL, NULL) == 5);
    CHECK(GetFileAttributesW(in_home(L"runtell-test.rec")) != INVALID_FILE_ATTRIBUTES);
}

/* What a process does not need of its segment is given back when it ends. */
static void test_disk(void) {
    int before = failures;
    outcome o = RUN(probe64, L"spawn-many", L"60");
    CHECK(o.tool_code == 0 && o.record.code == 0 && o.left == 0);
    CHECK(count_type(&o, RT_EVENT_PROCESS) == 61 && count_type(&o, RT_EVENT_EXIT) == 61 &&
          count_type(&o, RT_EVENT_GAP) == 0);
    printf("60 processes took %llu KiB\n", o.disk / 1024);
    CHECK(o.disk < 10u << 20);
    if (failures != before) dump(&o, 0);
    release(&o);
}

static bool appears(const wchar_t *path) {
    for (int i = 0; i < 1000; i++) {
        if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) return true;
        Sleep(10);
    }
    return false;
}

/*
 * Runtell is killed. The command goes on and can start programs, and its session
 * directory can be deleted at once and does not come back.
 */
static void test_killed(void) {
    STARTUPINFOW startup = {sizeof startup};
    PROCESS_INFORMATION info;
    static wchar_t line[4000];
    wchar_t session[MAX_PATH], mark[MAX_PATH];
    wcscpy(session, join(base, L"session"));
    wcscpy(mark, in_home(L"linger.txt"));
    CreateDirectoryW(session, NULL);
    swprintf(line, 4000,
             L"\"%ls\" \"%ls\" \"%ls\" \"%ls\" cmd.exe /c \"\"%ls\" linger 100 & "
             L"\"%ls\" create after.txt\"",
             observe, library_dir, session, join(base, L"out.rec"), probe64, probe64);
    if (!CreateProcessW(NULL, line, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, home, &startup,
                        &info)) {
        die("cannot start");
    }
    CHECK(appears(mark));
    CHECK(GetFileAttributesW(join(session, L"live")) != INVALID_FILE_ATTRIBUTES);
    TerminateProcess(info.hProcess, 1);
    WaitForSingleObject(info.hProcess, INFINITE);
    CloseHandle(info.hProcess);
    CloseHandle(info.hThread);
    CHECK(GetFileAttributesW(join(session, L"live")) == INVALID_FILE_ATTRIBUTES);
    CHECK(remove_tree(session) == 0);
    DeleteFileW(mark);
    CHECK(appears(mark)); /* so the command was still running */
    CHECK(appears(in_home(L"after.txt")));
    CHECK(GetFileAttributesW(session) == INVALID_FILE_ATTRIBUTES);
}

static void test_leave(void) {
    int before = failures;
    outcome o = RUN(probe64, L"leave", L"1000");
    printf("returned after %.0f ms, %d files left in the session directory\n", o.ms, o.left);
    CHECK(o.tool_code == 0 && o.record.code == 0 && o.left == 0 && o.ms < 10000);
    check_tree(&o, "probe64.exe leave 1000 = 0\n"
                   "  probe64.exe linger 1000 = ?\n"
                   "gap running 15\n");
    CHECK(count_type(&o, RT_EVENT_GAP) == 1 &&
          o.record.events[o.record.count - 1].type == RT_EVENT_GAP);
    char *seen = own_files(&o, true);
    CHECK(strstr(seen, "write ok linger.txt\n") != NULL);
    if (failures != before) dump(&o, 100);
    free(seen);
    release(&o);

    /* This one ends soon after the command, and Runtell waits for it for a moment. */
    before = failures;
    DeleteFileW(in_home(L"linger.txt"));
    o = RUN(probe64, L"leave", L"2");
    CHECK(o.tool_code == 0 && o.record.code == 0 && o.left == 0);
    check_tree(&o, "probe64.exe leave 2 = 0\n"
                   "  probe64.exe linger 2 = 0\n");
    if (failures != before) dump(&o, 100);
    release(&o);
}

static BOOL WINAPI ignore_control(DWORD event) {
    (void)event;
    return TRUE;
}

/*
 * Presses Ctrl+C or Ctrl+Break in a console that only Runtell and its command share with
 * us. The command must get it, and Runtell must stay alive and save the record.
 */
static void press(DWORD event, DWORD expected, const wchar_t *const *argv) {
    wchar_t line[3000] = L"";
    STARTUPINFOW startup = {sizeof startup};
    PROCESS_INFORMATION info;
    DWORD code = 0;
    for (int i = 0; argv[i]; i++) {
        quote(line, argv[i]);
        wcscat(line, L" ");
    }
    DeleteFileW(in_home(L"ready.txt"));
    DeleteFileW(join(base, L"out.rec"));
    SetConsoleCtrlHandler(NULL, FALSE); /* or the command would ignore it from the start */
    if (!CreateProcessW(NULL, line, NULL, NULL, FALSE, 0, NULL, home, &startup, &info)) {
        die("cannot start");
    }
    for (int i = 0; i < 100; i++) {
        if (GetFileAttributesW(in_home(L"ready.txt")) != INVALID_FILE_ATTRIBUTES) break;
        Sleep(100);
    }
    Sleep(200);
    CHECK(GenerateConsoleCtrlEvent(event, 0));
    CHECK(WaitForSingleObject(info.hProcess, 20000) == WAIT_OBJECT_0);
    GetExitCodeProcess(info.hProcess, &code);
    rt_record record;
    rt_error err = {RT_OK, 0, ""};
    FILE *f = _wfopen(join(base, L"out.rec"), L"rbN");
    if (code != expected || !f || rt_record_read(f, &record, &err) != RT_OK) {
        printf("event %lu: %ls ended with %lu %s\n", event, argv[0], code, err.message);
        failures++;
    } else {
        CHECK(record.complete && record.code == 33);
        rt_record_free(&record);
    }
    if (f) fclose(f);
    CloseHandle(info.hProcess);
    CloseHandle(info.hThread);
}

/* How often a program was started where we could not follow. */
static size_t count_unseen(const outcome *o) {
    size_t n = 0;
    for (size_t i = 0; i < o->record.count; i++) {
        const rt_event *e = &o->record.events[i];
        n += e->type == RT_EVENT_GAP && e->u.gap.reason == RT_GAP_PROTECTED &&
             e->u.gap.lost == RT_LOST_CHILDREN;
    }
    return n;
}

static void check_unseen(outcome o, size_t expected) {
    int before = failures;
    CHECK(o.tool_code == 0 && count_unseen(&o) == expected);
    CHECK(count_type(&o, RT_EVENT_GAP) == expected);
    if (failures != before) dump(&o, 200);
    release(&o);
}

/* Services start programs that we cannot see. Asking them must not go unnoticed. */
static void test_services(void) {
    wchar_t reload[MAX_PATH]; /* also asks for a service, but only the second advapi32.dll */
    const wchar_t *each[] = {L"C:\\Windows\\System32\\sc.exe", L"C:\\Windows\\SysWOW64\\sc.exe",
                             reload};
    static const wchar_t service[] = L"seclogon"; /* harmless and usually not running */
    outcome o;
    wcscpy(wcsrchr(wcscpy(reload, probe64), L'\\') + 1, L"reload64.exe");
    for (size_t i = 0; i < COUNT(each); i++) {
        bool started = false;
        check_unseen(RUN(each[i], L"query", service), 0);
        for (int k = 0; k < 100 && !started; k++) {
            static wchar_t line[200];
            swprintf(line, 200, L"sc.exe stop %ls", service);
            run_line(line, L"plain.txt", NULL, NULL);
            o = RUN(each[i], L"start", service);
            started = o.record.code == 0;
            check_unseen(o, started ? 1 : 0);
        }
        CHECK(started);
        check_unseen(RUN(each[i], L"start", service), 0); /* it is running already */
    }

    /* The Task Scheduler, even if it is only asked what there is. */
    check_unseen(RUN(L"schtasks.exe", L"/query", L"/tn", L"no such task"), 1);

    /* WMI, from a thread without windows and from one with them. */
    const wchar_t *powershell[] = {L"powershell.exe", L"-NoProfile", L"-Command", NULL, NULL};
    powershell[3] = L"$null = Get-CimInstance Win32_ComputerSystem";
    check_unseen(run_as(NULL, powershell), 0);
    powershell[3] = L"$null = Invoke-CimMethod Win32_Process -MethodName Create "
                    L"-Arguments @{CommandLine = 'cmd.exe /c exit'}";
    check_unseen(run_as(NULL, powershell), 1);
    if (GetFileAttributesW(L"C:\\Windows\\System32\\vbscript.dll") != INVALID_FILE_ATTRIBUTES) {
        save(L"wmi.vbs", "GetObject(\"winmgmts:Win32_Process\").Create \"cmd.exe /c exit\", Null, "
                         "Null, 0\n");
        check_unseen(RUN(L"cscript.exe", L"//nologo", L"wmi.vbs"), 1);
    } else {
        printf("no VBScript\n");
    }

    o = RUN(L"wsl.exe", L"--status");
    CHECK(o.tool_code == 127 || count_unseen(&o) >= 1); /* it may start another wsl.exe */
    release(&o);
}

/* The shell starts most programs itself, but asks others to open some things. */
static void test_shell(void) {
    /* Settings is an app, and those are started by a service. */
    static const wchar_t *const ways[] = {L"ShellExecuteW", L"ShellExecuteA", L"ShellExecuteExW",
                                          L"ShellExecuteExA"};
    for (size_t i = 0; i < COUNT(ways); i++) {
        outcome o = RUN(probe64, L"open", ways[i]);
        printf("%ls: %s", ways[i], o.output);
        check_unseen(o, strstr(o.output, "opened") ? 1 : 0);
    }

    /* With administrator rights already there, the shell does not need the service. */
    int before = failures;
    outcome o = RUN(probe64, L"spawn-elevated");
    printf("%s", o.output);
    CHECK(o.tool_code == 0 && count_type(&o, RT_EVENT_PROCESS) + count_unseen(&o) == 2);
    if (failures != before) dump(&o, 200);
    release(&o);
}

static void test_control(void) {
    static const DWORD events[] = {CTRL_C_EVENT, CTRL_BREAK_EVENT};
    wchar_t session[MAX_PATH], record[MAX_PATH], runtell[MAX_PATH];
    wcscpy(session, join(base, L"session"));
    wcscpy(record, join(base, L"out.rec"));
    wcscpy(runtell, join(library_dir, L"..\\..\\bin\\runtell.exe"));
    const wchar_t *alone[] = {observe, library_dir, session, record, probe64, L"control", NULL};
    const wchar_t *whole[] = {runtell, L"-o", record, probe64, L"control", NULL};
    FreeConsole();
    if (!AllocConsole()) die("console");
    SetConsoleCtrlHandler(ignore_control, TRUE);
    for (size_t i = 0; i < COUNT(events); i++) {
        CreateDirectoryW(session, NULL);
        press(events[i], 0, alone);
        remove_tree(session);
        press(events[i], 33, whole);
    }
}

/* ---- Without administrator rights ---- */

static DWORD integrity(HANDLE token) {
    char space[200];
    DWORD size;
    TOKEN_MANDATORY_LABEL *label = (TOKEN_MANDATORY_LABEL *)(void *)space;
    if (!GetTokenInformation(token, TokenIntegrityLevel, space, sizeof space, &size)) return 0;
    return *GetSidSubAuthority(label->Label.Sid, *GetSidSubAuthorityCount(label->Label.Sid) - 1u);
}

/* What an administrator's programs get if they were not started "as administrator". */
static HANDLE restricted_token(void) {
    HANDLE token, limited;
    SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
    SID_AND_ATTRIBUTES administrators = {NULL, 0};
    TOKEN_MANDATORY_LABEL medium;
    TOKEN_DEFAULT_DACL access;
    PSECURITY_DESCRIPTOR descriptor;
    union {
        TOKEN_USER user;
        char space[200];
    } u;
    wchar_t *sid, text[300];
    DWORD size;
    BOOL present, defaulted;
    memset(&medium, 0, sizeof medium);
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &token)) die("token");
    AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0,
                             0, 0, 0, &administrators.Sid);
    if (!CreateRestrictedToken(token, DISABLE_MAX_PRIVILEGE | LUA_TOKEN, 1, &administrators, 0,
                               NULL, 0, NULL, &limited)) {
        die("CreateRestrictedToken");
    }
    if (!ConvertStringSidToSidW(L"S-1-16-8192", &medium.Label.Sid)) die("sid");
    medium.Label.Attributes = SE_GROUP_INTEGRITY;
    if (!SetTokenInformation(limited, TokenIntegrityLevel, &medium, sizeof medium)) {
        die("integrity");
    }
    /* New objects belong to the user, not to the administrators. */
    if (!GetTokenInformation(limited, TokenUser, &u, sizeof u, &size) ||
        !ConvertSidToStringSidW(u.user.User.Sid, &sid)) {
        die("user");
    }
    swprintf(text, 300, L"D:(A;;GA;;;SY)(A;;GA;;;%ls)", sid);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(text, SDDL_REVISION_1, &descriptor,
                                                              NULL) ||
        !GetSecurityDescriptorDacl(descriptor, &present, &access.DefaultDacl, &defaulted) ||
        !SetTokenInformation(limited, TokenDefaultDacl, &access, sizeof access)) {
        die("default access");
    }
    printf("integrity %lu, restricted %lu\n", integrity(token), integrity(limited));
    return limited;
}

static void set_access(const wchar_t *path, const wchar_t *rights) {
    wchar_t line[2000];
    swprintf(line, 2000, L"icacls.exe \"%ls\" %ls /q", path, rights);
    if (run_line(line, L"icacls.txt", NULL, NULL) != 0) {
        printf("icacls: %s", load(join(base, L"icacls.txt")));
        failures++;
    }
}

/*
 * The runner's user is an administrator. With this token the same user has neither the
 * group nor the privileges, as the attempt to write to C:\Windows shows.
 */
static void test_restricted(void) {
    HANDLE token = restricted_token();
    int before = failures;
    outcome o;
    const wchar_t *files[] = {probe64, L"files", NULL};
    const wchar_t *forbidden[] = {probe64, L"create", L"C:\\Windows\\runtell-test.txt", NULL};
    const wchar_t *mixed[] = {probe64, L"spawn", probe32, L"spawn", probe64, L"create", L"x.txt",
                              NULL};
    const wchar_t *npm[] = {L"npm", L"--version", NULL};

    prepare_files();
    set_access(home, L"/grant *S-1-1-0:(OI)(CI)F /t");
    o = run_as(token, files);
    CHECK(o.tool_code == 0 && o.record.code == 0 && o.left == 0);
    check_files(&o, files_expected);
    CHECK(count_type(&o, RT_EVENT_GAP) == 0);
    if (failures != before) dump(&o, 100);
    release(&o);

    before = failures;
    o = run_as(token, mixed);
    CHECK(o.tool_code == 0 && o.record.code == 0 && o.left == 0);
    check_tree(&o, "probe64.exe spawn probe32.exe spawn probe64.exe create x.txt = 0\n"
                   "  probe32.exe spawn probe64.exe create x.txt = 0\n"
                   "    probe64.exe create x.txt = 0\n");
    check_files(&o, "write ok x.txt\n");
    if (failures != before) dump(&o, 100);
    release(&o);

    before = failures;
    o = run_as(token, forbidden);
    CHECK(o.tool_code == 0 && o.record.code == 1);
    CHECK(count_file(&o, RT_FILE_WRITE, RT_RESULT_DENIED, "C:\\Windows\\runtell-test.txt") == 1);
    if (failures != before) dump(&o, 100);
    release(&o);

    before = failures;
    o = run_as(token, npm);
    CHECK(o.tool_code == 0 && o.record.code == 0 && count_type(&o, RT_EVENT_GAP) == 0);
    printf("npm --version: %zu events\n", o.record.count);
    if (failures != before) dump(&o, 100);
    release(&o);

    /* Files of somebody else: the same actions, now refused. */
    before = failures;
    prepare_files();
    set_access(home, L"/inheritance:r /grant:r *S-1-5-32-544:(OI)(CI)F *S-1-1-0:(OI)(CI)RX");
    o = run_as(token, files);
    /* Windows itself tries several times in CopyFile before it gives up. */
    compare_files(&o, true, "write denied write.txt\n"
                    "read ok read.txt\n"
                    "read missing read-missing.txt\n"
                    "read missing no-dir\\read.txt\n"
                    "write denied both.txt\n"
                    "read denied both.txt\n"
                    "write denied append.txt\n"
                    "write error both.txt\n"
                    "probe ok stat.txt\n"
                    "probe missing stat-missing.txt\n"
                    "probe ok stat-ex.txt\n"
                    "probe ok stat-open.txt\n"
                    "list ok list\n"
                    "list missing list-missing\n"
                    "probe ok list\\one.txt\n"
                    "mkdir denied made\n"
                    "rename missing made -> moved\n"
                    "delete missing moved\n"
                    "delete denied delete.txt\n"
                    "delete missing delete-missing.txt\n"
                    "rename denied rename.txt -> renamed.txt\n"
                    "read ok copy.txt\n"
                    "write denied copied.txt\n"
                    "read denied copied.txt\n"
                    "probe denied copy.txt\n"
                    "probe denied locked.txt\n"
                    "write denied locked.txt\n"
                    "write denied temporary.txt\n"
                    "read ok read-c.txt\n");
    if (failures != before) dump(&o, 100);
    release(&o);
}

/* ---- Where the library is ---- */

static const wchar_t *copy_library(const wchar_t *name) {
    static wchar_t copy[MAX_PATH];
    wcscpy(copy, join(base, name));
    CreateDirectoryW(copy, NULL);
    if (!CopyFileW(join(library_dir, L"runtell64.dll"), join(copy, L"runtell64.dll"), FALSE) ||
        !CopyFileW(join(library_dir, L"runtell32.dll"), join(copy, L"runtell32.dll"), FALSE)) {
        die("copy");
    }
    return copy;
}

/*
 * A library that cannot be loaded would keep the program from starting. So whatever is
 * wrong with it, the program must run and the record must say what is missing.
 */
static void test_library(void) {
    const wchar_t *original = library_dir;
    int before = failures;

    /* A path that is not ASCII works if the disk has short names for it. */
    library_dir = copy_library(L"\u0431\u0438\u0431\u043b\u0438\u043e\u0442\u0435\u043a\u0438");
    wchar_t brief[MAX_PATH] = L"";
    GetShortPathNameW(library_dir, brief, MAX_PATH);
    bool ascii = brief[0] != L'\0';
    for (int i = 0; brief[i]; i++) ascii = ascii && brief[i] < 128;
    outcome o = RUN(probe64, L"create", L"x.txt");
    CHECK(o.tool_code == 0 && o.record.code == 0 && o.left == 0);
    printf("short path: %s\n", ascii ? "yes" : "no");
    check_tree(&o, ascii ? "probe64.exe create x.txt = 0\n"
                         : "probe64.exe create x.txt = 0\ngap inject 15\n");
    check_files(&o, ascii ? "write ok x.txt\n" : "");
    if (failures != before) dump(&o, 100);
    release(&o);

    /* The child may not read our library. */
    before = failures;
    library_dir = original;
    library_dir = copy_library(L"private");
    set_access(library_dir, L"/inheritance:r /grant *S-1-5-32-544:(OI)(CI)F");
    set_access(join(library_dir, L"*"), L"/reset");
    o = RUN(probe64, L"spawn-limited");
    CHECK(o.tool_code == 0 && o.record.code == 0 && o.left == 0);
    CHECK(strcmp(o.output, "ended with 21\r\n") == 0);
    check_tree(&o, "probe64.exe spawn-limited = 0\n"
                   "  probe64.exe exit 21 = 21\n"
                   "gap protected 15\n");
    if (failures != before) dump(&o, 100);
    release(&o);

    /* No library at all, and one that is not a library. */
    static const char *const contents[] = {NULL, "not a library"};
    for (int i = 0; i < 2; i++) {
        before = failures;
        library_dir = join(base, L"broken");
        CreateDirectoryW(library_dir, NULL);
        if (contents[i]) {
            FILE *f = _wfopen(join(library_dir, L"runtell64.dll"), L"wbN");
            if (!f) die("broken library");
            fputs(contents[i], f);
            fclose(f);
        }
        o = RUN(probe64, L"exit", L"22");
        CHECK(o.tool_code == 0 && o.record.code == 22);
        check_tree(&o, "probe64.exe exit 22 = 22\ngap inject 15\n");
        if (failures != before) dump(&o, 100);
        release(&o);
    }
    library_dir = original;

    /* Without the 32-bit library only the 32-bit program is not seen. */
    before = failures;
    library_dir = copy_library(L"only64");
    DeleteFileW(join(library_dir, L"runtell32.dll"));
    o = RUN(probe64, L"spawn", probe32, L"exit", L"23");
    CHECK(o.tool_code == 0 && o.record.code == 0);
    check_tree(&o, "probe64.exe spawn probe32.exe exit 23 = 0\n"
                   "  probe32.exe exit 23 = 23\n"
                   "gap arch 15\n");
    if (failures != before) dump(&o, 100);
    release(&o);
}

/* Rules under which Windows would refuse our library, and the program with it. */
static void test_policies(void) {
    static const wchar_t *const shells[] = {L"C:\\Windows\\System32\\cmd.exe",
                                            L"C:\\Windows\\SysWOW64\\cmd.exe"};
    static const struct {
        const char *name;
        DWORD64 first, second;
        bool remote, low; /* seen if the library is on another computer, or marked as low */
    } each[] = {
        {"no remote images",
         PROCESS_CREATION_MITIGATION_POLICY_IMAGE_LOAD_NO_REMOTE_ALWAYS_ON, 0, false, true},
        {"no low label images",
         PROCESS_CREATION_MITIGATION_POLICY_IMAGE_LOAD_NO_LOW_LABEL_ALWAYS_ON, 0, false, false},
        {"strict control flow guard", 0, 1ull << 8, true, true},
    };
    const wchar_t *places[3] = {library_dir, NULL, copy_library(L"low")};
    wchar_t remote[MAX_PATH], low[MAX_PATH];
    wcscpy(low, places[2]);
    places[2] = low;
    set_access(join(low, L"*"), L"/setintegritylevel low");
    swprintf(remote, MAX_PATH, L"\\\\localhost\\%lc$%ls", library_dir[0], library_dir + 2);
    if (GetFileAttributesW(remote) != INVALID_FILE_ATTRIBUTES) places[1] = remote;
    else printf("no shares\n");

    for (size_t place = 0; place < COUNT(places); place++) {
        if (!places[place]) continue;
        library_dir = places[place];
        for (size_t i = 0; i < COUNT(each) * COUNT(shells); i++) {
            size_t policy = i / COUNT(shells);
            const wchar_t *shell = shells[i % COUNT(shells)];
            bool seen = place == 0 || (place == 1 ? each[policy].remote : each[policy].low);
            wchar_t first[30], second[30];
            char expected[400];
            int before = failures;
            swprintf(first, 30, L"0x%llx", each[policy].first);
            swprintf(second, 30, L"0x%llx", each[policy].second);
            outcome o = RUN(probe64, L"policy", first, second, shell, L"/c", L"exit", L"19");
            CHECK(o.tool_code == 0 && o.record.code == 0 && o.left == 0);
            CHECK(strcmp(o.output, "ended with 19\r\n") == 0);
            snprintf(expected, sizeof expected,
                     "probe64.exe policy %ls %ls cmd.exe /c exit 19 = 0\n"
                     "  cmd.exe /c exit 19 = 19\n%s",
                     first, second, seen ? "" : "gap protected 15\n");
            check_tree(&o, expected);
            if (failures != before) {
                printf("%s, library in %ls\n", each[policy].name, library_dir);
                dump(&o, 30);
            }
            release(&o);
        }
    }
}

/* ---- Real programs ---- */

static void summary(const outcome *o) {
    char *processes = tree(o);
    size_t n[RT_FILE_RENAME + 1] = {0};
    for (size_t i = 0; i < o->record.count; i++) {
        if (o->record.events[i].type == RT_EVENT_FILE) n[o->record.events[i].u.file.op]++;
    }
    printf("%s", processes);
    for (int i = 0; i <= RT_FILE_RENAME; i++) printf("%s %zu, ", rt_file_op_name(i), n[i]);
    printf("%zu events\n", o->record.count);
    free(processes);
}

static double middle(double *ms, int n) {
    for (int i = 0; i < n; i++) {
        for (int k = i + 1; k < n; k++) {
            if (ms[k] < ms[i]) {
                double swap = ms[i];
                ms[i] = ms[k];
                ms[k] = swap;
            }
        }
    }
    return ms[n / 2];
}

static void test_real(void) {
    wchar_t probe_exit[1000], probe_spawn[1000];
    swprintf(probe_exit, 1000, L"\"%ls\" exit 0", probe64);
    swprintf(probe_spawn, 1000, L"\"%ls\" spawn \"%ls\" exit 0", probe64, probe64);
    const struct {
        const wchar_t *plain; /* the same command for cmd.exe */
        const wchar_t *argv[8];
        int rounds;
        const wchar_t *creates; /* undone before every round; the output has times in it */
    } each[] = {
        {probe_exit, {probe64, L"exit", L"0"}, 21, NULL},
        {probe_spawn, {probe64, L"spawn", probe64, L"exit", L"0"}, 21, NULL},
        {L"cmd /d /s /c \"npm --version\"", {L"npm", L"--version"}, 3},
        {L"cmd /d /s /c \"npm run hello\"", {L"npm", L"run", L"hello"}, 1},
        {L"cmd /d /s /c \"npm install ./dep --no-audit --no-fund\"",
         {L"npm", L"install", L"./dep", L"--no-audit", L"--no-fund"},
         1,
         L"node_modules"},
        {L"node hello.js", {L"node", L"hello.js"}, 5},
        {L"git status", {L"git", L"status"}, 5},
        {L"git log --oneline", {L"git", L"log", L"--oneline"}, 1},
        {L"python hello.py", {L"python", L"hello.py"}, 1},
        {L"powershell -NoProfile -File hello.ps1",
         {L"powershell", L"-NoProfile", L"-File", L"hello.ps1"},
         1},
        {L"C:\\Windows\\SysWOW64\\WindowsPowerShell\\v1.0\\powershell -NoProfile -File hello.ps1",
         {L"C:\\Windows\\SysWOW64\\WindowsPowerShell\\v1.0\\powershell", L"-NoProfile", L"-File",
          L"hello.ps1"},
         1},
        {L"pwsh -NoProfile -File hello.ps1", {L"pwsh", L"-NoProfile", L"-File", L"hello.ps1"}, 1},
        {L"\"C:\\Program Files\\Git\\bin\\sh.exe\" hello.sh",
         {L"C:\\Program Files\\Git\\bin\\sh.exe", L"hello.sh"},
         1},
        {L"\"C:\\Program Files\\Git\\bin\\sh.exe\" forks.sh",
         {L"C:\\Program Files\\Git\\bin\\sh.exe", L"forks.sh"},
         1},
        {L"C:\\Windows\\Microsoft.NET\\Framework64\\v4.0.30319\\csc /nologo hello.cs",
         {L"C:\\Windows\\Microsoft.NET\\Framework64\\v4.0.30319\\csc", L"/nologo", L"hello.cs"},
         1},
        {L".\\hello.exe", {L".\\hello.exe"}, 1},
        {L"C:\\Windows\\Microsoft.NET\\Framework\\v4.0.30319\\csc /nologo /platform:x86 hello.cs",
         {L"C:\\Windows\\Microsoft.NET\\Framework\\v4.0.30319\\csc", L"/nologo",
          L"/platform:x86", L"hello.cs"},
         1},
        {L".\\hello.exe", {L".\\hello.exe"}, 1},
    };
    static const char package[] = "{\"name\":\"x\",\"version\":\"1.0.0\","
                                  "\"scripts\":{\"hello\":\"node hello.js\"}}\n";
    save(L"package.json", package);
    save(L"hello.js", "console.log('hello from node', require('fs').readFileSync('data.txt', "
                      "'utf8').trim())\nprocess.exitCode = 5\n");
    save(L"hello.py", "import subprocess, sys\nprint('hello', open('data.txt').read())\n"
                      "sys.stdout.flush()\n"
                      "sys.exit(subprocess.call([sys.executable, '-c', 'exit(6)']))\n");
    save(L"hello.ps1", "Get-Content data.txt | ForEach-Object { \"hello $_\" }\nexit 7\n");
    save(L"hello.sh", "echo hello $(cat data.txt | tr a-z A-Z)\n(exit 3) || echo subshell $?\n"
                      "for i in 1 2 3; do ls data.txt | wc -l; done\n"
                      "printf '%s\\n' b a | sort > sorted.txt; cat sorted.txt\nexit 8\n");
    save(L"forks.sh", "n=0; for i in $(seq 60); do n=$((n + $(echo 1 | cat))); done; echo $n\n"
                      "trap 'echo trapped' EXIT; (sleep 0.1; echo background) & wait\n"
                      "f() { while read x; do echo \"$x\"; done; }; seq 5 | f | tail -1\n");
    CreateDirectoryW(in_home(L"dep"), NULL);
    save(L"dep\\package.json", "{\"name\":\"dep\",\"version\":\"1.0.0\",\"scripts\":"
                               "{\"postinstall\":\"node -e \\\"0\\\"\"}}\n");
    save(L"hello.cs", "class P { static int Main() { System.Console.WriteLine("
                      "System.IO.File.ReadAllText(\"data.txt\")); return 9; } }\n");
    save(L"data.txt", "data\n");
    wchar_t line[1000] = L"cmd.exe /c git init -q . && git -c user.name=t -c user.email=t@t "
                         L"commit -q --allow-empty -m first";
    run_line(line, L"plain.txt", NULL, NULL);

    for (size_t i = 0; i < COUNT(each); i++) {
        double with[20], without[20];
        printf("\n=== %ls\n", each[i].plain);
        int before = failures;
        for (int round = 0; round < each[i].rounds; round++) {
            wcscpy(line, each[i].plain); /* CreateProcess writes to it */
            DWORD code = run_line(line, L"plain.txt", NULL, &without[round]);
            char *plain = load(join(base, L"plain.txt"));
            if (each[i].creates) {
                CHECK(remove_tree(in_home(each[i].creates)) == 0);
                DeleteFileW(in_home(L"package-lock.json"));
                save(L"package.json", package);
            }
            outcome o = run_as(NULL, each[i].argv);
            with[round] = o.ms;
            bool same = each[i].creates ? GetFileAttributesW(in_home(each[i].creates)) !=
                                              INVALID_FILE_ATTRIBUTES
                                        : strcmp(o.output, plain) == 0;
            if (o.tool_code != 0 || o.record.code != code || !same) {
                printf("different: exit code %lu without Runtell\n--- output without Runtell\n%s",
                       code, plain);
                failures++;
            }
            if (round == 0) summary(&o);
            if (failures != before) {
                dump(&o, 30);
                round = each[i].rounds;
            }
            free(plain);
            release(&o);
        }
        if (failures == before) {
            printf("%.1f ms without Runtell, %.1f ms with it\n",
                   middle(without, each[i].rounds), middle(with, each[i].rounds));
        }
    }
}

/* ---- */

int wmain(int argc, wchar_t **argv) {
    static const struct {
        const wchar_t *name;
        void (*run)(void);
    } tests[] = {
        {L"arguments", test_arguments},
        {L"changes", test_changes},
        {L"control", test_control},
        {L"crash", test_crash},
        {L"damaged", test_damaged},
        {L"deleted", test_deleted},
        {L"directory", test_directory},
        {L"disk", test_disk},
        {L"existed", test_existed},
        {L"files", test_files},
        {L"killed", test_killed},
        {L"leave", test_leave},
        {L"libraries", test_libraries},
        {L"library", test_library},
        {L"lookup", test_lookup},
        {L"names", test_names},
        {L"orphans", test_orphans},
        {L"policies", test_policies},
        {L"processes", test_processes},
        {L"real", test_real},
        {L"relative", test_relative},
        {L"restricted", test_restricted},
        {L"services", test_services},
        {L"shell", test_shell},
        {L"signed", test_signed},
        {L"split", test_split},
        {L"threads", test_threads},
        {L"typed", test_typed},
        {L"unfinished", test_unfinished},
        {L"waiting", test_waiting},
        {L"watching", test_watching},
        {L"wow64", test_wow64},
    };
    if (argc != 6) {
        printf("usage: test_windows <test> <observe> <library dir> <probe dir> <scratch dir>\n");
        return 2;
    }
    setvbuf(stdout, NULL, _IONBF, 0);
    SetConsoleCtrlHandler(ignore_control, TRUE);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    wchar_t *paths[4];
    for (int i = 0; i < 4; i++) {
        paths[i] = _wfullpath(NULL, argv[i + 2], 0);
        if (!paths[i]) die("path");
    }
    observe = paths[0];
    library_dir = paths[1];
    swprintf(probe64, MAX_PATH, L"%ls\\probe64.exe", paths[2]);
    swprintf(probe32, MAX_PATH, L"%ls\\probe32.exe", paths[2]);
    CreateDirectoryW(paths[3], NULL);
    swprintf(base, MAX_PATH, L"%ls\\%ls", paths[3], argv[1]);
    swprintf(home, MAX_PATH, L"%ls\\home", base);
    remove_tree(base);
    if (!CreateDirectoryW(base, NULL) || !CreateDirectoryW(home, NULL)) die("scratch directory");
    SetCurrentDirectoryW(home);
    rt_utf8(home_utf8, home, wcslen(home));

    for (size_t i = 0; i < COUNT(tests); i++) {
        if (wcscmp(tests[i].name, argv[1]) != 0) continue;
        tests[i].run();
        if (failures) printf("%d checks failed\n", failures);
        return failures ? 1 : 0;
    }
    printf("no such test\n");
    return 2;
}
