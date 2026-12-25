/* Writes and reads files whose names are easy to get wrong. */
#include "probe.h"

static const char *const names[] = {
    "with space.txt",
    " leading.txt",
    "it's.txt",
    "percent%20s%n.txt",
    "$dollar.txt",
    "~tilde.txt",
    "#hash.txt",
    "semi;colon.txt",
    "-dash.txt",
    "[brackets]{braces}.txt",
    "имя.txt",
    "日本語.txt",
    "🙂.txt",
#ifndef _WIN32
    "double\"quote.txt",
    "back\\slash.txt",
    "star*question?.txt",
    "new\nline.txt",
    "\x01\x1f\x7f.txt",
    "colon:.txt",
#endif
#ifdef __linux__
    "\xff\xfe.txt",
    "cut \xd0.txt",
#endif
};

int main(void) {
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
        WANT(DONE, write_file(names[i], "wb"));
        WANT(DONE, read_file(names[i]));
    }
    return 0;
}
