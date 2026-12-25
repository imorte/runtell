#include "runtell/observer.h"

#include <stdio.h>
#include <string.h>

/*
 * The command's own exit code is passed through, so Runtell's failures use the
 * same codes as env, timeout and docker run.
 */
#define EXIT_RUNTELL_FAILED 125

static const char help[] =
    "Runtell runs a command and tells you what it did.\n"
    "\n"
    "Usage:\n"
    "  runtell [options] [--] <command> [arguments]\n"
    "  runtell show <record>\n"
    "  runtell diff <record> <record>\n"
    "\n"
    "Options:\n"
    "  -h, --help     Show this help\n"
    "      --version  Show the version\n"
    "\n"
    "This is an early version: running commands, show and diff do not work yet.\n";

static int not_yet(const char *what) {
    fprintf(stderr, "runtell: %s does not work yet\n", what);
    return EXIT_RUNTELL_FAILED;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fputs(help, stderr);
        return EXIT_RUNTELL_FAILED;
    }
    const char *first = argv[1];
    if (strcmp(first, "-h") == 0 || strcmp(first, "--help") == 0) {
        fputs(help, stdout);
        return 0;
    }
    if (strcmp(first, "--version") == 0) {
        puts("runtell " RUNTELL_VERSION);
        return 0;
    }
    if (strcmp(first, "show") == 0 || strcmp(first, "diff") == 0) return not_yet(first);
    if (first[0] == '-' && strcmp(first, "--") != 0) {
        fprintf(stderr, "runtell: unknown option %s\n", first);
        return EXIT_RUNTELL_FAILED;
    }
    if (!rt_observer_native()) return not_yet("running commands on this system");
    return not_yet("running commands");
}
