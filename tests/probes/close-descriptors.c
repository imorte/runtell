/* Closes every file descriptor it does not know, as many services do. */
#include "probe.h"

#include <unistd.h>

int main(int argc, char **argv) {
    const char *const arguments[] = {"from-child.txt", "0", NULL};
    (void)argc;
    for (int fd = 3; fd < 1024; fd++) close(fd);
    WANT(DONE, write_file("after.txt", "wb"));
    if (start(sibling(argv[0], "child"), arguments) != 0) broken("the child failed");
    return 0;
}
