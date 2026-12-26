#include "run.h"

#include "display.h"
#include "platform.h"
#include "secrets.h"
#include "text.h"

#include <stdio.h>
#include <string.h>

static const char help[] =
    "Runtell runs a command and tells you what it did.\n"
    "\n"
    "Usage:\n"
    "  runtell [-o FILE] [--all] [--] <command> [arguments]\n"
    "  runtell show FILE [--all]\n"
    "\n"
    "Options:\n"
    "  -o FILE        Save a record of the run to a file\n"
    "      --all      Show every file and program, not only what fits on a screen\n"
    "  -h, --help     Show this help\n"
    "      --version  Show the version\n"
    "\n"
    "To run a command that is itself called show or diff, put -- before it:\n"
    "  runtell -- diff old.txt new.txt\n"
    "\n"
    "The summary goes to stderr after the command has ended, and Runtell exits with the\n"
    "command's own exit code. If the command was not run, the code is 125, 126 if it cannot\n"
    "be started, 127 if it does not exist.\n"
    "\n"
    "This is an early version. It shows files and programs. Network, environment variables\n"
    "and comparing two records are still to come.\n";

static int complain(const char *message, const char *what) {
    rt_mask_state state = {0};
    rt_text masked = {0};
    rt_mask_argument(&state, what, &masked);
    fprintf(stderr, "runtell: %s%s\n", message, rt_text_string(&masked));
    rt_text_free(&masked);
    fputs("Try 'runtell --help'.\n", stderr);
    return RT_EXIT_FAILED;
}

static int show(int argc, char **argv, bool all) {
    const char *file = NULL;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--all") == 0) all = true;
        else if (argv[i][0] == '-' && argv[i][1]) return complain("unknown option ", argv[i]);
        else if (file) return complain("show takes one record", "");
        else file = argv[i];
    }
    if (!file) return complain("show needs a record", "");
    return rt_show(file, all);
}

/* People who type this want either of two things, and get neither. */
static int diff(char **argv) {
    rt_text command = {0};
    rt_show_command(&command, NULL, (const char *const *)argv, 200);
    fprintf(stderr,
            "runtell: comparing two records does not work yet, a later version will do it.\n"
            "To run the diff command of your system: runtell -- %s\n",
            rt_text_string(&command));
    rt_text_free(&command);
    return RT_EXIT_FAILED;
}

int main(int argc, char **argv) {
    const char *output = NULL;
    bool all = false;
    bool dashes = false; /* after `--` it is a command, even if it is called show */
    int i = 1;
    argv = rt_take_arguments(argc, argv);
    if (argc < 2) {
        fputs(help, stderr);
        return RT_EXIT_FAILED;
    }
    for (; i < argc && argv[i][0] == '-'; i++) {
        const char *option = argv[i];
        if (strcmp(option, "-h") == 0 || strcmp(option, "--help") == 0) {
            fputs(help, stdout);
            return 0;
        }
        if (strcmp(option, "--version") == 0) {
            puts("runtell " RUNTELL_VERSION);
            return 0;
        }
        if (strcmp(option, "--") == 0) {
            dashes = true;
            i++;
            break;
        }
        if (strcmp(option, "--all") == 0) {
            all = true;
        } else if (strcmp(option, "-o") == 0) {
            if (++i == argc || !argv[i][0]) return complain("-o needs a file name", "");
            output = argv[i];
        } else {
            return complain("unknown option ", option);
        }
    }
    if (i == argc) return complain("there is no command to run", "");

    if (!dashes && strcmp(argv[i], "show") == 0) {
        if (output) return complain("show has no option -o", "");
        return show(argc - i - 1, argv + i + 1, all);
    }
    if (!dashes && strcmp(argv[i], "diff") == 0) return diff(argv + i);
    return rt_run((const char *const *)(argv + i), output, all);
}
