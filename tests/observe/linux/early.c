/*
 * A library that uses the environment before any other can clean it up: it changes it, which
 * makes a copy, and starts a program.
 */
#include <stdlib.h>
#include <unistd.h>

__attribute__((constructor)) static void start(void) {
    setenv("TEST_EARLY", "1", 1);
    if (system("echo preload: $LD_PRELOAD") != 0) _exit(97);
}
