/* Appends to a file that exists and to one that does not. */
#include "probe.h"

int main(void) {
    WANT(DONE, write_file("log.txt", "ab"));
    WANT(DONE, write_file("new.txt", "ab"));
    return 0;
}
