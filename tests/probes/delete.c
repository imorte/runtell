/* Deletes a file, an empty directory and something missing. */
#include "probe.h"

int main(void) {
    WANT(DONE, delete_file("a.txt"));
    WANT(DONE, delete_directory("directory"));
    WANT(MISSING, delete_file("gone.txt"));
    return 0;
}
