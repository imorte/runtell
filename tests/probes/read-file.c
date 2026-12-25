/* Reads a file. */
#include "probe.h"

int main(void) {
    WANT(DONE, read_file("a.txt"));
    return 0;
}
