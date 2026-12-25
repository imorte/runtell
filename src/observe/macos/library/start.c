/*
 * runtell-start <program> [arguments]
 *
 * Replaces itself with the program. env and the shells of macOS use it for programs
 * that would be invisible if they started them directly: the library in here reports
 * the start and prepares the program like any other. See plan.h.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "support.h"

extern char **environ;

int main(int argc, char **argv) {
    char found[RT_PATH_SIZE];
    if (argc < 2) return 125;
    /* Shells put the path of the program they start into this variable. */
    const char *last = getenv("_");
    if (last && strcmp(last, argv[0]) == 0 &&
        rt_find_program(NULL, getenv("PATH"), argv[1], found)) {
        setenv("_", found, 1);
    }
    execvp(argv[1], argv + 1);
    int error = errno;
    fprintf(stderr, "%s: %s\n", argv[1], error == ENOENT ? "command not found" : strerror(error));
    return error == ENOENT ? 127 : 126;
}
