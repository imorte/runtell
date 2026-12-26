/* Tests of what a program was started with: its variables and the batch file it is for. */
#include "run.h"

#include <stdlib.h>
#include <string.h>

/* ---- Lookups ---- */

/* How often this lookup was reported. `value` is NULL if there must be none. */
static size_t count_lookups(const outcome *o, const char *name, bool is_set, const char *value) {
    size_t n = 0;
    for (size_t i = 0; i < o->record.count; i++) {
        const rt_event *e = &o->record.events[i];
        if (e->type != RT_EVENT_ENV || strcmp(e->u.env.name, name) != 0) continue;
        const char *seen = e->u.env.value;
        n += e->u.env.is_set == is_set && (value ? seen && strcmp(seen, value) == 0 : !seen);
    }
    return n;
}

static size_t count_all_lookups(const outcome *o, const char *name) {
    size_t n = 0;
    for (size_t i = 0; i < o->record.count; i++) {
        const rt_event *e = &o->record.events[i];
        n += e->type == RT_EVENT_ENV && strcmp(e->u.env.name, name) == 0;
    }
    return n;
}

static void once(const outcome *o, const char *name, bool is_set) {
    size_t n = count_lookups(o, name, is_set, NULL), all = count_all_lookups(o, name);
    if (n == 1 && all == 1) return;
    printf("%s: reported %zu times, %zu of them right\n", name, all, n);
    failures++;
}

static void variables_of(const wchar_t *probe) {
    static const char *const ways[] = {"GETW",       "GETA",      "SIZE",       "GETENV",
                                       "_WGETENV",   "GETENV_S",  "_WGETENV_S", "_DUPENV_S",
                                       "_WDUPENV_S", "EXPAND"};
    wchar_t line[1000];
    int before = failures;
    swprintf(line, 1000, L"\"%ls\" lookups", probe);
    CHECK(run_line(line, L"plain.txt", NULL, NULL) == 0);
    char *plain = load(join(base, L"plain.txt"));
    outcome o = RUN(probe, L"lookups");
    CHECK(o.tool_code == 0 && o.record.code == 0 && o.left == 0);
    if (strcmp(o.output, plain) != 0) {
        printf("--- without Runtell\n%s--- with it\n%s---\n", plain, o.output);
        failures++;
    }
    for (size_t i = 0; i < COUNT(ways); i++) {
        char name[100];
        snprintf(name, sizeof name, "PROBE_SET_%s", ways[i]);
        once(&o, name, true);
        snprintf(name, sizeof name, "PROBE_NOT_%s", ways[i]);
        if (i + 1 < COUNT(ways)) once(&o, name, false);
    }
    once(&o, "PROBE_EMPTY", true);
    CHECK(count_lookups(&o, "NODE_ENV", true, "test") == 1);
    CHECK(count_lookups(&o, "NODE_ENV", true, "other") == 1);
    CHECK(count_all_lookups(&o, "NODE_ENV") == 2);
    CHECK(count_lookups(&o, "CI", true, "maybe") == 1);
    CHECK(count_all_lookups(&o, "OVER-THE-NAME") == 0);
    CHECK(count_type(&o, RT_EVENT_GAP) == 0);
    for (size_t i = 0; i < o.record.count; i++) {
        const rt_event *e = &o.record.events[i];
        if (e->type == RT_EVENT_ENV) CHECK(e->u.env.name[0] && e->u.env.name[0] != '=');
    }
    if (failures != before) dump(&o, 400);
    free(plain);
    release(&o);

    before = failures;
    o = RUN(probe, L"threads");
    CHECK(o.tool_code == 0 && o.record.code == 0);
    once(&o, "PROBE_SET_THREADS", true);
    once(&o, "PROBE_NOT_THREADS", false);
    if (failures != before) dump(&o, 200);
    release(&o);
}

void test_variables(void) {
    static const wchar_t *const ways[] = {L"GetW",       L"GetA",     L"Size",       L"getenv",
                                          L"_wgetenv",   L"getenv_s", L"_wgetenv_s", L"_dupenv_s",
                                          L"_wdupenv_s", L"Expand"};
    wchar_t probe[MAX_PATH];
    for (size_t i = 0; i < COUNT(ways); i++) {
        wchar_t name[100];
        swprintf(name, 100, L"Probe_Set_%ls", ways[i]);
        SetEnvironmentVariableW(name, L"value");
    }
    SetEnvironmentVariableW(L"Probe_Empty", L"");
    SetEnvironmentVariableW(L"Probe_Same", L"over-the-name");
    SetEnvironmentVariableW(L"PROBE_SET_THREADS", L"value");
    SetEnvironmentVariableW(L"NODE_ENV", L"test");
    SetEnvironmentVariableW(L"CI", L"maybe");
    wcscpy(wcsrchr(wcscpy(probe, probe64), L'\\') + 1, L"vars64.exe");
    variables_of(probe);
    wcscpy(wcsrchr(wcscpy(probe, probe32), L'\\') + 1, L"vars32.exe");
    if (GetFileAttributesW(probe) != INVALID_FILE_ATTRIBUTES) variables_of(probe);
}

/* ---- The variables at the start ---- */

static bool lists(const char *const *variables, const char *wanted) {
    for (size_t i = 0; variables && variables[i]; i++) {
        if (strcmp(variables[i], wanted) == 0) return true;
    }
    return false;
}

/* The names of our own variables, which the command has inherited. */
static size_t check_names(const rt_event *start) {
    wchar_t *block = GetEnvironmentStringsW();
    size_t count = 0, seen = 0;
    for (const wchar_t *at = block; at && *at; at += wcslen(at) + 1) {
        const wchar_t *equals = wcschr(at, L'=');
        char name[4000];
        if (!equals || equals == at || equals - at > 1000) continue;
        size_t n = rt_utf8(name, at, (size_t)(equals - at));
        for (size_t i = 0; i < n; i++) {
            if (name[i] >= 'a' && name[i] <= 'z') name[i] = (char)(name[i] - 32);
        }
        if (rt_env_value_is_harmless(name, n)) rt_utf8(name + n, equals, wcslen(equals));
        count++;
        if (!lists(start->u.process.env, name)) {
            printf("not in the list: %s\n", name);
            failures++;
        }
    }
    FreeEnvironmentStringsW(block);
    while (start->u.process.env && start->u.process.env[seen]) seen++;
    CHECK(seen == count);
    return count;
}

/*
 * A made-up secret goes through programs of both kinds, a batch file, and what people use. Its
 * name is in every start, and it itself in no file at all.
 */
void test_secret(void) {
    static const char password[] = "correct-horse-battery-7391";
    const wchar_t *second = GetFileAttributesW(probe32) == INVALID_FILE_ATTRIBUTES ? probe64
                                                                                   : probe32;
    wchar_t line[3000];
    int before = failures;
    secret = password;
    SetEnvironmentVariableA("PROBE_PASSWORD", password);
    SetEnvironmentVariableA("Probe_Mixed", password);
    SetEnvironmentVariableW(L"NODE_ENV", L"production");
    char script[1000];
    snprintf(script, sizeof script, "@echo off\r\n\"%ls\" exit 0\r\n\"%ls\" exit 0\r\n", second,
             probe64);
    save(L"script.cmd", script);
    save(L"task.js", "require('child_process').execFileSync(process.execPath, ['-e', "
                     "'process.exit(process.env.PROBE_PASSWORD ? 0 : 3)'])\n"
                     "console.log(!!process.env.PROBE_PASSWORD, process.env.PROBE_NONE)\n");
    save(L"task.py", "import os, subprocess, sys\nprint(len(os.environ['PROBE_PASSWORD']))\n"
                     "subprocess.check_call([sys.executable, '-c', 'import os; os.getenv(\"X\")'])"
                     "\n");
    swprintf(line, 3000, L"\"%ls\" spawn \"%ls\" spawn \"%ls\" spawn script.cmd", probe64, second,
             probe64);
    outcome o = run_typed(NULL, line);
    CHECK(o.tool_code == 0 && o.record.code == 0 && o.left == 0);
    CHECK(count_type(&o, RT_EVENT_PROCESS) == 6);
    size_t names = 0;
    for (size_t i = 0; i < o.record.count; i++) {
        const rt_event *e = &o.record.events[i];
        if (e->type != RT_EVENT_PROCESS) continue;
        CHECK(lists(e->u.process.env, "PROBE_PASSWORD"));
        CHECK(lists(e->u.process.env, "PROBE_MIXED"));
        CHECK(lists(e->u.process.env, "NODE_ENV=production"));
        CHECK(lists(e->u.process.env, "PATH"));
        if (!names) names = check_names(e);
        for (size_t k = 0; e->u.process.env && e->u.process.env[k]; k++) {
            CHECK(e->u.process.env[k][0] != '=');
        }
    }
    printf("%zu variables\n", names);
    if (failures != before) dump(&o, 300);
    release(&o);

    static const wchar_t *const commands[] = {
        L"node task.js", L"python task.py", L"cmd.exe /d /c \"script.cmd & echo %OS%\"",
        L"\"C:\\Program Files\\Git\\bin\\sh.exe\" -c \"echo ${#PROBE_PASSWORD}; ls; (true); "
        L"PROBE_ADDED=1 ls | cat; node -e 0\"",
        L"powershell -NoProfile -Command \"$env:PROBE_PASSWORD.Length\""};
    for (size_t i = 0; i < COUNT(commands); i++) {
        before = failures;
        o = run_typed(NULL, commands[i]);
        size_t unknown = 0, added = 0, lookups = count_lookups(&o, "PROBE_PASSWORD", true, NULL);
        for (size_t k = 0; k < o.record.count; k++) {
            const rt_event *e = &o.record.events[k];
            unknown += e->type == RT_EVENT_PROCESS && !e->u.process.same_env &&
                       !lists(e->u.process.env, "PROBE_PASSWORD");
            added += e->type == RT_EVENT_PROCESS && lists(e->u.process.env, "PROBE_ADDED");
        }
        printf("%ls: %zu starts, %zu variables looked up, the secret %zu times\n", commands[i],
               count_type(&o, RT_EVENT_PROCESS), count_type(&o, RT_EVENT_ENV), lookups);
        CHECK(o.tool_code == 0 && o.record.code == 0 && unknown == 0);
        CHECK(added == (wcsstr(commands[i], L"PROBE_ADDED") ? 1u : 0u));
        CHECK(count_type(&o, RT_EVENT_GAP) == 0);
        CHECK(!strstr(o.output, password));
        if (failures != before) dump(&o, 300);
        release(&o);
    }
    secret = NULL;
}

/* ---- Batch files ---- */

/* One line for every process: its program and the batch file it was started for. */
static void check_scripts(const wchar_t *line, const char *expected) {
    char seen[4000] = "";
    size_t length = strlen(home_utf8);
    int before = failures;
    outcome o = run_typed(NULL, line);
    for (size_t i = 0; i < o.record.count; i++) {
        const rt_event *e = &o.record.events[i];
        if (e->type != RT_EVENT_PROCESS) continue;
        const char *path = strrchr(e->u.process.path, '\\'), *script = e->u.process.script;
        strcat(strcat(seen, path ? path + 1 : "?"), " ");
        if (script && strncmp(script, home_utf8, length) == 0) script += length + 1;
        strcat(strcat(seen, script ? script : "-"), "\n");
    }
    CHECK(o.tool_code == 0 && o.record.code == 0);
    if (_stricmp(seen, expected) != 0) {
        printf("%ls\n--- expected\n%s--- seen\n%s---\n", line, expected, seen);
        failures++;
    }
    if (failures != before) dump(&o, 60);
    release(&o);
}

void test_scripts(void) {
    const wchar_t *probes[] = {probe64, probe32};
    wchar_t line[2000];
    CreateDirectoryW(in_home(L"two words"), NULL);
    save(L"one.cmd", "@exit /b 0\r\n");
    save(L"two words\\a file.bat", "@exit /b 0\r\n");
    save(L"outer.bat", "@call one.cmd\r\n");
    check_scripts(L".\\one.cmd a b", "cmd.exe one.cmd\n");
    check_scripts(L"\"two words\\a file\" x", "cmd.exe two words\\a file.bat\n");
    check_scripts(L".\\outer", "cmd.exe outer.bat\n");
    /* Nobody has asked the system for a batch file here. */
    check_scripts(L"cmd.exe /d /c one.cmd", "cmd.exe -\n");
    for (int i = 0; i < 2; i++) {
        const char *name = i ? "probe32.exe" : "probe64.exe";
        char expected[300];
        if (GetFileAttributesW(probes[i]) == INVALID_FILE_ATTRIBUTES) continue;
        snprintf(expected, sizeof expected, "%s -\ncmd.exe one.cmd\n", name);
        swprintf(line, 2000, L"\"%ls\" spawn one.cmd a \"b c\"", probes[i]);
        check_scripts(line, expected);
        swprintf(line, 2000, L"\"%ls\" spawn-file one.cmd", probes[i]);
        check_scripts(line, expected);
        snprintf(expected, sizeof expected, "%s -\ncmd.exe two words\\a file.bat\n", name);
        swprintf(line, 2000, L"\"%ls\" spawn \".\\two words\\a file.bat\" a", probes[i]);
        check_scripts(line, expected);
        snprintf(expected, sizeof expected, "%s -\ncmd.exe -\n", name);
        swprintf(line, 2000, L"\"%ls\" spawn cmd.exe /d /c one.cmd", probes[i]);
        check_scripts(line, expected);
    }
}
