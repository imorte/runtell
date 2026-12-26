/* Looks up variables, sets one, and starts a program with it. */
#include "probe.h"

#include <stdlib.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static bool look_up(const char *name) {
    char value[256];
    return GetEnvironmentVariableA(name, value, sizeof value) != 0;
}

static bool set(const char *name, const char *value) {
    return SetEnvironmentVariableA(name, value) != 0;
}
#else
static bool look_up(const char *name) {
    return getenv(name) != NULL;
}

static bool set(const char *name, const char *value) {
    return setenv(name, value, 1) == 0;
}
#endif

int main(int argc, char **argv) {
    const char *const arguments[] = {"from-child.txt", "0", NULL};
    (void)argc;
    for (int i = 0; i < 100; i++) {
        if (!look_up("PROBE_PASSWORD") || !look_up("CI")) broken("a variable is missing");
        if (look_up("PROBE_NOT_SET")) broken("a variable is there that should not be");
    }
    if (!set("PROBE_ADDED", "also-secret") || !set("CI", "other")) broken("cannot set a variable");
    if (start(sibling(argv[0], "child"), arguments) != 0) broken("the child failed");
    return 0;
}
