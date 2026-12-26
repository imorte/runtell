/*
 * Looks up environment variables in every way that Runtell must see. It shares its C runtime
 * with other programs, unlike the other probes. The test sets the variables.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <process.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void show(const char *what, unsigned long result) {
    DWORD error = GetLastError();
    printf("%s: %lu, error %lu\n", what, result, error);
    SetLastError(4242);
}

/* Each function has a variable that is there and one that is not. */
static int lookups(void) {
    static const char *const kinds[] = {"SET", "NOT"};
    SetLastError(4242);
    for (int i = 0; i < 2; i++) {
        char name[40], value[100], *copy = NULL;
        wchar_t wide[40], wide_value[100], *wide_copy = NULL;
        size_t n = 0;
#define NAMED(suffix)                                                                              \
    (snprintf(name, sizeof name, "Probe_%s_" suffix, kinds[i]), swprintf(wide, 40, L"%hs", name))
        NAMED("GetW");
        show(name, GetEnvironmentVariableW(wide, wide_value, 100));
        NAMED("GetA");
        show(name, GetEnvironmentVariableA(name, value, 100));
        NAMED("Size");
        show(name, GetEnvironmentVariableW(wide, NULL, 0));
        NAMED("getenv");
        show(name, getenv(name) != NULL);
        NAMED("_wgetenv");
        show(name, _wgetenv(wide) != NULL);
        NAMED("getenv_s");
        show(name, getenv_s(&n, value, sizeof value, name) == 0 && n > 0);
        NAMED("_wgetenv_s");
        show(name, _wgetenv_s(&n, wide_value, 100, wide) == 0 && n > 0);
        NAMED("_dupenv_s");
        show(name, _dupenv_s(&copy, &n, name) == 0 && copy);
        NAMED("_wdupenv_s");
        show(name, _wdupenv_s(&wide_copy, &n, wide) == 0 && wide_copy);
        free(copy);
        free(wide_copy);
    }
    wchar_t result[200];
    show("expand", ExpandEnvironmentStringsW(L"100% of %Probe_Set_Expand%, %Probe_Not_Expand%",
                                             result, 200));
    show("empty", GetEnvironmentVariableW(L"Probe_Empty", result, 200));
    show("empty, no buffer", GetEnvironmentVariableW(L"Probe_Empty", NULL, 0));
    show("=C:", GetEnvironmentVariableW(L"=Q:", result, 200));
    char same[100] = "Probe_Same";
    wchar_t same_wide[100] = L"Probe_Same";
    show("over the name", GetEnvironmentVariableW(same_wide, same_wide, 100));
    show("over the name", GetEnvironmentVariableA(same, same, 100));
    strcpy(same, "Probe_Same");
    size_t length = 0;
    show("over the name", getenv_s(&length, same, sizeof same, same) == 0);
    show("no name", GetEnvironmentVariableW(L"", result, 200));

    /* Both the length and the value: one answer. Then another value: another answer. */
    show("NODE_ENV", GetEnvironmentVariableW(L"node_env", NULL, 0));
    show("NODE_ENV", GetEnvironmentVariableW(L"NODE_ENV", result, 200));
    show("NODE_ENV", getenv("NODE_ENV") != NULL);
    SetEnvironmentVariableW(L"NODE_ENV", L"other");
    show("NODE_ENV", GetEnvironmentVariableW(L"NODE_ENV", result, 200));
    show("CI", GetEnvironmentVariableW(L"CI", result, 200));
    return 0;
}

#define THREADS 8

static unsigned __stdcall keep_asking(void *unused) {
    char value[10];
    (void)unused;
    for (int i = 0; i < 1000; i++) {
        GetEnvironmentVariableA("PROBE_SET_THREADS", value, sizeof value);
        getenv("PROBE_NOT_THREADS");
    }
    return 0;
}

static int threads(void) {
    HANDLE each[THREADS];
    for (int i = 0; i < THREADS; i++) {
        each[i] = (HANDLE)_beginthreadex(NULL, 0, keep_asking, NULL, 0, NULL);
    }
    WaitForMultipleObjects(THREADS, each, TRUE, INFINITE);
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "lookups") == 0) return lookups();
    if (argc > 1 && strcmp(argv[1], "threads") == 0) return threads();
    return 2;
}
