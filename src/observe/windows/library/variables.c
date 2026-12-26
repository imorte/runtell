/*
 * Hooks for looking up environment variables by name. Programs do that in loops and before
 * anything is set up, so nothing here allocates, takes a lock or calls into the system.
 *
 * Windows keeps the variables in one place and the C runtime in another, a copy, so both are
 * hooked. A program with a C runtime of its own inside is not seen looking into that copy.
 */
#include "library.h"
#include "text.h"

#include "detours.h"

#include <errno.h>
#include <string.h>

/* No variable that matters has a longer name, and none of the harmless ones a longer value. */
#define MOST_UNITS 255
#define TEXT_SIZE RT_UTF8_SIZE(MOST_UNITS)

static DWORD(WINAPI *get_w)(const wchar_t *name, wchar_t *value, DWORD size);
static DWORD(WINAPI *get_a)(const char *name, char *value, DWORD size);
static DWORD(WINAPI *expand_w)(const wchar_t *text, wchar_t *result, DWORD size);

/* ---- Reporting ---- */

static rt_seen reported;

/*
 * Both functions return false if this was reported already, which is what nearly every lookup
 * ends with, or if it is not a name, such as =C:. `key` stands for the name in upper case
 * and whether it is set.
 */
#define MIX(hash, c) (((hash) ^ (c)) * 1099511628211ull)
#define UPPER(c) ((c) >= 'a' && (c) <= 'z' ? (c) - 32u : (c))

static bool is_new_wide(const wchar_t *name, bool is_set, uint64_t *key) {
    uint64_t hash = RT_HASH_START;
    size_t n = 0;
    if (!name || !name[0] || name[0] == L'=') return false;
    for (; name[n]; n++) {
        if (n == MOST_UNITS) return false;
        hash = MIX(hash, UPPER((unsigned)name[n]));
    }
    *key = MIX(hash, is_set ? 1u : 2u);
    return !rt_has_seen(&reported, *key);
}

static bool is_new_narrow(const char *name, bool is_set, uint64_t *key) {
    uint64_t hash = RT_HASH_START;
    size_t n = 0;
    if (!name || !name[0] || name[0] == '=') return false;
    for (; name[n]; n++) {
        if (n == MOST_UNITS) return false;
        hash = MIX(hash, UPPER((unsigned char)name[n]));
    }
    *key = MIX(hash, is_set ? 1u : 2u);
    return !rt_has_seen(&reported, *key);
}

/* The code page of the program says what characters outside of ASCII mean. */
static bool to_wide(wchar_t *out, const char *text) {
    DWORD error = GetLastError();
    int n = MultiByteToWideChar(CP_ACP, 0, text, -1, out, MOST_UNITS + 1);
    SetLastError(error);
    return n > 0;
}

/*
 * Some programs have the value written over the name. Afterwards nobody can tell what was the
 * name, and the value must never be taken for it.
 */
static bool is_overwritten(const void *name, const void *value, size_t size) {
    const char *at = name, *start = value;
    return at >= start && at < start + size;
}

/* Those with a harmless value are looked at each time: the value can be another one. */
static bool has_harmless_value(const wchar_t *name) {
    char text[TEXT_SIZE];
    return rt_env_value_is_harmless(text, rt_utf8_name(text, name, wcslen(name)));
}

/* `value` is NULL unless the variable is set and its value harmless. */
static void report(const wchar_t *name, uint64_t key, bool is_set, const wchar_t *value) {
    char text[TEXT_SIZE], converted[TEXT_SIZE];
    size_t n = value ? wcsnlen(value, MOST_UNITS + 1) : 0;
    if (n > MOST_UNITS) value = NULL;
    if (value) key = rt_hash(MIX(key, 3u), value, n * sizeof *value);
    if (!rt_first_time(&reported, key)) return;
    rt_event e;
    memset(&e, 0, sizeof e);
    rt_utf8_name(text, name, wcslen(name));
    if (value) rt_utf8(converted, value, n);
    e.type = RT_EVENT_ENV;
    e.proc = GetCurrentProcessId();
    e.time_us = rt_log_now();
    e.u.env.name = text;
    e.u.env.is_set = is_set;
    e.u.env.value = value ? converted : NULL;
    rt_log_event(&e);
}

/* ---- Windows ---- */

/* The program may have asked only how long the value is, so ask again. */
static void found(const wchar_t *name, uint64_t key, bool is_set) {
    wchar_t value[MOST_UNITS + 1];
    bool known = is_set && has_harmless_value(name) &&
                 get_w(name, value, MOST_UNITS + 1) <= MOST_UNITS;
    report(name, key, is_set, known ? value : NULL);
}

/*
 * The functions of Windows return 0 for an empty value as well. Then the last error decides, and
 * some versions do not touch it if all went well. The program must not notice that we look.
 */
#define UNTOUCHED 0x2b1d7a5eu

static DWORD begin(void) {
    DWORD before = GetLastError();
    SetLastError(UNTOUCHED);
    return before;
}

static DWORD WINAPI on_get_w(const wchar_t *name, wchar_t *value, DWORD size) {
    const DWORD before = begin(), n = get_w(name, value, size), after = GetLastError();
    const bool is_set = n || after != ERROR_ENVVAR_NOT_FOUND;
    uint64_t key;
    if (!is_overwritten(name, value, size * sizeof *value) && is_new_wide(name, is_set, &key)) {
        found(name, key, is_set);
    }
    SetLastError(after == UNTOUCHED ? before : after);
    return n;
}

static DWORD WINAPI on_get_a(const char *name, char *value, DWORD size) {
    const DWORD before = begin(), n = get_a(name, value, size), after = GetLastError();
    const bool is_set = n || after != ERROR_ENVVAR_NOT_FOUND;
    wchar_t wide[MOST_UNITS + 1];
    uint64_t key;
    if (!is_overwritten(name, value, size) && is_new_narrow(name, is_set, &key) &&
        to_wide(wide, name)) {
        found(wide, key, is_set);
    }
    SetLastError(after == UNTOUCHED ? before : after);
    return n;
}

/* %NAME% that is not a variable stays as it is, so it may have been meant as plain text. */
static DWORD WINAPI on_expand_w(const wchar_t *text, wchar_t *result, DWORD size) {
    const DWORD before = GetLastError();
    for (const wchar_t *at = text ? wcschr(text, L'%') : NULL; at;) {
        const wchar_t *closing = wcschr(at + 1, L'%');
        size_t n = closing ? (size_t)(closing - at - 1) : 0;
        wchar_t name[MOST_UNITS + 1];
        uint64_t key;
        bool is_set = false;
        if (n && n <= MOST_UNITS) {
            memcpy(name, at + 1, n * sizeof *name);
            name[n] = L'\0';
            is_set = get_w(name, NULL, 0) != 0;
            if (is_set && is_new_wide(name, true, &key)) found(name, key, true);
        }
        at = is_set ? wcschr(closing + 1, L'%') : closing;
    }
    SetLastError(before);
    return expand_w(text, result, size);
}

static LONG attach(HMODULE module, const char *name, void *original, void *hook) {
    FARPROC found = GetProcAddress(module, name);
    CopyMemory(original, &found, sizeof found);
    return found ? DetourAttach((void **)original, hook) : NO_ERROR;
}

LONG rt_variables_attach(void) {
    HMODULE base = GetModuleHandleW(L"kernelbase.dll");
    if (!base) return NO_ERROR;
    LONG error = attach(base, "GetEnvironmentVariableW", &get_w, on_get_w);
    if (!error) error = attach(base, "GetEnvironmentVariableA", &get_a, on_get_a);
    if (!error) error = attach(base, "ExpandEnvironmentStringsW", &expand_w, on_expand_w);
    return error;
}

/* ---- The C runtime ---- */

static void found_wide(const wchar_t *name, const wchar_t *value, bool is_set) {
    uint64_t key;
    if (!is_new_wide(name, is_set, &key)) return;
    report(name, key, is_set, value && has_harmless_value(name) ? value : NULL);
}

static void found_narrow(const char *name, const char *value, bool is_set) {
    wchar_t wide[MOST_UNITS + 1], wide_value[MOST_UNITS + 1];
    uint64_t key;
    if (!is_new_narrow(name, is_set, &key) || !to_wide(wide, name)) return;
    bool known = value && has_harmless_value(wide) && to_wide(wide_value, value);
    report(wide, key, is_set, known ? wide_value : NULL);
}

/*
 * There are two runtimes that many programs share, with the same functions. Nothing that we call
 * changes errno or the last error.
 */
#define RUNTIME(id, library)                                                                       \
    static char *(__cdecl *id##_getenv)(const char *name);                                         \
    static wchar_t *(__cdecl *id##_wgetenv)(const wchar_t *name);                                  \
    static errno_t(__cdecl *id##_getenv_s)(size_t *needed, char *value, size_t size,               \
                                           const char *name);                                      \
    static errno_t(__cdecl *id##_wgetenv_s)(size_t *needed, wchar_t *value, size_t size,           \
                                            const wchar_t *name);                                  \
    static errno_t(__cdecl *id##_dupenv)(char **value, size_t *size, const char *name);            \
    static errno_t(__cdecl *id##_wdupenv)(wchar_t **value, size_t *size, const wchar_t *name);     \
                                                                                                   \
    static char *__cdecl on_##id##_getenv(const char *name) {                                      \
        char *value = id##_getenv(name);                                                           \
        found_narrow(name, value, value != NULL);                                                  \
        return value;                                                                              \
    }                                                                                              \
    static wchar_t *__cdecl on_##id##_wgetenv(const wchar_t *name) {                               \
        wchar_t *value = id##_wgetenv(name);                                                       \
        found_wide(name, value, value != NULL);                                                    \
        return value;                                                                              \
    }                                                                                              \
    static errno_t __cdecl on_##id##_getenv_s(size_t *needed, char *value, size_t size,            \
                                              const char *name) {                                  \
        errno_t error = id##_getenv_s(needed, value, size, name);                                  \
        if (needed && (!error || error == ERANGE) &&                                               \
            !is_overwritten(name, value, size * sizeof *value)) {                                  \
            found_narrow(name, *needed && !error ? value : NULL, *needed != 0);                    \
        }                                                                                          \
        return error;                                                                              \
    }                                                                                              \
    static errno_t __cdecl on_##id##_wgetenv_s(size_t *needed, wchar_t *value, size_t size,        \
                                               const wchar_t *name) {                              \
        errno_t error = id##_wgetenv_s(needed, value, size, name);                                 \
        if (needed && (!error || error == ERANGE) &&                                               \
            !is_overwritten(name, value, size * sizeof *value)) {                                  \
            found_wide(name, *needed && !error ? value : NULL, *needed != 0);                      \
        }                                                                                          \
        return error;                                                                              \
    }                                                                                              \
    static errno_t __cdecl on_##id##_dupenv(char **value, size_t *size, const char *name) {        \
        errno_t error = id##_dupenv(value, size, name);                                            \
        if (!error && value) found_narrow(name, *value, *value != NULL);                           \
        return error;                                                                              \
    }                                                                                              \
    static errno_t __cdecl on_##id##_wdupenv(wchar_t **value, size_t *size, const wchar_t *name) { \
        errno_t error = id##_wdupenv(value, size, name);                                           \
        if (!error && value) found_wide(name, *value, *value != NULL);                             \
        return error;                                                                              \
    }                                                                                              \
                                                                                                   \
    static const rt_late_hook id##_hooks[] = {                                                     \
        {"getenv", (void **)&id##_getenv, on_##id##_getenv},                                       \
        {"_wgetenv", (void **)&id##_wgetenv, on_##id##_wgetenv},                                   \
        {"getenv_s", (void **)&id##_getenv_s, on_##id##_getenv_s},                                 \
        {"_wgetenv_s", (void **)&id##_wgetenv_s, on_##id##_wgetenv_s},                             \
        {"_dupenv_s", (void **)&id##_dupenv, on_##id##_dupenv},                                    \
        {"_wdupenv_s", (void **)&id##_wdupenv, on_##id##_wdupenv},                                 \
    };                                                                                             \
    rt_late_library rt_##id = {library, id##_hooks, 6, 0, NULL}

RUNTIME(ucrt, L"ucrtbase.dll");
RUNTIME(msvcrt, L"msvcrt.dll");
