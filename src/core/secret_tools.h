/* Programs that are known to take a secret in a place of their own. */
#ifndef RUNTELL_SECRET_TOOLS_H
#define RUNTELL_SECRET_TOOLS_H

#include <stdbool.h>

typedef struct rt_tool {
    const char *name;
    const char *separate; /* short options with a secret in the next argument */
    const char *attached; /* short options with the secret right behind them */
    const char *login;    /* short options with `user:password` */
    const char *others;   /* short options with something else, NULL if they are not combined */
    unsigned flags;
} rt_tool;

enum {
    RT_TOOL_BUILDS = 1 << 0,       /* containers: --user is `user:group`, --secret `id=x` */
    RT_TOOL_KEEPS_SECRETS = 1 << 1, /* `<tool> ... name=<secret>` */
    RT_TOOL_SHELL = 1 << 2,        /* what follows -c is a shell script */
    RT_TOOL_SEARCHES = 1 << 3,     /* `<tool> password file`: words are only words */
    RT_TOOL_WRITES = 1 << 4,       /* writes its arguments to its output */
    RT_TOOL_READS_SECRET = 1 << 5, /* reads a secret from its input */
    RT_TOOL_HAS_MESSAGES = 1 << 6, /* -m is a text for people */
    RT_TOOL_NAMES_KEYS = 1 << 7,   /* KEY=value is any variable */
    RT_TOOL_STARTS_ANOTHER = 1 << 8, /* the command comes after it */
    RT_TOOL_RUNS_TEXT = 1 << 9     /* an argument with spaces is a shell script */
};

/* The last name in a path, without `.exe`. NULL if there is nothing to know about it. */
const rt_tool *rt_find_tool(const char *path, const char *end);

/*
 * If `word` after `tool` means that a secret follows without an option: which of the
 * following words it is, starting with 1, otherwise 0. `word` is NULL for the tool itself.
 */
unsigned rt_words_until_secret(const rt_tool *tool, const char *word, const char *end);

bool rt_is_tool(const rt_tool *tool, const char *name);

#endif
