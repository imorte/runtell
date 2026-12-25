/* Lists a directory, the current directory and a directory that does not exist. */
#include "probe.h"

int main(void) {
    WANT(DONE, list_directory("full"));
    WANT(DONE, list_directory("."));
    WANT(MISSING, list_directory("gone"));
    return 0;
}
