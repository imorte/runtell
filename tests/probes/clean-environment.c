/* Starts a program with an empty environment, as env -i and many servers do. */
#include "probe.h"

int main(int argc, char **argv) {
    const char *const arguments[] = {"from-child.txt", "0", NULL};
    (void)argc;
    if (start_without_environment(sibling(argv[0], "child"), arguments) != 0) {
        broken("the child failed");
    }
    return 0;
}
