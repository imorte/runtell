/* Fails to replace itself with a missing program, then does it with one that exists. */
#include "probe.h"

#include <errno.h>
#include <unistd.h>

int main(int argc, char **argv) {
    char *arguments[] = {(char *)"child", (char *)"after.txt", (char *)"4", NULL};
    (void)argc;
    WANT(DONE, write_file("before.txt", "wb"));
    if (execv(sibling(argv[0], "no-such-program"), arguments) != -1 || errno != ENOENT) {
        broken("a missing program was not missing");
    }
    execv(sibling(argv[0], "child"), arguments);
    broken("exec failed");
    return 0;
}
