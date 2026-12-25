/*
 * A command for the tests of the command line.
 *
 * usage: command exit <code> | echo | crash | wait <file> | rmdir <directory> |
 *                wait-for-reader <code>
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#define rmdir _rmdir
#define pause_ms(n) Sleep(n)
#else
#include <unistd.h>
#define pause_ms(n) usleep((n) * 1000)
#endif

int main(int argc, char **argv) {
    if (argc == 3 && strcmp(argv[1], "exit") == 0) return atoi(argv[2]);
    if (argc == 3 && strcmp(argv[1], "wait-for-reader") == 0) {
        pause_ms(200); /* until the reader of our output is gone */
        return atoi(argv[2]);
    }
    if (argc == 2 && strcmp(argv[1], "echo") == 0) {
        int c;
        while ((c = getchar()) != EOF) putchar(c);
        fputs("this is stderr\n", stderr);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "crash") == 0) {
        signal(SIGTERM, SIG_DFL);
        raise(SIGTERM);
    }
    if (argc == 3 && strcmp(argv[1], "rmdir") == 0) return rmdir(argv[2]) == 0 ? 0 : 2;
    if (argc == 3 && strcmp(argv[1], "wait") == 0) {
        FILE *f = fopen(argv[2], "w"); /* tells the test that we are running */
        if (!f || fclose(f) != 0) return 2;
        for (int i = 0; i < 1000; i++) pause_ms(10);
        return 3; /* nobody stopped us */
    }
    return 2;
}
