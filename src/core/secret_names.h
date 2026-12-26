/* What names say about values: `--password`, `DB_TOKEN=`, `X-Api-Key:`. */
#ifndef RUNTELL_SECRET_NAMES_H
#define RUNTELL_SECRET_NAMES_H

#include <stdbool.h>
#include <stddef.h>

typedef enum rt_secrecy {
    RT_HARMLESS,
    RT_SECRET,
    RT_SECRET_IF_RANDOM,  /* `--key`: can be a file, a column or a real key */
    RT_SECRET_IF_NO_NUMBER, /* `--tokens`: often says how many */
    RT_SECRET_IF_NO_PATH  /* `Pwd=`: a password or a directory */
} rt_secrecy;

/* For options, assignments and JSON. Names are pieces of a longer text. */
rt_secrecy rt_name_secrecy(const char *name, const char *end);

/* The same with the value at hand. */
bool rt_is_secret_value(rt_secrecy secrecy, const char *value, const char *end);

/*
 * `Name: value`. Colons are common in ordinary text and in names of images and scripts,
 * so this is stricter: `Fix token: handle expiry` and `auth:login` are harmless. `end` is
 * the end of the first word of the value, `alone` says that there is nothing else in the
 * text, and `message` that it was written for people: `Password: allow spaces`.
 */
bool rt_is_secret_header(const char *name, const char *name_end, const char *value,
                         const char *end, bool alone, bool message);

/*
 * A word that is not an option but still announces a secret, as in `aws configure set
 * aws_secret_access_key x`. `after_set` says that a word like `set` came before it, and
 * `compound` that one general word like `token` is not enough.
 */
bool rt_announces_secret(const char *word, const char *end, bool after_set, bool compound);

/* `--password-stdin`: the secret comes through a pipe. */
bool rt_is_secret_input(const char *name, const char *end);

/* Is `what`, in lower case, the last word of the name? */
bool rt_is_name_of(const char *name, const char *end, const char *what);

/* Long, and a mix of letters and digits, as people do not write. */
bool rt_looks_random(const char *s, const char *end, size_t shortest);

/* `word` is in lower case. */
bool rt_same_word(const char *s, const char *end, const char *word);

#endif
