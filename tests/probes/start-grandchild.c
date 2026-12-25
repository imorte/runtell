/* Starts a program that starts another program. */
#include "probe.h"

int main(int argc, char **argv) {
    const char *const nothing[] = {NULL};
    (void)argc;
    if (start(sibling(argv[0], "start-child"), nothing) != 0) broken("the child failed");
    return 0;
}
