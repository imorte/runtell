/*
 * child <file> <exit code>: writes the file and exits. Started by other probes, which
 * tell their children apart by the arguments. Without arguments it does nothing.
 */
#include "probe.h"

#include <stdlib.h>

int main(int argc, char **argv) {
    if (argc != 3) return 0;
    WANT(DONE, write_file(argv[1], "wb"));
    return atoi(argv[2]);
}
