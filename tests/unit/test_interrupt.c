/*
 * Presses Ctrl+C while a command runs: the command ends, Runtell reports it and cleans up.
 *
 * usage: test_interrupt <runtell> <command> <directory>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char started[4096]; /* the command makes this file */
static char temporary[4096];

static int fail(const char *what) {
    fprintf(stderr, "failed: %s\n", what);
    return 1;
}

static int exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (f) fclose(f);
    return f != NULL;
}

#ifdef _WIN32

#include <windows.h>

/* Ctrl+Break, because Windows can send Ctrl+C only to everybody in the console. */
static int press(const char *runtell, const char *command) {
    char line[8192];
    STARTUPINFOA startup = {sizeof startup};
    PROCESS_INFORMATION process;
    DWORD code = 0;
    snprintf(line, sizeof line, "\"%s\" \"%s\" wait \"%s\"", runtell, command, started);
    if (!CreateProcessA(NULL, line, NULL, NULL, TRUE, CREATE_NEW_PROCESS_GROUP, NULL, NULL, &startup,
                        &process)) {
        return fail("cannot start runtell");
    }
    for (int i = 0; i < 500 && !exists(started); i++) Sleep(10);
    if (!GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, process.dwProcessId)) {
        TerminateProcess(process.hProcess, 1);
        puts("skipped: there is no console");
        return 0;
    }
    if (WaitForSingleObject(process.hProcess, 8000) != WAIT_OBJECT_0) {
        TerminateProcess(process.hProcess, 1);
        return fail("runtell did not end");
    }
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    if (code != 0xC000013A) { /* STATUS_CONTROL_C_EXIT, from the command */
        fprintf(stderr, "exit code %lx\n", code);
        return fail("wrong exit code");
    }
    return 0;
}

static int is_empty(const char *directory) {
    char pattern[4200];
    WIN32_FIND_DATAA found;
    int count = 0;
    snprintf(pattern, sizeof pattern, "%s\\*", directory);
    HANDLE h = FindFirstFileA(pattern, &found);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do count++;
    while (FindNextFileA(h, &found));
    FindClose(h);
    return count == 2;
}

static void set_temporary(const char *directory) {
    SetEnvironmentVariableA("TMP", directory);
    SetEnvironmentVariableA("TEMP", directory);
}

#else

#include <dirent.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

/* `group` sends the signal to everybody in the terminal, as Ctrl+C does. */
static int press_once(const char *runtell, const char *command, int number, int group) {
    int status = 0;
    remove(started);
    pid_t child = fork();
    if (child == 0) {
        setpgid(0, 0);
        execl(runtell, runtell, command, "wait", started, (char *)NULL);
        _exit(1);
    }
    setpgid(child, child);
    for (int i = 0; i < 500 && !exists(started); i++) usleep(10000);
    kill(group ? -child : child, number);
    waitpid(child, &status, 0);
    if (!group) kill(-child, SIGKILL); /* the command is still there */
    if (group && !(WIFEXITED(status) && WEXITSTATUS(status) == 128 + number)) {
        return fail("wrong exit code after a signal from the terminal");
    }
    if (!group && !(WIFSIGNALED(status) && WTERMSIG(status) == number)) {
        return fail("runtell did not end by the signal sent to it");
    }
    return 0;
}

static int press(const char *runtell, const char *command) {
    return press_once(runtell, command, SIGINT, 1) + press_once(runtell, command, SIGQUIT, 1) +
           press_once(runtell, command, SIGHUP, 1) + press_once(runtell, command, SIGTERM, 0);
}

static int is_empty(const char *directory) {
    DIR *d = opendir(directory);
    int count = 0;
    if (!d) return 0;
    while (readdir(d)) count++;
    closedir(d);
    return count == 2;
}

static void set_temporary(const char *directory) {
    setenv("TMPDIR", directory, 1);
}

#endif

int main(int argc, char **argv) {
    if (argc != 4) return fail("usage: test_interrupt <runtell> <command> <directory>");
    snprintf(started, sizeof started, "%s/started", argv[3]);
    snprintf(temporary, sizeof temporary, "%s/tmp", argv[3]);
    remove(started);
    set_temporary(temporary);
    if (press(argv[1], argv[2]) != 0) return 1;
    return is_empty(temporary) ? 0 : fail("the session directory is still there");
}
