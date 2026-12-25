#include "shell.h"

#include <ctype.h>
#include <string.h>

typedef struct word {
    size_t at;
    char *text;      /* without quotes; meaningless if it expands */
    bool expands;    /* contains $, a backslash or a pattern */
    bool quoted;     /* then it is not a keyword */
    bool assignment; /* NAME=... */
} word;

/* These run other commands or change what a name means. */
static const char *const not_understood[] = {
    "!",    "[[",    "alias", "builtin", "case",     "command", "coproc", "do",    "done",
    "elif", "else",  "enable", "esac",   "eval",     "exec",    "fi",     "for",   "function",
    "hash", "if",    "in",    "select",  "source",   "then",    "time",   "trap",  "unalias",
    "until", "while", ".",    NULL};

static const char *const builtins[] = {
    ":",       "[",       "bg",      "bind",     "break",  "caller", "cd",       "compgen",
    "complete", "continue", "declare", "dirs",   "disown", "echo",   "exit",     "export",
    "false",   "fc",      "fg",      "getopts",  "history", "jobs",  "kill",     "let",
    "local",   "logout",  "popd",    "printf",   "pushd",  "pwd",    "read",     "readonly",
    "return",  "set",     "shift",   "shopt",    "suspend", "test",  "times",    "true",
    "type",    "typeset", "ulimit",  "umask",    "unset",  "wait",   NULL};

static bool listed(const char *const *list, const char *name) {
    while (*list && strcmp(*list, name) != 0) list++;
    return *list != NULL;
}

static bool ends_word(char c) {
    return c == '\0' || strchr(" \t\n;&|<>()", c) != NULL;
}

static const char *skip_blanks(const char *p) {
    return p + strspn(p, " \t");
}

/* Skips $NAME, $1, $? and ${NAME...}. NULL for $(...) and everything else. */
static const char *skip_expansion(const char *p) {
    p++;
    if (*p == '{') {
        p += 1 + strcspn(p + 1, "}$`'\"\\{\n");
        return *p == '}' ? p + 1 : NULL;
    }
    if (*p == '\0' || strchr("('\"[", *p)) return NULL;
    return p;
}

/* Reads one word at `p` and returns its end, or NULL if it is not understood. */
static const char *read_word(const char *text, const char *p, rt_scratch *memory, word *w) {
    const char *start = p;
    char *out = rt_scratch_alloc(memory, strlen(p) + 1);
    bool name = true; /* so far this could be the name in NAME=value */
    char quote = 0;
    memset(w, 0, sizeof *w);
    w->at = (size_t)(p - text);
    w->text = out;
    if (!out) return NULL;
    while (quote || !ends_word(*p)) {
        char c = *p;
        if (c == '\0') return NULL; /* the quote never ends */
        if (quote == '\'') {
            if (c == quote) quote = 0;
            else *out++ = c;
            p++;
        } else if (c == '`' || (!quote && (c == '{' || c == '}'))) {
            return NULL;
        } else if (c == '$') {
            w->expands = true;
            if (!(p = skip_expansion(p))) return NULL;
        } else if (c == '\\') {
            w->expands = true;
            if (p[1] == '\0' || p[1] == '\n') return NULL;
            p += 2;
        } else if (c == '"' || (c == '\'' && !quote)) {
            quote = quote ? 0 : c;
            w->quoted = true;
            p++;
        } else {
            if (!quote && strchr("*?[~", c)) w->expands = true;
            *out++ = c;
            p++;
        }
        if (name && !w->quoted && !w->expands && c == '=') w->assignment = out - w->text > 1;
        if (!isalnum((unsigned char)c) && c != '_') name = false;
    }
    *out = '\0';
    if (isdigit((unsigned char)w->text[0])) w->assignment = false;
    if (p - start == 1 && *start == '[') w->expands = false; /* the test command */
    return p;
}

/* `p` is at < or >. Returns the end of the redirection. */
static const char *skip_redirection(const char *text, const char *p, rt_scratch *memory) {
    word target;
    if (p[0] == '<' && p[1] == '<') return NULL; /* the rest of the text may be its input */
    p++;
    if (*p == '>' || *p == '&' || *p == '|') p++;
    p = skip_blanks(p);
    return ends_word(*p) ? NULL : read_word(text, p, memory, &target);
}

static bool sets_path(const word *w) {
    return strncmp(w->text, "PATH=", 5) == 0;
}

typedef struct parser {
    const char *text;
    rt_scratch *memory;
    rt_shell_text *out;
    bool moved;
} parser;

static bool add_command(parser *s, const word *w, bool *builtin) {
    if (w->expands || !*w->text || listed(not_understood, w->text)) return false;
    *builtin = listed(builtins, w->text);
    if (*builtin) {
        if (strcmp(w->text, "cd") == 0 || strcmp(w->text, "pushd") == 0 ||
            strcmp(w->text, "popd") == 0) {
            s->moved = true;
        }
        return true;
    }
    if (s->out->count == RT_SHELL_COMMANDS) return false;
    rt_shell_command c = {w->at, w->text, s->moved};
    s->out->commands[s->out->count++] = c;
    return true;
}

/* One command up to its operator. `*empty` tells whether there was anything at all. */
static const char *parse_command(parser *s, const char *p, bool *empty) {
    bool named = false, builtin = false;
    *empty = true;
    for (;;) {
        word w;
        p = skip_blanks(p);
        if (*p == '#') p += strcspn(p, "\n");
        if (*p == '&' && p[1] == '>') p++;
        if (*p == '<' || *p == '>') {
            if (!(p = skip_redirection(s->text, p, s->memory))) return NULL;
            *empty = false;
            continue;
        }
        if (ends_word(*p)) return *p == '(' || *p == ')' ? NULL : p;
        if (!(p = read_word(s->text, p, s->memory, &w))) return NULL;
        *empty = false;
        bool number = !w.quoted && !w.expands && w.text[strspn(w.text, "0123456789")] == '\0';
        if (number && (*p == '<' || *p == '>')) continue; /* 2>file */
        if (named) {
            if (builtin && (sets_path(&w) || strcmp(w.text, "PATH") == 0)) return NULL;
        } else if (w.assignment) {
            if (sets_path(&w)) return NULL;
        } else {
            if (!add_command(s, &w, &builtin)) return NULL;
            named = true;
        }
    }
}

bool rt_shell_parse(const char *text, rt_scratch *memory, rt_shell_text *out) {
    parser s = {text, memory, out, false};
    const char *p = text;
    size_t commands = 0;
    bool must_follow = false; /* after &&, || and | */
    out->count = 0;
    out->single = false;
    for (;;) {
        bool empty;
        if (!(p = parse_command(&s, p, &empty))) return false;
        if (empty && (must_follow ? *p != '\n' : *p != '\0' && *p != '\n')) return false;
        if (!empty) {
            commands++;
            must_follow = false;
        }
        char c = *p;
        if (c == '\0') break;
        p++;
        if ((c == '&' || c == '|') && *p == c) {
            must_follow = true;
            p++;
        } else if (c == '|') {
            if (*p == '&') return false;
            must_follow = true;
        } else if (c == ';' && *p == ';') {
            return false;
        }
        if (c != '\n') commands++; /* a list, even if nothing follows */
    }
    out->single = commands == 1 && out->count == 1;
    return true;
}

static bool contains(const char *text, size_t length, const char *what) {
    return memmem(text, length, what, strlen(what)) != NULL;
}

/* `return` outside of a function is an error in a script, but ends a sourced one. */
static bool returns_from_script(const char *script, size_t length) {
    const char *end = script + length;
    int depth = 0;
    for (const char *p = script; p < end; p++) {
        if (*p == '{') depth++;
        else if (*p == '}') depth--;
        else if (*p == 'r' && depth <= 0 && end - p >= 6 && memcmp(p, "return", 6) == 0) {
            bool starts = p == script || !(isalnum((unsigned char)p[-1]) || p[-1] == '_');
            bool ends = end - p == 6 || !(isalnum((unsigned char)p[6]) || p[6] == '_');
            if (starts && ends) return true;
        }
    }
    return false;
}

bool rt_shell_minds_sourcing(const char *script, size_t length) {
    static const char *const signs[] = {
        "BASH_SOURCE[1]", "#BASH_SOURCE", "BASH_SOURCE[@]", "FUNCNAME",     "caller",
        "ZSH_EVAL_CONTEXT", "ZSH_ARGZERO", "funcfiletrace", "funcstack",    "$-",
        "${-",            "xtrace",       "BASH_EXECUTION_STRING", NULL};
    if (memchr(script, '\0', length)) return true; /* data after the script */
    if (returns_from_script(script, length)) return true;
    for (size_t i = 0; signs[i]; i++) {
        if (contains(script, length, signs[i])) return true;
    }
    /* set -x, also as part of set -eux: traces show how deep sourcing is nested. */
    for (const char *p = script, *end = script + length;
         (p = memmem(p, (size_t)(end - p), "set -", 5)); p++) {
        for (const char *q = p + 5; q < end && isalpha((unsigned char)*q); q++) {
            if (*q == 'x') return true;
        }
    }
    return false;
}

char *rt_shell_quote(rt_scratch *memory, const char *text) {
    char *out = rt_scratch_alloc(memory, strlen(text) * 4 + 3), *p = out;
    if (!out) return NULL;
    *p++ = '\'';
    for (; *text; text++) {
        if (*text == '\'') {
            memcpy(p, "'\\''", 4);
            p += 4;
        } else {
            *p++ = *text;
        }
    }
    *p++ = '\'';
    *p = '\0';
    return out;
}
