/* Tries to write to a file that is read-only. */
#include "probe.h"

int main(void) {
    WANT(DENIED, write_file("locked.txt", "ab"));
    WANT(DONE, read_file("locked.txt"));
    return 0;
}
