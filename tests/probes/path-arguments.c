/* Starts a program with paths in the arguments, alone and as a part of one. */
#include "probe.h"

#include <stdio.h>
#include <stdlib.h>

#ifdef _WIN32
#include <direct.h>
#define getcwd _getcwd
#define HOME "USERPROFILE"
#define TMP "TEMP"
#else
#include <unistd.h>
#define HOME "HOME"
#define TMP "TMPDIR"
#endif

int main(int argc, char **argv) {
    char here[4096], arguments[4][4200];
    const char *home = getenv(HOME), *tmp = getenv(TMP);
    (void)argc;
    if (!getcwd(here, sizeof here) || !home || !tmp) broken("the environment is incomplete");
    snprintf(arguments[0], sizeof arguments[0], "%s/a.txt", here);
    snprintf(arguments[1], sizeof arguments[1], "%s/b.txt", home);
    snprintf(arguments[2], sizeof arguments[2], "%s/c.txt", tmp);
    snprintf(arguments[3], sizeof arguments[3], "--file=%s/d.txt", here);
    const char *const list[] = {arguments[0], arguments[1], arguments[2], arguments[3], NULL};
    if (start(sibling(argv[0], "child"), list) != 0) broken("the child failed");
    return 0;
}
