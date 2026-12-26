/*
 * Hides secrets in everything that goes into a record or on the screen.
 *
 * There is no way to be sure what is a secret, so this goes by names (`--token`,
 * `DB_PASSWORD=`), places (`user:password@` in a URL), tools that are known to take a
 * secret (`mysql -p...`) and the look of well-known tokens (`ghp_...`). An argument that
 * is a command itself, as after `sh -c`, is split into words like a shell does it, and
 * the words are treated like arguments. When in doubt it hides.
 */
#ifndef RUNTELL_SECRETS_H
#define RUNTELL_SECRETS_H

#include "secret_names.h"
#include "text.h"

#include <stdbool.h>

/* What the next argument will be. */
typedef enum rt_next {
    RT_NEXT_PLAIN,
    RT_NEXT_VALUE,      /* the value of an option, see `secrecy` */
    RT_NEXT_LOGIN,      /* `user:password` */
    RT_NEXT_ASSIGNMENT, /* `name=secret` */
    RT_NEXT_NAME,       /* the name of what comes after it */
    RT_NEXT_COMPARISON, /* `=`, and then a secret */
    RT_NEXT_MESSAGE     /* a text for people */
} rt_next;

typedef enum rt_script {
    RT_SCRIPT_NONE,
    RT_SCRIPT_UNKNOWN, /* -c or the like: can be any language */
    RT_SCRIPT_SHELL
} rt_script;

/* What earlier arguments say about later ones. Start every command with {0}. */
typedef struct rt_mask_state {
    rt_next next;
    rt_secrecy secrecy;
    rt_script script;       /* what the next argument is */
    unsigned secret_word;   /* this word from here on, and all after it, are secrets, or 0 */
    bool named;             /* the name of the program is behind us */
    bool prose;             /* may be an ordinary text and no command */
    bool logging_in;        /* the command has the word `login` in it, */
    bool setting;           /* `set` or `config`, */
    bool keeping;           /* or it puts something into a store for secrets */
    bool reads_secret;      /* its input is a secret */
    bool batch, no_file;    /* htpasswd -b, -n */
    const struct rt_tool *tool;
} rt_mask_state;

/* Call for each argument in turn. Appends it to `out` with every secret as `***`. */
void rt_mask_argument(rt_mask_state *state, const char *argument, rt_text *out);

/*
 * For paths, host names, messages. Programs try arguments as file names, so a URL with a
 * password can be part of a path, with one slash instead of two.
 */
void rt_mask_string(const char *s, rt_text *out);

#endif
