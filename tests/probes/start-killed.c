/* Starts a program that is killed. */
#include "probe.h"

int main(int argc, char **argv) {
    const char *const nothing[] = {NULL};
    (void)argc;
    if (start(sibling(argv[0], "killed"), nothing) != 128 + 9) broken("the child was not killed");
    return 0;
}
