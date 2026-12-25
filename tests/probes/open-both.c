/* Opens files for reading and writing at once, which is a write and then a read each. */
#include "probe.h"

int main(void) {
    WANT(DONE, write_file("old.txt", "r+b"));
    WANT(DONE, write_file("new.txt", "w+b"));
    return 0;
}
