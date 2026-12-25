/* Starts a program that fails, and fails itself in another way. */
#include "probe.h"

int main(int argc, char **argv) {
    const char *const arguments[] = {"from-child.txt", "3", NULL};
    (void)argc;
    if (start(sibling(argv[0], "child"), arguments) != 3) broken("the child did not fail");
    return 5;
}
