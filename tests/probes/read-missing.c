/* Tries to read a file that does not exist, also in a directory that does not exist. */
#include "probe.h"

int main(void) {
    WANT(MISSING, read_file("gone.txt"));
    WANT(MISSING, read_file("gone/a.txt"));
    return 0;
}
