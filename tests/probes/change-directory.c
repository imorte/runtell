/* Uses relative paths before and after changing directory. */
#include "probe.h"

int main(void) {
    WANT(DONE, read_file("a.txt"));
    WANT(DONE, change_directory("sub"));
    WANT(DONE, read_file("a.txt"));
    WANT(DONE, read_file("../b.txt"));
    WANT(DONE, change_directory("deep"));
    WANT(DONE, write_file("./c.txt", "wb"));
    WANT(DONE, change_directory("../.."));
    WANT(DONE, read_file("sub/../b.txt"));
    WANT(DONE, delete_file("sub/deep/c.txt"));
    return 0;
}
