/* Eight threads write and read 25 files each at the same time. */
#include "probe.h"

#include <stdio.h>

#define THREADS 8

static void work(int thread) {
    char path[64];
    for (int i = 0; i < 25; i++) {
        snprintf(path, sizeof path, "thread-%d-file-%d.txt", thread, i);
        WANT(DONE, write_file(path, "wb"));
        WANT(DONE, read_file(path));
    }
}

#ifdef _WIN32

#include <process.h>
#include <windows.h>

static unsigned __stdcall run(void *number) {
    work(*(const int *)number);
    return 0;
}

int main(void) {
    HANDLE threads[THREADS];
    int numbers[THREADS];
    for (int i = 0; i < THREADS; i++) {
        numbers[i] = i;
        threads[i] = (HANDLE)_beginthreadex(NULL, 0, run, &numbers[i], 0, NULL);
        if (!threads[i]) broken("no thread");
    }
    WaitForMultipleObjects(THREADS, threads, TRUE, INFINITE);
    return 0;
}

#else

#include <pthread.h>

static void *run(void *number) {
    work(*(const int *)number);
    return NULL;
}

int main(void) {
    pthread_t threads[THREADS];
    int numbers[THREADS];
    for (int i = 0; i < THREADS; i++) {
        numbers[i] = i;
        if (pthread_create(&threads[i], NULL, run, &numbers[i]) != 0) broken("no thread");
    }
    for (int i = 0; i < THREADS; i++) pthread_join(threads[i], NULL);
    return 0;
}

#endif
