/* Uses the home directory and the temporary directory. */
#include "probe.h"

#include <stdio.h>
#include <stdlib.h>

#ifdef _WIN32
#define HOME "USERPROFILE"
#define TMP "TEMP"
#else
#define HOME "HOME"
#define TMP "TMPDIR"
#endif

static const char *in(const char *variable, const char *name) {
    static char path[4096];
    const char *directory = getenv(variable);
    if (!directory) broken("the environment is incomplete");
    snprintf(path, sizeof path, "%s/%s", directory, name);
    return path;
}

int main(void) {
    WANT(DONE, read_file(in(HOME, "settings.txt")));
    WANT(DONE, write_file(in(TMP, "scratch.txt"), "wb"));
    WANT(DONE, delete_file(in(TMP, "scratch.txt")));
    return 0;
}
