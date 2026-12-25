/* Lets the system's shell start a program. */
#include "probe.h"

#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    char command[4200];
    (void)argc;
#ifdef _WIN32
    /* cmd removes the outer quotes. */
    const char *format = "\"\"%s\" from-shell.txt 0\"";
#else
    const char *format = "'%s' from-shell.txt 0";
#endif
    snprintf(command, sizeof command, format, sibling(argv[0], "child"));
    if (system(command) != 0) broken("the shell failed");
    return 0;
}
