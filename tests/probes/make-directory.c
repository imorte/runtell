/* Makes a directory, one inside it, and fails to make one that exists. */
#include "probe.h"

int main(void) {
    WANT(DONE, make_directory("new"));
    WANT(DONE, make_directory("new/inner"));
    WANT(OTHER_ERROR, make_directory("old"));
    return 0;
}
