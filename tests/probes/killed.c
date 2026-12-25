/* Is killed right after writing a file, without a chance to clean up. */
#include "probe.h"

#include <signal.h>

int main(void) {
    WANT(DONE, write_file("last-words.txt", "wb"));
    raise(SIGKILL);
    return 0;
}
