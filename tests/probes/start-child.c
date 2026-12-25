/* Starts a program and waits for it. */
#include "probe.h"

int main(int argc, char **argv) {
    const char *const arguments[] = {"from-child.txt", "0", NULL};
    (void)argc;
    if (start(sibling(argv[0], "child"), arguments) != 0) broken("the child failed");
    return 0;
}
