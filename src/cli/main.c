#include "run.h"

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
    "  runtell show FILE [--all | --html PAGE]\n"
    "  runtell diff FILE FILE [--all | --html PAGE]\n"
    "\n"
    "Options:\n"
    "  -o FILE        Save a record of the run to a file\n"
    "      --all      Show everything, not only what fits on a screen\n"
    "      --html PAGE  Make a page with a timeline instead, for a browser\n"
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
    "diff compares two records. Its exit code is 0 if there are no differences that matter,\n"
    "1 if there are some, and 125 if the records cannot be compared.\n";

static int complain(const char *message, const char *what) {
    rt_mask_state state = {0};
    rt_text masked = {0};
    rt_mask_argument(&state, what, &masked);
    fprintf(stderr, "runtell: %s%s\n", message, rt_text_string(&masked));
    rt_text_free(&masked);
    fputs("Try 'runtell --help'.\n", stderr);
    return RT_EXIT_FAILED;
}

/* NULL if the name of the page is fine. Without this a record could be replaced by its page. */
static const char *problem_with_page(const char *html, const char *record, bool all) {
    if (!html[0]) return "--html needs the name of a page";
    if (all) return "--all does not go with --html: the page has everything";
    return record && strcmp(html, record) == 0 ? "the page needs another name than the record"
                                               : NULL;
}

static int show(int argc, char **argv, bool all) {
    const char *file = NULL, *html = NULL;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--all") == 0) all = true;
        else if (strcmp(argv[i], "--html") == 0) html = ++i < argc ? argv[i] : "";
        else if (argv[i][0] == '-' && argv[i][1]) return complain("unknown option ", argv[i]);
        else if (file) return complain("show takes one record", "");
        else file = argv[i];
    }
    if (!file) return complain("show needs a record", "");
    const char *problem = html ? problem_with_page(html, file, all) : NULL;
    return problem ? complain(problem, "") : rt_show(file, all, html);
}

static int diff(int argc, char **argv, bool all) {
    const char *files[2] = {NULL, NULL}, *html = NULL;
    size_t count = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--all") == 0) {
            all = true;
        } else if (strcmp(argv[i], "--html") == 0) {
            html = ++i < argc ? argv[i] : "";
        } else if (argv[i][0] == '-' && argv[i][1]) {
            fputs("To run the diff command of your system: runtell -- diff ...\n", stderr);
            return complain("unknown option ", argv[i]);
        } else {
            if (count < 2) files[count] = argv[i];
            count++;
        }
    }
    if (count != 2) return complain("diff needs two records", "");
    for (int i = 0; i < 2 && html; i++) {
        const char *problem = problem_with_page(html, files[i], all);
        if (problem) return complain(problem, "");
    }
    return rt_diff(files[0], files[1], all, html);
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
    if (!dashes && strcmp(argv[i], "diff") == 0) {
        if (output) return complain("diff has no option -o", "");
        return diff(argc - i - 1, argv + i + 1, all);
    }
    return rt_run((const char *const *)(argv + i), output, all);
}
