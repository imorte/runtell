/* Starts a program with arguments that are easy to get wrong. */
#include "probe.h"

int main(int argc, char **argv) {
    const char *const arguments[] = {"with space",  "",       "quote\"inside", "back\\slash\\",
                                     "\\\"both\\\\", "a=b;c", "$HOME %PATH%",  "*",
                                     "имя 🙂",      "--",     NULL};
    (void)argc;
    if (start(sibling(argv[0], "child"), arguments) != 0) broken("the child failed");
    return 0;
}
