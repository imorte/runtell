/*
 * Hides secrets in everything that goes into a record or on the screen.
 *
 * There is no way to be sure what is a secret, so this goes by names (`--token`,
 * `DB_PASSWORD=`), places (`user:password@` in a URL), tools that are known to take a
 * secret (`mysql -p...`) and the look of well-known tokens (`ghp_...`). When in doubt it
 * hides.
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
    RT_NEXT_ARGUMENTS   /* all that are not options are secrets */
} rt_next;

/* What earlier arguments say about later ones. Start every command with {0}. */
typedef struct rt_mask_state {
    rt_next next;
    rt_secrecy secrecy;
    bool next_is_script; /* the previous argument was -c or the like */
    bool logging_in;     /* the command has the word `login` in it, */
    bool setting;        /* `set` or `config`, */
    bool keeping;        /* or it puts something into a store for secrets */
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
