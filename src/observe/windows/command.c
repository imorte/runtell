#include "command.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>

/* cmd.exe does not accept more, CreateProcess takes four times as much. */
#define CMD_LINE_MAX 8191
#define PROGRAM_LINE_MAX 32767

wchar_t *rt_wide(const char *text) {
    int n = MultiByteToWideChar(CP_UTF8, 0, text, -1, NULL, 0);
    wchar_t *wide = n > 0 ? malloc((size_t)n * sizeof *wide) : NULL;
    if (wide) MultiByteToWideChar(CP_UTF8, 0, text, -1, wide, n);
    return wide;
}

/* ---- A string that grows ---- */

typedef struct string {
    wchar_t *text;
    size_t length;
    size_t capacity;
    bool failed;
} string;

static void put(string *s, wchar_t c) {
    if (s->failed) return;
    if (s->length + 2 > s->capacity) {
        size_t bigger = s->capacity ? s->capacity * 2 : 256;
        wchar_t *text = realloc(s->text, bigger * sizeof *text);
        if (!text) {
            s->failed = true;
            return;
        }
        s->text = text;
        s->capacity = bigger;
    }
    s->text[s->length++] = c;
    s->text[s->length] = L'\0';
}

static void put_text(string *s, const wchar_t *text) {
    while (*text) put(s, *text++);
}

/* ---- Finding the program ---- */

static bool is_file(const wchar_t *path) {
    DWORD attributes = GetFileAttributesW(path);
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

/* The absolute path. This also drops the dots and spaces that Windows ignores at the end. */
static wchar_t *full_path(const wchar_t *path) {
    DWORD n = GetFullPathNameW(path, 0, NULL, NULL);
    wchar_t *full = n ? malloc(n * sizeof *full) : NULL;
    if (full && GetFullPathNameW(path, n, full, NULL) >= n) {
        free(full);
        return NULL;
    }
    return full;
}

static wchar_t *variable(const wchar_t *name) {
    DWORD n = GetEnvironmentVariableW(name, NULL, 0);
    wchar_t *value = n ? malloc(n * sizeof *value) : NULL;
    if (value && GetEnvironmentVariableW(name, value, n) >= n) {
        free(value);
        return NULL;
    }
    return value;
}

static const wchar_t *extension(const wchar_t *path) {
    const wchar_t *dot = NULL;
    for (; *path; path++) {
        if (*path == L'.') dot = path;
        if (*path == L'\\' || *path == L'/') dot = NULL;
    }
    return dot ? dot : path;
}

/* Copies the next part of a list like .COM;.EXE;.BAT. Returns NULL at the end. */
static const wchar_t *next_part(const wchar_t *list, string *part) {
    bool quoted = false;
    part->length = 0;
    if (part->text) part->text[0] = L'\0';
    if (!*list) return NULL;
    for (; *list && (quoted || *list != L';'); list++) {
        if (*list == L'"') {
            quoted = !quoted;
        } else {
            put(part, *list);
        }
    }
    return *list ? list + 1 : list;
}

static bool in_list(const wchar_t *list, const wchar_t *wanted) {
    string part = {NULL, 0, 0, false};
    bool found = false;
    while (!found && (list = next_part(list, &part)) != NULL) {
        found = part.length && _wcsicmp(part.text, wanted) == 0;
    }
    free(part.text);
    return found;
}

/*
 * Tries `path` with the extensions. A file without a known extension, for example the
 * shell script that npm puts next to npm.cmd, cannot be started; `other` remembers it.
 */
static wchar_t *try_path(const wchar_t *path, const wchar_t *extensions, wchar_t **other) {
    bool known = in_list(extensions, extension(path));
    if (known && is_file(path)) return full_path(path);

    string part = {NULL, 0, 0, false}, candidate = {NULL, 0, 0, false};
    wchar_t *found = NULL;
    while (!found && (extensions = next_part(extensions, &part)) != NULL) {
        if (!part.length) continue;
        candidate.length = 0;
        put_text(&candidate, path);
        put_text(&candidate, part.text);
        if (!candidate.failed && is_file(candidate.text)) found = full_path(candidate.text);
    }
    free(part.text);
    free(candidate.text);
    if (!found && !known && !*other && is_file(path)) *other = full_path(path);
    return found;
}

static wchar_t *search(const wchar_t *name, const wchar_t *extensions, wchar_t **other) {
    if (wcspbrk(name, L"\\/:")) return try_path(name, extensions, other);
    wchar_t *path = variable(L"PATH"), *found = NULL;
    const wchar_t *rest = path;
    string candidate = {NULL, 0, 0, false};
    while (rest && !found && (rest = next_part(rest, &candidate)) != NULL) {
        if (!candidate.length) continue;
        if (!wcschr(L"\\/:", candidate.text[candidate.length - 1])) put(&candidate, L'\\');
        put_text(&candidate, name);
        if (!candidate.failed) found = try_path(candidate.text, extensions, other);
    }
    free(candidate.text);
    free(path);
    return found;
}

/* ---- What the user typed ---- */

static bool is_blank(wchar_t c) {
    return c == L' ' || c == L'\t';
}

static const wchar_t *skip_blanks(const wchar_t *line) {
    while (is_blank(*line)) line++;
    return line;
}

/* The name of a program: here a quote is always a quote. */
static const wchar_t *skip_program(const wchar_t *line) {
    bool quoted = false;
    for (; *line && (quoted || !is_blank(*line)); line++) {
        if (*line == L'"') quoted = !quoted;
    }
    return line;
}

/*
 * Reads one argument by the rules of the C runtime, which has made our argv, and returns
 * where it ends.
 */
static const wchar_t *read_argument(const wchar_t *line, string *out) {
    bool quoted = false;
    out->length = 0;
    if (out->text) out->text[0] = L'\0';
    for (;;) {
        size_t backslashes = 0;
        bool literal = true;
        for (; *line == L'\\'; line++) backslashes++;
        if (*line == L'"') {
            if (backslashes % 2 == 0) {
                if (quoted && line[1] == L'"') {
                    line++; /* two quotes inside of quotes stand for one */
                } else {
                    literal = false;
                    quoted = !quoted;
                }
            }
            backslashes /= 2;
        }
        while (backslashes--) put(out, L'\\');
        if (!*line || (!quoted && is_blank(*line))) return line;
        if (literal) put(out, *line);
        line++;
    }
}

static bool is_same(const string *wide, const char *utf8) {
    const wchar_t *text = wide->length ? wide->text : L"";
    int n = WideCharToMultiByte(CP_UTF8, 0, text, -1, NULL, 0, NULL, NULL);
    char *converted = n > 0 ? malloc((size_t)n) : NULL;
    bool same = converted &&
                WideCharToMultiByte(CP_UTF8, 0, text, -1, converted, n, NULL, NULL) == n &&
                strcmp(converted, utf8) == 0;
    free(converted);
    return same;
}

/*
 * Every program splits its command line itself, and some look at the quotes: find.exe wants
 * its text in them. So the command gets exactly what was typed. That is the end of our own
 * command line. Returns NULL if this is not where `argv` comes from.
 */
static const wchar_t *typed_command(const char *const *argv) {
    string argument = {NULL, 0, 0, false};
    const wchar_t *first = skip_blanks(skip_program(GetCommandLineW())), *line;
    size_t all = 0, wanted = 0;
    while (argv[wanted]) wanted++;
    for (line = first; *line; line = skip_blanks(read_argument(line, &argument))) all++;
    for (; all > wanted; all--) first = skip_blanks(read_argument(first, &argument));
    bool same = all == wanted;
    line = first;
    for (size_t i = 0; same && i < wanted; i++) {
        line = skip_blanks(read_argument(line, &argument));
        same = is_same(&argument, argv[i]);
    }
    if (argument.failed) same = false;
    free(argument.text);
    return same ? first : NULL;
}

/* ---- Quoting ---- */

/*
 * The rules that programs use to split their command line: a quote inside an argument
 * is \", and backslashes are doubled only in front of a quote.
 */
static void put_argument(string *s, const wchar_t *text) {
    size_t backslashes = 0;
    bool quote = !*text || wcspbrk(text, L" \t\n\v\"");
    if (quote) put(s, L'"');
    for (; *text; text++) {
        if (*text == L'"') {
            for (size_t i = 0; i <= backslashes; i++) put(s, L'\\');
        }
        backslashes = *text == L'\\' ? backslashes + 1 : 0;
        put(s, *text);
    }
    if (quote) {
        while (backslashes--) put(s, L'\\');
        put(s, L'"');
    }
}

/*
 * Quotes do not stop cmd.exe from replacing %NAME% and nothing else does either. But
 * %cd:~,% is always replaced with nothing, and having read it cmd.exe no longer sees the
 * second % as the beginning of a name.
 */
static void put_for_shell(string *s, wchar_t c) {
    if (c == L'%') put_text(s, L"%%cd:~,");
    put(s, c);
}

/*
 * Whether cmd.exe sees nothing but a part of an argument in the text up to `end`. It has
 * its own idea of quotes: \" is one like any other. Outside of them & and others would end
 * the command and start another one.
 */
static bool is_harmless(const wchar_t *text, const wchar_t *end) {
    bool quoted = false;
    for (; text < end; text++) {
        if (*text < L' ' || *text == 0x7f) return false;
        if (*text == L'"') quoted = !quoted;
        /* Some blanks of other scripts count as blanks for cmd.exe, too. */
        else if (!quoted && (wcschr(L"&|<>()^", *text) || iswspace(*text))) return false;
    }
    return !quoted;
}

/*
 * For arguments that are not harmless as they were typed. Doubling a quote is right for both
 * cmd.exe and the programs that a batch file starts. Every argument that is not plain is
 * quoted, whether it seems to need it or not.
 */
static void put_batch_argument(string *s, const wchar_t *text) {
    static const wchar_t plain[] = L"#$*+-./:?@\\_0123456789abcdefghijklmnopqrstuvwxyz"
                                   L"ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    size_t length = wcslen(text), backslashes = 0;
    bool quote = length == 0 || text[length - 1] == L'\\';
    for (size_t i = 0; i < length && !quote; i++) {
        quote = !wcschr(plain, text[i]);
    }
    if (quote) put(s, L'"');
    for (; *text; text++) {
        if (*text == L'"') {
            while (backslashes--) put(s, L'\\');
            put(s, L'"');
        }
        backslashes = *text == L'\\' ? backslashes + 1 : 0;
        put_for_shell(s, *text);
    }
    if (quote) {
        while (backslashes--) put(s, L'\\');
        put(s, L'"');
    }
}

/* Copies what was typed after the name of the batch file. */
static bool put_typed_arguments(string *s, const wchar_t *typed) {
    string argument = {NULL, 0, 0, false};
    const wchar_t *line = read_argument(typed, &argument);
    bool ok = true;
    while (ok && *line) {
        const wchar_t *start = skip_blanks(line), *end = read_argument(start, &argument);
        const wchar_t *text = argument.length ? argument.text : L"";
        for (; line < start; line++) put(s, *line);
        ok = !wcspbrk(text, L"\r\n");
        if (start == end || !ok) break;
        if (is_harmless(start, end)) {
            for (; line < end; line++) put_for_shell(s, *line);
        } else {
            put_batch_argument(s, text);
        }
        line = end;
    }
    if (argument.failed) s->failed = true;
    free(argument.text);
    return ok;
}

static bool put_given_arguments(string *s, const char *const *argv) {
    bool ok = true;
    for (size_t i = 0; ok && argv[i]; i++) {
        wchar_t *argument = rt_wide(argv[i]);
        if (!argument) {
            s->failed = true;
            break;
        }
        ok = !wcspbrk(argument, L"\r\n");
        put(s, L' ');
        if (ok) put_batch_argument(s, argument);
        free(argument);
    }
    return ok;
}

/*
 * The batch file gets its full path as %0: cmd.exe would look for the typed name in other
 * places than we did.
 */
static rt_status batch_line(const wchar_t *script, const wchar_t *typed, const char *const *argv,
                            rt_command *out, rt_error *err) {
    string s = {NULL, 0, 0, false};
    wchar_t system[MAX_PATH];
    UINT n = GetSystemDirectoryW(system, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        return rt_fail(err, RT_ERR_NOT_RUNNABLE, 0, "cannot find the system directory");
    }
    /*
     * Without the user's AutoRun commands, with the extensions that %cd:~,% needs, and
     * with ! as an ordinary character.
     */
    put_text(&s, L"cmd.exe /d /e:on /v:off /s /c \"\"");
    while (*script) put_for_shell(&s, *script++);
    put(&s, L'"');
    bool ok = typed ? put_typed_arguments(&s, typed) : put_given_arguments(&s, argv + 1);
    put(&s, L'"');
    size_t size = (size_t)n + sizeof "\\cmd.exe";
    out->program = malloc(size * sizeof *out->program);
    if (s.failed || !out->program) {
        free(s.text);
        return rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
    }
    wcscpy(out->program, system);
    wcscat(out->program, L"\\cmd.exe");
    out->line = s.text;
    if (!ok) {
        return rt_fail(err, RT_ERR_NOT_RUNNABLE, 0,
                       "%s: an argument with a line break cannot be passed to a batch file",
                       argv[0]);
    }
    if (s.length > CMD_LINE_MAX) {
        return rt_fail(err, RT_ERR_NOT_RUNNABLE, 0,
                       "%s: the arguments are too long for a batch file", argv[0]);
    }
    return RT_OK;
}

static rt_status program_line(const wchar_t *typed, const char *const *argv, rt_command *out,
                              rt_error *err) {
    string s = {NULL, 0, 0, false};
    if (typed) put_text(&s, typed);
    for (size_t i = 0; !typed && argv[i]; i++) {
        wchar_t *argument = rt_wide(argv[i]);
        if (i) put(&s, L' ');
        if (argument) {
            put_argument(&s, argument);
        } else {
            s.failed = true;
        }
        free(argument);
    }
    out->line = s.text;
    if (s.failed) return rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
    if (s.length > PROGRAM_LINE_MAX) {
        return rt_fail(err, RT_ERR_NOT_RUNNABLE, 0, "%s: the arguments are too long", argv[0]);
    }
    return RT_OK;
}

/* ---- */

static bool has_extension(const wchar_t *path, const wchar_t *a, const wchar_t *b) {
    const wchar_t *e = extension(path);
    return _wcsicmp(e, a) == 0 || _wcsicmp(e, b) == 0;
}

static rt_status missing(const char *name, const wchar_t *wide, const wchar_t *extensions,
                         const wchar_t *other, rt_error *err) {
    bool is_path = wcspbrk(wide, L"\\/:") != NULL;
    if (is_path && !other && GetFileAttributesW(wide) != INVALID_FILE_ATTRIBUTES) {
        return rt_fail(err, RT_ERR_NOT_RUNNABLE, 0, "%s: is a directory", name);
    }
    if (other) {
        return rt_fail(err, RT_ERR_NOT_RUNNABLE, 0, "%s: not a program that Windows can start",
                       name);
    }
    if (!is_path) {
        wchar_t *none = NULL, *here = try_path(wide, extensions, &none);
        bool found = here != NULL;
        free(none);
        free(here);
        if (found) {
            return rt_fail(err, RT_ERR_NOT_FOUND, 0,
                           "%s: command not found; to start the one in this directory, use .\\%s",
                           name, name);
        }
    }
    return rt_fail(err, RT_ERR_NOT_FOUND, 0, "%s: command not found", name);
}

rt_status rt_command_prepare(const char *const *argv, rt_command *out, rt_error *err) {
    rt_status status;
    wchar_t *name = rt_wide(argv[0]), *listed = variable(L"PATHEXT"), *other = NULL, *found = NULL;
    const wchar_t *extensions = listed ? listed : L".COM;.EXE;.BAT;.CMD";
    memset(out, 0, sizeof *out);
    if (name) found = search(name, extensions, &other);
    if (!name) {
        status = rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
    } else if (!found) {
        status = missing(argv[0], name, extensions, other, err);
    } else if (has_extension(found, L".bat", L".cmd")) {
        status = batch_line(found, typed_command(argv), argv, out, err);
        out->script = found;
        found = NULL;
    } else if (has_extension(found, L".exe", L".com")) {
        out->program = found;
        found = NULL;
        status = program_line(typed_command(argv), argv, out, err);
    } else {
        status = rt_fail(err, RT_ERR_NOT_RUNNABLE, 0,
                         "%s: not a program; start it with the program that runs such files",
                         argv[0]);
    }
    free(name);
    free(listed);
    free(other);
    free(found);
    if (status != RT_OK) rt_command_free(out);
    return status;
}

void rt_command_free(rt_command *command) {
    free(command->program);
    free(command->line);
    free(command->script);
    memset(command, 0, sizeof *command);
}
