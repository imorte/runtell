/* Gets two arguments and forks. The child stays the same program and writes its own file. */
#include "probe.h"

#include <sys/wait.h>
#include <unistd.h>

int main(void) {
    int status;
    WANT(DONE, write_file("before.txt", "wb"));
    pid_t child = fork();
    if (child < 0) broken("fork failed");
    if (child == 0) {
        WANT(DONE, write_file("child.txt", "wb"));
        _exit(6);
    }
    if (waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status) != 6) {
        broken("the child failed");
    }
    WANT(DONE, write_file("after.txt", "wb"));
    return 0;
}
