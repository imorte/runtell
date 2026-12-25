/* Shares files with programs it starts, so events of several processes have one order. */
#include "probe.h"

static void turn(const char *program, const char *file) {
    const char *const arguments[] = {file, "0", NULL};
    if (start(program, arguments) != 0) broken("the child failed");
    WANT(DONE, read_file(file));
    WANT(DONE, delete_file(file));
}

int main(int argc, char **argv) {
    const char *child = sibling(argv[0], "child");
    (void)argc;
    WANT(DONE, write_file("start.txt", "wb"));
    turn(child, "one.txt");
    turn(child, "two.txt");
    turn(child, "three.txt");
    return 0;
}
