/*
 * A library that makes a copy of the environment when it starts, changes it and starts a
 * program. Together with first.c this comes before our library has started.
 */
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern char **environ;

__attribute__((constructor)) static void start(int argc, char **argv, char **variables) {
    size_t n = 0, seen = 0;
    (void)argc, (void)argv;
#ifndef __GLIBC__
    variables = environ; /* musl calls this without arguments */
#endif
    while (variables[n]) n++;
    char **copy = calloc(n + 1, sizeof *copy);
    for (size_t i = 0; i < n; i++) {
        copy[i] = strdup(variables[i]);
        seen += strncmp(copy[i], "LD_PRELOAD", 10) == 0;
    }
    environ = copy;
    setenv("TEST_EARLY", "1", 1);
    if (seen) setenv("TEST_SEEN", "1", 1);
    if (system("echo preload: $LD_PRELOAD") != 0) _exit(97);
}
