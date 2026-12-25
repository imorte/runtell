/* Starts programs through several calls that Windows has for it. */
#include "probe.h"

#include <windows.h>

#include <process.h>
#include <stdio.h>

static void finish(BOOL started, const PROCESS_INFORMATION *process, const char *call) {
    DWORD code;
    if (!started) broken(call);
    WaitForSingleObject(process->hProcess, INFINITE);
    if (!GetExitCodeProcess(process->hProcess, &code) || code != 0) broken(call);
    CloseHandle(process->hThread);
    CloseHandle(process->hProcess);
}

int main(int argc, char **argv) {
    const char *program = sibling(argv[0], "child");
    char line[4200];
    STARTUPINFOA startup = {sizeof startup};
    PROCESS_INFORMATION process = {0};
    (void)argc;

    /* The program is found in the command line. */
    snprintf(line, sizeof line, "\"%s\" command-line.txt 0", program);
    finish(CreateProcessA(NULL, line, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process),
           &process, "CreateProcess with a command line");

    /* The caller resumes the program itself, as debuggers and sandboxes do. */
    snprintf(line, sizeof line, "child suspended.txt 0");
    BOOL started = CreateProcessA(program, line, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL,
                                  &startup, &process);
    if (started) ResumeThread(process.hThread);
    finish(started, &process, "CreateProcess with CREATE_SUSPENDED");

    if (_spawnl(_P_WAIT, program, "child", "spawnl.txt", "0", NULL) != 0) broken("_spawnl");
    return 0;
}
