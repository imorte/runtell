/* Writes, reads and deletes 2500 files: more events than one segment holds. */
#include "probe.h"

#include <stdio.h>

#define DIRECTORY "a-directory-with-a-rather-long-name-so-that-the-events-take-more-room"

int main(void) {
    char path[256];
    for (int i = 0; i < 2500; i++) {
        snprintf(path, sizeof path, DIRECTORY "/%d.txt", i);
        WANT(DONE, write_file(path, "wb"));
        WANT(DONE, read_file(path));
        WANT(DONE, delete_file(path));
    }
    return 0;
}
