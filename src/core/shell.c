#include "shell.h"

#include <stdlib.h>
#include <string.h>

static bool is_blank(char c) {
    return c == ' ' || c == '\t' || c == '\r';
}

static bool is_operator(char c) {
    return c == '\n' || c == ';' || c == '&' || c == '|' || c == '<' || c == '>' || c == '(' ||
           c == ')';
}

static bool is_alnum(char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static const char *find(const char *p, const char *end, char c) {
    const char *found = p < end ? memchr(p, c, (size_t)(end - p)) : NULL;
    return found ? found : end;
}

/* ---- Pieces ---- */

/* Adds `length` characters that stand between `from` and `to` in the script. */
static void add(rt_shell *s, const char *text, size_t length, const char *from, const char *to) {
    if (from == to || s->failed) return;
    if (s->piece_count) {
        /* One character after another needs no new piece. */
        const rt_piece *last = &s->list[s->piece_count - 1];
        bool same = last->to == from && last->quote == s->quote && (size_t)(to - from) == length &&
                    (size_t)(last->to - last->from) == s->text.length - last->at;
        if (same) {
            s->list[s->piece_count - 1].to = to;
            rt_text_add(&s->text, text, length);
            return;
        }
    }
    if (s->piece_count == s->capacity) {
        size_t bigger = s->capacity ? s->capacity * 2 : 16;
        rt_piece *list = realloc(s->list, bigger * sizeof *list);
        if (!list) {
            s->failed = true;
            return;
        }
        s->list = list;
        s->capacity = bigger;
    }
    rt_piece *piece = &s->list[s->piece_count++];
    piece->at = s->text.length;
    piece->from = from;
    piece->to = to;
    piece->quote = s->quote;
    rt_text_add(&s->text, text, length);
}

static void add_plain(rt_shell *s, const char *from, const char *to) {
    add(s, from, (size_t)(to - from), from, to);
}

static void begin_word(rt_shell *s, const char *from) {
    s->from = from;
    s->piece_count = 0;
    s->quote = '\0';
    rt_text_clear(&s->text);
}

static void end_word(rt_shell *s, const char *to) {
    s->to = to;
    s->pieces = s->list;
    s->word = rt_text_string(&s->text);
    s->word_end = s->word + s->text.length;
    if (s->text.failed) s->failed = true;
}

const char *rt_shell_string(rt_shell *s, const char *from, char quote) {
    static const char letters[] = "nrt", meant[] = "\n\r\t";
    const char *p = from;
    begin_word(s, from);
    while (p < s->end && *p != quote) {
        const char *plain = p;
        while (p < s->end && *p != quote && *p != '\\') p++;
        add_plain(s, plain, p);
        if (s->end - p < 2 || *p != '\\') {
            if (p < s->end && *p == '\\') p++;
            continue;
        }
        const char *letter = strchr(letters, p[1]);
        add(s, letter && *letter ? &meant[letter - letters] : p + 1, 1, p, p + 2);
        p += 2;
    }
    end_word(s, p);
    return p < s->end ? p + 1 : p;
}

/* ---- Words ---- */

/* `$(...)` or `...` at `p`. Returns its end, or NULL if it is not to be looked into. */
static const char *skip_inner(rt_shell *s, const char *p) {
    char stop = *p == '`' ? '`' : ')';
    const char *script = p + (*p == '`' ? 1 : 2);
    const char *end = s->inner(s->context, script, stop);
    if (!end) return NULL;
    if (end < s->end) end++;
    add(s, "$", 1, p, end);
    return end;
}

static bool is_inner(const rt_shell *s, const char *p) {
    if (*p == '`') return s->stop != '`';
    return *p == '$' && s->end - p > 1 && p[1] == '(';
}

/* What is between double quotes, from behind the first one. */
static const char *read_double_quoted(rt_shell *s, const char *p) {
    while (p < s->end && *p != '"') {
        const char *plain = p;
        while (p < s->end && *p != '"' && *p != '\\' && !is_inner(s, p)) p++;
        add_plain(s, plain, p);
        if (p == s->end || *p == '"') break;
        if (*p != '\\') {
            const char *end = skip_inner(s, p);
            if (!end) add_plain(s, p, p + 1);
            p = end ? end : p + 1;
        } else if (s->end - p > 1 && p[1] == '\n') {
            p += 2;
        } else if (s->end - p > 1 && strchr("\"\\$`", p[1]) && p[1]) {
            add(s, p + 1, 1, p, p + 2);
            p += 2;
        } else {
            add_plain(s, p, p + 1);
            p++;
        }
    }
    return p < s->end ? p + 1 : p;
}

/* $'...' */
static const char *read_escaped(rt_shell *s, const char *p) {
    while (p < s->end && *p != '\'') {
        if (*p == '\\' && s->end - p > 1) {
            if (is_alnum(p[1])) add_plain(s, p, p + 2);
            else add(s, p + 1, 1, p, p + 2);
            p += 2;
        } else {
            add_plain(s, p, p + 1);
            p++;
        }
    }
    return p < s->end ? p + 1 : p;
}

/* The first character that is more than a part of the word. */
static const char *skip_plain(const rt_shell *s, const char *p) {
    while (p < s->end && !is_blank(*p) && !is_operator(*p) && !strchr("'\"\\$`", *p)) p++;
    return p;
}

static void read_word(rt_shell *s) {
    const char *begin = s->p;
    const char *p = skip_plain(s, begin);
    if (p == s->end || is_blank(*p) || is_operator(*p) || (*p == '`' && s->stop == '`')) {
        s->from = s->word = begin; /* most words are like this */
        s->to = s->word_end = s->p = p;
        s->pieces = NULL;
        s->piece_count = 0;
        return;
    }
    begin_word(s, begin);
    p = begin;
    while (p < s->end && !is_blank(*p) && !is_operator(*p)) {
        const char *plain = p;
        p = skip_plain(s, p);
        add_plain(s, plain, p);
        if (p == s->end || is_blank(*p) || is_operator(*p)) break;
        size_t left = (size_t)(s->end - p);
        const char *next = NULL;
        if (*p == '\'') {
            const char *close = find(p + 1, s->end, '\'');
            s->quote = '\'';
            add_plain(s, p + 1, close);
            next = close < s->end ? close + 1 : close;
        } else if (*p == '"') {
            s->quote = '"';
            next = read_double_quoted(s, p + 1);
        } else if (*p == '\\' && left > 1 && !is_alnum(p[1])) {
            if (p[1] != '\n') add(s, p + 1, 1, p, p + 2);
            next = p + 2;
        } else if (*p == '$' && left > 1 && p[1] == '\'') {
            s->quote = '$';
            next = read_escaped(s, p + 2);
        } else if (*p == '$' && left > 1 && p[1] == '"') {
            next = p + 1;
        } else if (*p == '$' && left > 1 && p[1] == '{') { /* ${x:-a b} is one word */
            const char *close = s->no_brace ? s->end : find(p, s->end, '}');
            s->no_brace = close == s->end; /* do not look for it again and again */
            next = close < s->end ? close + 1 : p + 2;
            add_plain(s, p, next);
        } else if (*p == '`' && s->stop == '`') {
            break;
        } else if (is_inner(s, p)) {
            next = skip_inner(s, p);
        }
        if (!next) { /* a `$` or a backslash, as in C:\Users */
            next = p + 1;
            add_plain(s, p, next);
        }
        s->quote = '\0';
        p = next;
    }
    end_word(s, p);
    s->p = p;
}

/* ---- Tokens ---- */

static void expect_document(rt_shell *s, bool tabs) {
    /* The name can be quoted, but not in a strange way. */
    if (s->documents == RT_MAX_DOCUMENTS) return;
    const char *name = s->from, *end = s->to;
    while (name < end && strchr("'\"\\", *name)) name++;
    while (end > name && strchr("'\"", end[-1])) end--;
    s->document[s->documents].name = name;
    s->document[s->documents].length = (size_t)(end - name);
    s->document[s->documents++].tabs = tabs;
}

/* `p` is at the beginning of a line. */
static rt_token read_document(rt_shell *s) {
    size_t i = s->next_document++;
    const char *line = s->p;
    s->from = line;
    while (line < s->end) {
        const char *end = find(line, s->end, '\n');
        const char *text = line;
        while (s->document[i].tabs && text < end && *text == '\t') text++;
        size_t length = (size_t)(end - text);
        if (length && text[length - 1] == '\r') length--;
        bool last = length == s->document[i].length &&
                    memcmp(text, s->document[i].name, length) == 0;
        if (last) {
            s->to = line;
            s->p = end < s->end && s->next_document < s->documents ? end + 1 : end;
            return RT_TOKEN_DOCUMENT;
        }
        line = end < s->end ? end + 1 : end;
    }
    s->to = s->p = s->end;
    return RT_TOKEN_DOCUMENT;
}

/* Returns false if no word follows: `<(...)`, or an error. */
static bool read_redirection(rt_shell *s, rt_token *token) {
    const char *p = s->p;
    size_t left = (size_t)(s->end - p);
    bool document = left > 1 && p[0] == '<' && p[1] == '<';
    bool input = document && left > 2 && p[2] == '<';
    bool tabs = document && left > 2 && p[2] == '-';
    p += input || tabs ? 3 : document ? 2 : 1;
    if (!document && p < s->end && (*p == '&' || *p == '|' || *p == '>')) p++;
    while (p < s->end && is_blank(*p)) p++;
    s->p = p;
    if (p == s->end || is_operator(*p)) return false;
    read_word(s);
    if (document && !input) expect_document(s, tabs);
    *token = input ? RT_TOKEN_INPUT : RT_TOKEN_FILE;
    return true;
}

static void skip_blanks(rt_shell *s) {
    while (s->p < s->end) {
        if (*s->p == '\\' && s->end - s->p > 1 && s->p[1] == '\n') s->p++;
        else if (!is_blank(*s->p)) return;
        s->p++;
    }
}

rt_token rt_shell_next(rt_shell *s) {
    if (s->next_document) { /* one was the last token */
        if (s->next_document < s->documents) return read_document(s);
        s->next_document = s->documents = 0;
    }
    skip_blanks(s);
    while (s->p < s->end && (*s->p == '<' || *s->p == '>')) {
        rt_token token;
        if (read_redirection(s, &token)) return token;
        skip_blanks(s);
    }
    if (s->p == s->end) return RT_TOKEN_END;
    if (*s->p == s->stop && (s->stop == '`' || !s->open)) return RT_TOKEN_END;
    char c = *s->p;
    if (c == '#') {
        while (s->p < s->end && (*s->p == '#' || is_blank(*s->p))) s->p++;
        s->from = s->p;
        s->to = s->p = find(s->p, s->end, '\n');
        return RT_TOKEN_COMMENT;
    }
    if (c == '\n' && s->documents) { /* they belong to the command that ends here */
        s->p++;
        return read_document(s);
    }
    if (!is_operator(c)) {
        s->after_pipe = false;
        read_word(s);
        return RT_TOKEN_WORD;
    }
    s->from = s->p++;
    s->to = s->p;
    if (c == '(') s->open++;
    if (c == ')' && s->open) s->open--;
    if (c == '\n' && s->after_pipe) return RT_TOKEN_PIPE;
    s->after_pipe = false;
    if (c != '|') return RT_TOKEN_SEPARATOR;
    if (s->p < s->end && *s->p == '|') {
        s->p++;
        return RT_TOKEN_SEPARATOR;
    }
    if (s->p < s->end && *s->p == '&') s->p++;
    s->after_pipe = true;
    return RT_TOKEN_PIPE;
}

void rt_shell_free(rt_shell *s) {
    rt_text_free(&s->text);
    free(s->list);
    s->list = NULL;
}
