/* Writes text and bytes to stdout and stderr, more than a pipe holds, and exits with 7. */
#include <stdio.h>

int main(void) {
    fputs("stdout: first line\n", stdout);
    fflush(stdout);
    fputs("stderr: first line\n", stderr);
    for (int i = 0; i < 20000; i++) printf("line %d\n", i);
    for (int i = 0; i < 256; i++) putchar(i);
    fflush(stdout);
    fputs("stderr: runtell: no newline at the end", stderr);
    return 7;
}
