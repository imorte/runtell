/*
 * Hides secrets in command lines before they are written to a record.
 *
 * There is no way to be sure what is a secret, so this goes by names (`--token`,
 * `DB_PASSWORD=`), places (`user:password@` in a URL) and the look of well-known
 * tokens (`ghp_...`). When in doubt it hides.
 */
#ifndef RUNTELL_SECRETS_H
#define RUNTELL_SECRETS_H

#include "text.h"

#include <stdbool.h>

/* What earlier arguments say about the next one. Start every command with {0}. */
typedef struct rt_mask_state {
    enum { RT_NEXT_PLAIN, RT_NEXT_SECRET, RT_NEXT_LOGIN } next;
    bool next_is_script; /* the previous argument was -c or the like */
    bool logging_in;     /* the command has the word `login` in it */
    const struct rt_tool *tool;
} rt_mask_state;

/* Call for each argument in turn. Appends it to `out` with every secret as `***`. */
void rt_mask_argument(rt_mask_state *state, const char *argument, rt_text *out);

#endif
