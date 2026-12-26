/*
 * Splits the text of a script into words, the way a shell does, and remembers for every
 * word where it came from. Knows quotes, `$(...)`, comments and `<<` documents. It never
 * fails: what is not closed goes on to the end.
 */
#ifndef RUNTELL_SHELL_H
#define RUNTELL_SHELL_H

#include "text.h"

#include <stdbool.h>
#include <stddef.h>

/*
 * A piece of a word and where it is in the script. If it is longer there, it is one
 * character of the word: an escape, or a whole `$(...)`, for which `$` stands.
 */
typedef struct rt_piece {
    size_t at; /* in the word; a piece ends where the next one begins */
    const char *from;
    const char *to;
    char quote; /* the quotes around it, or 0 */
} rt_piece;

typedef enum rt_token {
    RT_TOKEN_END,       /* of the script, or the character it was to stop at */
    RT_TOKEN_WORD,      /* see `word` */
    RT_TOKEN_FILE,      /* the word after `>` or `<` */
    RT_TOKEN_INPUT,     /* the word after `<<<` */
    RT_TOKEN_DOCUMENT,  /* the lines after `<<EOF`, only `from` and `to` */
    RT_TOKEN_COMMENT,   /* the same */
    RT_TOKEN_PIPE,      /* `|`: another command, which reads what this one writes */
    RT_TOKEN_SEPARATOR  /* another command */
} rt_token;

#define RT_MAX_DOCUMENTS 4

typedef struct rt_shell rt_shell;
struct rt_shell {
    const char *p;
    const char *end;
    char stop; /* ')' or '`' inside a word of another script, else 0 */

    /* Handles the script in `$(...)` and returns where it ended. NULL: no more depth. */
    const char *(*inner)(void *context, const char *script, char stop);
    void *context;

    /* The last token. The word is valid until the next one. */
    const char *from;
    const char *to;
    const char *word;
    const char *word_end;
    const rt_piece *pieces; /* NULL if the word stands in the script as it is */
    size_t piece_count;

    /* Private. */
    rt_text text;
    rt_piece *list;
    size_t capacity;
    char quote;
    bool no_brace;
    size_t open; /* parentheses */
    bool after_pipe;
    size_t documents;
    size_t next_document;
    struct {
        const char *name;
        size_t length;
        bool tabs; /* <<- */
    } document[RT_MAX_DOCUMENTS];
    bool failed; /* out of memory */
};

/* The caller fills in p, end, stop, inner and context, the rest is zero. */
rt_token rt_shell_next(rt_shell *s);
void rt_shell_free(rt_shell *s);

/*
 * Reads a string with C escapes, as in JSON, into the word. `from` is behind the opening
 * quote. Returns what is behind the closing one.
 */
const char *rt_shell_string(rt_shell *s, const char *from, char quote);

#endif
