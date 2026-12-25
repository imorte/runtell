/* Renames a file, a file over another one, a directory and something missing. */
#include "probe.h"

int main(void) {
    WANT(DONE, rename_path("a.txt", "b.txt"));
    WANT(DONE, rename_path("b.txt", "target.txt"));
    WANT(DONE, rename_path("directory", "moved"));
    WANT(MISSING, rename_path("gone.txt", "never.txt"));
    return 0;
}
