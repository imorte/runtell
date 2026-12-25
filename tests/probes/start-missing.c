/* Tries to start a program that does not exist. */
#include "probe.h"

#ifdef _WIN32

int main(int argc, char **argv) {
    const char *const nothing[] = {NULL};
    (void)argc;
    if (start(sibling(argv[0], "no-such-program"), nothing) != -1) broken("it was started");
    return 0;
}

#else

#include <errno.h>
#include <spawn.h>

int main(int argc, char **argv) {
    char *const arguments[] = {(char *)"no-such-program", NULL};
    char *const environment[] = {NULL};
    pid_t child;
    (void)argc;
    int error = posix_spawn(&child, sibling(argv[0], "no-such-program"), NULL, NULL, arguments,
                            environment);
    if (error != ENOENT) broken("it was started");
    return 0;
}

#endif
