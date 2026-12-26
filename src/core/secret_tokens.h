/* Tokens that are recognised by how they look, such as `ghp_...`. */
#ifndef RUNTELL_SECRET_TOKENS_H
#define RUNTELL_SECRET_TOKENS_H

#include <stddef.h>

/*
 * Returns the end of the token that starts at `p`, or NULL. The first `prefix` characters
 * say what kind it is and are no secret.
 */
const char *rt_end_of_token(const char *p, const char *end, size_t *prefix);

#endif
