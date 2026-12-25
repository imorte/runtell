/* Creates a file and overwrites another one. */
#include "probe.h"

int main(void) {
    WANT(DONE, write_file("new.txt", "wb"));
    WANT(DONE, write_file("old.txt", "wb"));
    return 0;
}
