/* A single process looking for headers. Tell large.py when the command is done. */
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    long n = strtol(argv[1], NULL, 10);
    for (long i = 0; i < n; i++) {
        char path[80];
        struct stat st;
        snprintf(path, sizeof path, "/runtell-missing/include/header-%04ld.h", i % 4096);
        if (stat(path, &st) == 0) return 3;
    }
    struct timespec end;
    if (clock_gettime(CLOCK_MONOTONIC, &end) != 0) return 4;
    printf("%lld.%09ld\n", (long long)end.tv_sec, end.tv_nsec);
    return 23;
}
