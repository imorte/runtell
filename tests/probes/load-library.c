/* Loads a shared library while running. */
#include "probe.h"

#ifdef _WIN32

#include <windows.h>

static void load(const char *path) {
    if (!LoadLibraryA(path)) broken("the library was not loaded");
}

#else

#include <dlfcn.h>

static void load(const char *path) {
    if (!dlopen(path, RTLD_NOW)) broken(dlerror());
}

#endif

int main(int argc, char **argv) {
    (void)argc;
    load(sibling(argv[0], "extra-module.so"));
    return 0;
}
