#include "run.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

const wchar_t *observe, *library_dir;
wchar_t probe64[MAX_PATH], probe32[MAX_PATH];
wchar_t base[MAX_PATH], home[MAX_PATH];
char home_utf8[MAX_PATH * 3];
const char *secret;
int failures;

void die(const char *what) {
    printf("%s: error %lu\n", what, GetLastError());
    exit(1);
}

/* ---- Files ---- */

const wchar_t *join(const wchar_t *directory, const wchar_t *name) {
    static wchar_t buffers[8][MAX_PATH * 2];
    static int next;
    wchar_t *path = buffers[next++ % 8];
    swprintf(path, MAX_PATH * 2, L"%ls\\%ls", directory, name);
    return path;
}

const wchar_t *in_home(const wchar_t *name) {
    return join(home, name);
}

void save(const wchar_t *name, const char *text) {
    FILE *f = _wfopen(in_home(name), L"wbN");
    if (!f) die("save");
    fputs(text, f);
    fclose(f);
}

char *load(const wchar_t *path) {
    char *text = calloc(1, 1 << 20);
    FILE *f = _wfopen(path, L"rbN");
    if (!text) die("memory");
    if (!f) return text;
    fread(text, 1, (1 << 20) - 1, f);
    fclose(f);
    return text;
}

int remove_tree(const wchar_t *path) {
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

void quote(wchar_t *line, const wchar_t *text) {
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
DWORD run_line(wchar_t *line, const wchar_t *output, HANDLE token, double *ms) {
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

/* Whether a file has `text` in it, in UTF-8 or as Windows writes it in memory. */
static bool contains(const wchar_t *path, const char *text) {
    size_t length = strlen(text), size = 0, n;
    char wide[200], *data = NULL, buffer[4096];
    FILE *f = _wfopen(path, L"rbN");
    if (!f) return false;
    while ((n = fread(buffer, 1, sizeof buffer, f)) > 0) {
        char *more = realloc(data, size + n);
        if (!more) die("memory");
        data = more;
        memcpy(data + size, buffer, n);
        size += n;
    }
    fclose(f);
    for (size_t i = 0; i < length; i++) {
        wide[2 * i] = text[i];
        wide[2 * i + 1] = '\0';
    }
    bool found = false;
    for (size_t i = 0; i + length <= size && !found; i++) {
        found = memcmp(data + i, text, length) == 0 ||
                (i + 2 * length <= size && memcmp(data + i, wide, 2 * length) == 0);
    }
    free(data);
    return found;
}

/* Looks for the secret in all that Runtell has written. */
static void look_for_secret(void) {
    wchar_t session[MAX_PATH];
    WIN32_FIND_DATAW found;
    int files = 0;
    wcscpy(session, join(base, L"session"));
    HANDLE search = FindFirstFileW(join(session, L"*"), &found);
    if (search == INVALID_HANDLE_VALUE) die("session directory");
    do {
        if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        files++;
        if (contains(join(session, found.cFileName), secret)) {
            printf("the secret is in %ls\n", found.cFileName);
            failures++;
        }
    } while (FindNextFileW(search, &found));
    FindClose(search);
    CHECK(files > 0);
    CHECK(!contains(join(base, L"out.rec"), secret));
}

/* `command` is a command line, passed on as it is. */
outcome run_typed(HANDLE token, const wchar_t *command) {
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
    if (secret) look_for_secret();
    o.disk = disk_space(join(base, L"session"));
    o.left = remove_tree(join(base, L"session"));
    return o;
}

void quote_all(wchar_t *line, const wchar_t *const *argv) {
    line[0] = L'\0';
    for (int i = 0; argv[i]; i++) {
        if (i) wcscat(line, L" ");
        quote(line, argv[i]);
    }
}

outcome run_as(HANDLE token, const wchar_t *const *argv) {
    static wchar_t command[40000];
    quote_all(command, argv);
    return run_typed(token, command);
}

outcome run_list(const wchar_t *first, ...) {
    const wchar_t *argv[MOST_ARGUMENTS + 1] = {first};
    va_list args;
    va_start(args, first);
    for (int i = 1; i < MOST_ARGUMENTS && (argv[i] = va_arg(args, const wchar_t *)) != NULL; i++) {
    }
    va_end(args);
    return run_as(NULL, argv);
}

void release(outcome *o) {
    free(o->output);
    rt_record_free(&o->record);
}

/* ---- Looking at events ---- */

static const char *base_name(const char *path) {
    const char *slash = strrchr(path, '\\');
    return slash ? slash + 1 : path;
}

void print_event(const rt_event *e) {
    printf("  %8llu %6llu ", (unsigned long long)e->time_us, (unsigned long long)e->proc);
    if (e->type == RT_EVENT_PROCESS) {
        printf("process parent %llu %s", (unsigned long long)e->u.process.parent,
               e->u.process.path);
        if (e->u.process.script) printf(" script %s", e->u.process.script);
        if (!e->u.process.env) printf(e->u.process.same_env ? " (same env)" : " (env unknown)");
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
    } else if (e->type == RT_EVENT_NET) {
        printf("%s %s %s %s port %d host %s", rt_net_op_name(e->u.net.op),
               rt_net_proto_name(e->u.net.proto), rt_result_name(e->u.net.result),
               e->u.net.addr ? e->u.net.addr : "?", e->u.net.port,
               e->u.net.host ? e->u.net.host : "?");
        for (int i = 0; e->u.net.addrs && e->u.net.addrs[i]; i++) printf(" %s", e->u.net.addrs[i]);
        printf("\n");
    } else if (e->type == RT_EVENT_ENV) {
        printf("env %s %s %s\n", e->u.env.name, e->u.env.is_set ? "set" : "not set",
               e->u.env.value ? e->u.env.value : "");
    } else if (e->type == RT_EVENT_GAP) {
        printf("gap %s lost %u %s\n", rt_gap_reason_name(e->u.gap.reason), e->u.gap.lost,
               e->u.gap.what ? e->u.gap.what : "");
    }
}

void dump(const outcome *o, size_t most) {
    printf("observe ended with %lu, command with %lld, %zu events, %d files left\n", o->tool_code,
           (long long)o->record.code, o->record.count, o->left);
    printf("--- output\n%.5000s\n--- events\n", o->output);
    for (size_t i = 0; i < o->record.count && i < most; i++) print_event(&o->record.events[i]);
}

/* One line for every event about a file in the directory of the test, in order. */
char *own_files(const outcome *o, bool once) {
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

void compare_files(const outcome *o, bool once, const char *expected) {
    char *seen = own_files(o, once);
    if (strcmp(seen, expected) != 0) {
        printf("--- expected\n%s--- seen\n%s---\n", expected, seen);
        failures++;
    }
    free(seen);
}

void check_files(const outcome *o, const char *expected) {
    compare_files(o, false, expected);
}

size_t count_type(const outcome *o, rt_event_type type) {
    size_t n = 0;
    for (size_t i = 0; i < o->record.count; i++) n += o->record.events[i].type == type;
    return n;
}

/*
 * One line for every process, in the order they were started: its name, its arguments
 * and its exit code, indented under its parent, and any gap.
 */
char *tree(const outcome *o) {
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

void check_tree(const outcome *o, const char *expected) {
    char *seen = tree(o);
    if (strcmp(seen, expected) != 0) {
        printf("--- expected\n%s--- seen\n%s---\n", expected, seen);
        failures++;
    }
    free(seen);
}

size_t count_file(const outcome *o, rt_file_op op, rt_result result, const char *path) {
    size_t n = 0;
    for (size_t i = 0; i < o->record.count; i++) {
        const rt_event *e = &o->record.events[i];
        n += e->type == RT_EVENT_FILE && e->u.file.op == op && e->u.file.result == result &&
             _stricmp(e->u.file.path, path) == 0;
    }
    return n;
}
