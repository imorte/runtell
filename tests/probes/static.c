/* Linked without shared libraries: uses files and starts a program that is not. */
#include "probe.h"

int main(int argc, char **argv) {
    const char *const arguments[] = {"from-child.txt", "0", NULL};
    (void)argc;
    WANT(DONE, read_file("a.txt"));
    if (start(sibling(argv[0], "child"), arguments) != 0) broken("the child failed");
    WANT(DONE, delete_file("from-child.txt"));
    return 0;
}
