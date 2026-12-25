/* Starts programs through the many calls that Unix has for it. */
#include "probe.h"

#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

static void finish(pid_t child, const char *call) {
    int status;
    if (child < 0) broken(call);
    if (waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        broken(call);
    }
}

int main(int argc, char **argv) {
    char program[4096], directory[4096];
    pid_t child;
    (void)argc;
    snprintf(program, sizeof program, "%s", sibling(argv[0], "child"));
    snprintf(directory, sizeof directory, "%s", program);
    *strrchr(directory, '/') = '\0';
    /* Calls with a p in their name look the program up in PATH. */
    if (setenv("PATH", directory, 1) != 0) broken("setenv");

    char *spawn[] = {(char *)"child", (char *)"posix_spawn.txt", (char *)"0", NULL};
    if (posix_spawn(&child, program, NULL, NULL, spawn, environ) != 0) broken("posix_spawn");
    finish(child, "posix_spawn");

    char *spawnp[] = {(char *)"child", (char *)"posix_spawnp.txt", (char *)"0", NULL};
    if (posix_spawnp(&child, "child", NULL, NULL, spawnp, environ) != 0) broken("posix_spawnp");
    finish(child, "posix_spawnp");

    child = fork();
    if (child == 0) {
        execl(program, "child", "execl.txt", "0", (char *)NULL);
        _exit(127);
    }
    finish(child, "execl");

    child = fork();
    if (child == 0) {
        execlp("child", "child", "execlp.txt", "0", (char *)NULL);
        _exit(127);
    }
    finish(child, "execlp");

    char *vector[] = {(char *)"child", (char *)"execvp.txt", (char *)"0", NULL};
    child = fork();
    if (child == 0) {
        execvp("child", vector);
        _exit(127);
    }
    finish(child, "execvp");
    return 0;
}
