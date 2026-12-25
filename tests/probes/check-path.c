/* Checks whether a file, a directory and something missing exist, without opening them. */
#include "probe.h"

int main(void) {
    WANT(DONE, check_path("here.txt"));
    WANT(DONE, check_path("directory"));
    WANT(MISSING, check_path("gone.txt"));
    return 0;
}
