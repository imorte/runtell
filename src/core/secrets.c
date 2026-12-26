#include "secrets.h"

#include "secret_tokens.h"
#include "secret_tools.h"
#include "shell.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define MASK "***"

/* Scripts in scripts: what is deeper than this is hidden as a whole. */
#define MAX_DEPTH 10

/*
 * Arguments can be hundreds of kilobytes long and are not under our control. Everything
 * here must go through them once: look ahead only as far as what is then skipped, or a
 * fixed distance, or remember the result.
 */

/* ---- Characters ---- */

static bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static bool is_quote(char c) {
    return c == '"' || c == '\'';
}

static bool is_slash(char c) {
    return c == '/' || c == '\\';
}

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

static bool is_alnum(char c) {
    return is_digit(c) || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static bool is_name_char(char c) {
    return is_alnum(c) || c == '_' || c == '-' || c == '.';
}

static bool starts_with(const char *p, const char *end, const char *start) {
    size_t n = strlen(start);
    return (size_t)(end - p) >= n && memcmp(p, start, n) == 0;
}

static bool is_one_of(const char *p, const char *end, const char *const *list, size_t count) {
    for (size_t i = 0; i < count; i++) {
        if (strlen(list[i]) == (size_t)(end - p) && starts_with(p, end, list[i])) return true;
    }
    return false;
}

/* ---- What is hidden ---- */

/* Parts of a text that must not be shown. */
typedef struct cut {
    const char *from;
    const char *to;
} cut;

typedef struct cuts {
    cut *list;
    size_t count;
    size_t capacity;
    bool failed; /* out of memory */
} cuts;

static void hide(cuts *c, const char *from, const char *to) {
    if (from >= to || c->failed) return;
    if (c->count && c->list[c->count - 1].from <= from && from <= c->list[c->count - 1].to) {
        if (to > c->list[c->count - 1].to) c->list[c->count - 1].to = to;
        return;
    }
    if (c->count == c->capacity) {
        size_t bigger = c->capacity ? c->capacity * 2 : 16;
        cut *list = realloc(c->list, bigger * sizeof *list);
        if (!list) {
            c->failed = true;
            return;
        }
        c->list = list;
        c->capacity = bigger;
    }
    c->list[c->count].from = from;
    c->list[c->count++].to = to;
}

static int by_place(const void *a, const void *b) {
    const cut *x = a, *y = b;
    return x->from < y->from ? -1 : x->from > y->from;
}

/* Puts the parts in order and joins those that overlap or touch. */
static void tidy(cuts *c) {
    size_t kept = 0;
    bool sorted = true;
    for (size_t i = 1; i < c->count; i++) sorted = sorted && c->list[i - 1].to < c->list[i].from;
    if (sorted) return;
    qsort(c->list, c->count, sizeof *c->list, by_place);
    for (size_t i = 1; i < c->count; i++) {
        if (c->list[i].from > c->list[kept].to) c->list[++kept] = c->list[i];
        else if (c->list[i].to > c->list[kept].to) c->list[kept].to = c->list[i].to;
    }
    c->count = kept + 1;
}

/* Where the character `at` of the word, in this piece, begins in the script, or ends. */
static const char *place_of(const rt_shell *word, size_t piece, size_t at, bool is_end) {
    const rt_piece *p = &word->pieces[piece];
    size_t end = piece + 1 < word->piece_count ? word->pieces[piece + 1].at
                                               : (size_t)(word->word_end - word->word);
    if ((size_t)(p->to - p->from) != end - p->at) return is_end ? p->to : p->from;
    return p->from + (at - p->at);
}

/*
 * Hides in the script what was found in one of its words. Quotes stay where they are, so
 * what is left is still a script: -p'***'.
 */
static void hide_in_script(cuts *found, const rt_shell *word, cuts *out) {
    size_t piece = 0;
    if (found->failed) out->failed = true;
    tidy(found);
    for (size_t i = 0; i < found->count; i++) {
        size_t from = (size_t)(found->list[i].from - word->word);
        size_t to = (size_t)(found->list[i].to - word->word);
        while (piece + 1 < word->piece_count && word->pieces[piece + 1].at <= from) piece++;
        size_t last = piece;
        while (last + 1 < word->piece_count && word->pieces[last + 1].at < to) last++;
        const char *begin = place_of(word, piece, from, false);
        const char *end = place_of(word, last, to, true);
        if (word->pieces[piece].quote == word->pieces[last].quote) {
            hide(out, begin, end);
            continue;
        }
        for (size_t k = piece; k <= last; k++) {
            hide(out, k == piece ? begin : word->pieces[k].from,
                 k == last ? end : word->pieces[k].to);
        }
    }
}

/* ---- Going through a text ---- */

#define MAX_QUOTES 8

typedef struct scan {
    rt_mask_state *state; /* NULL if this is not an argument */
    cuts *out;
    const char *begin;
    const char *end;
    bool script;     /* values end where the shell ends them */
    bool message;    /* written for people */
    bool had_space;  /* there was a space before this point */
    bool identified; /* SQL: IDENTIFIED BY '...' */
    bool netrc;      /* machine ... password ... */
    char quotes[MAX_QUOTES]; /* open quotes, innermost last */
    size_t depth;

    /* The word that was last searched for an `@`, see last_at. */
    const char *word_end;
    const char *word_at;
} scan;

static char open_quote(const scan *s) {
    return s->depth ? s->quotes[s->depth - 1] : '\0';
}

/* A quote without a partner is an apostrophe. */
static void track_quote(scan *s, const char *p) {
    if (open_quote(s) == *p) {
        s->depth--;
    } else if (s->depth < MAX_QUOTES && memchr(p + 1, *p, (size_t)(s->end - p - 1))) {
        s->quotes[s->depth++] = *p;
    }
}

/* Up to the end of the surrounding quotes, or to the end of everything. */
static const char *end_of_quoted(const scan *s, const char *p, const char *stops) {
    char quote = open_quote(s);
    while (p < s->end) {
        if (*p == '\\' && quote && s->end - p > 1) {
            p += 2;
            continue;
        }
        if ((quote && *p == quote) || strchr(stops, *p)) break;
        p++;
    }
    return p;
}

/* Up to the next space or one of `stops`. Quoted parts belong to the word. */
static const char *end_of_word(const scan *s, const char *p, const char *stops) {
    char outer = open_quote(s);
    if (s->end - p > 1 && p[0] == '\\' && is_quote(p[1])) { /* \"value\" */
        for (const char *at = p + 2; s->end - at > 1; at++) {
            if (at[0] == '\\' && at[1] == p[1]) return at + 2;
        }
        return s->end;
    }
    while (p < s->end && !is_space(*p) && !strchr(stops, *p) && !(outer && *p == outer)) {
        if (*p == '\\' && s->end - p > 1) {
            p += 2;
            continue;
        }
        char quote = is_quote(*p) ? *p : '\0';
        p++;
        if (!quote || !memchr(p, quote, (size_t)(s->end - p))) continue;
        while (p < s->end && *p != quote) {
            p += *p == '\\' && quote == '"' && s->end - p > 1 ? 2 : 1;
        }
        if (p < s->end) p++;
    }
    return p < s->end ? p : s->end;
}

static bool starts_quoted(const scan *s, const char *p) {
    return p > s->begin && s->depth && p[-1] == open_quote(s);
}

/* ---- Logins ---- */

static bool is_scheme(const char *p, const char *end) {
    static const char *const schemes[] = {"bearer", "basic", "digest", "token"};
    for (size_t i = 0; i < COUNT(schemes); i++) {
        if (rt_same_word(p, end, schemes[i])) return true;
    }
    return false;
}

/* What stands between user and password: `:`, for some tools also `%` or `,`. */
static const char *login_separator(const rt_tool *tool, const char *p, const char *end) {
    const char *colon = memchr(p, ':', (size_t)(end - p));
    if (colon || !tool) return colon;
    if (strchr(tool->login, 'U')) return memchr(p, '%', (size_t)(end - p));
    return rt_is_tool(tool, "lftp") ? memchr(p, ',', (size_t)(end - p)) : NULL;
}

/*
 * Returns where the password in `user:password` starts, or NULL if it is something else:
 * `1000:1000` is a user and a group, `http://...` a URL.
 */
static const char *password_of(const rt_tool *tool, const char *p, const char *end) {
    const char *separator = login_separator(tool, p, end);
    if (!separator || separator + 1 == end || starts_with(separator, end, "://")) return NULL;
    if (tool && tool->flags & RT_TOOL_BUILDS) return NULL;
    for (const char *at = p; at < end; at++) {
        if (!is_digit(*at) && at != separator) return separator + 1;
    }
    return NULL;
}

/* `user:password@host` without a scheme. Versions of packages look alike. */
static const char *mask_bare_login(scan *s, const char *p, const char *end) {
    static const char *const harmless[] = {"npm:", "git:", "github:", "file:", "workspace:"};
    const char *at = memchr(p, '@', (size_t)(end - p));
    const char *colon = at ? memchr(p, ':', (size_t)(at - p)) : NULL;
    if (!colon || colon == p || at == colon + 1 || at + 1 == end) return NULL;
    if (memchr(p, '/', (size_t)(at - p))) return NULL;
    if (starts_with(at, end, "@sha")) return NULL; /* image:tag@sha256:... */
    for (size_t i = 0; i < COUNT(harmless); i++) {
        if (starts_with(p, end, harmless[i])) return NULL;
    }
    hide(s->out, colon + 1, at);
    return at;
}

/* At the colon of `scheme://`: returns what follows it, or NULL. `C:\` has no scheme. */
static const char *after_scheme(const scan *s, const char *colon) {
    const char *p = colon + 1;
    if (colon - s->begin < 2 || !is_alnum(colon[-1]) || !is_name_char(colon[-2])) return NULL;
    while (p < s->end && is_slash(*p)) p++;
    return p > colon + 1 ? p : NULL;
}

/* The last `@` in the word around `p`, but not before `p`. */
static const char *last_at(scan *s, const char *p) {
    if (p >= s->word_end) {
        s->word_end = end_of_word(s, p, "");
        s->word_at = NULL;
        for (const char *at = p; at < s->word_end; at++) {
            if (*at == '@') s->word_at = at;
        }
    }
    return s->word_at >= p ? s->word_at : NULL;
}

/* In `scheme://user:password@host`, at `user`. */
static const char *mask_url_login(scan *s, const char *scheme_end, const char *p) {
    const char *host_end = p;
    const char *at = NULL;
    const char *colon = NULL;
    const char *word_end = p;
    while (word_end < s->end && !is_space(*word_end) && !strchr("/\\?#\"'", *word_end)) word_end++;
    for (; host_end < word_end; host_end++) {
        if (*host_end == '@') at = host_end;
        if (*host_end == ':' && !colon) colon = host_end;
    }
    if (!at && colon && colon + 1 < host_end && !is_digit(colon[1])) {
        at = last_at(s, colon); /* not a port, so it is a password with a slash in it */
    }
    bool http = (scheme_end - s->begin >= 4 && starts_with(scheme_end - 4, scheme_end, "http")) ||
                (scheme_end - s->begin >= 5 && starts_with(scheme_end - 5, scheme_end, "https"));
    if (!at && colon && colon + 1 < host_end && !is_digit(colon[1]) && (http || !s->state)) {
        hide(s->out, colon + 1, host_end); /* what follows the password was cut off */
        return host_end;
    }
    if (!at) return p;
    if (colon > at) colon = NULL;
    const char *user_end = colon ? colon : at;
    /* Tokens are often passed as a user name. */
    bool git = user_end - p == 3 && starts_with(p, user_end, "git");
    if (user_end - p >= 20 || (http && !colon && !git)) hide(s->out, p, user_end);
    if (colon) hide(s->out, colon + 1, at);
    return at;
}

/* ---- Assignments ---- */

/* `=`, also as it is written in a URL inside another URL. Returns its length or 0. */
static size_t equals_sign(const char *p, const char *end) {
    const char *at = p;
    if (p < end && *p == '=') return 1;
    if (p == end || *p != '%') return 0;
    at++;
    while (starts_with(at, end, "25")) at += 2;
    return starts_with(at, end, "3D") || starts_with(at, end, "3d") ? (size_t)(at + 2 - p) : 0;
}

/* The end of a value in a query. */
static const char *end_of_parameter(const scan *s, const char *p, bool encoded) {
    while (p < s->end && !is_space(*p) && !strchr("&#\"'", *p)) {
        if (encoded && *p == '%') {
            const char *at = p + 1;
            while (starts_with(at, s->end, "25")) at += 2;
            if (starts_with(at, s->end, "26") || starts_with(at, s->end, "23")) break;
        }
        p++;
    }
    return p;
}

/*
 * Is `p` the name of a parameter in a query? In `%3Ftoken%3Dx` the name seems to start with
 * the code of the question mark, which this skips.
 */
static bool is_parameter(const scan *s, const char **p, const char *end) {
    if (*p == s->begin) return false;
    char before = (*p)[-1];
    if (before == '?' || before == '&') return true;
    if (before != '%') return false;
    const char *at = *p;
    while (starts_with(at, end, "25")) at += 2;
    if (end - at < 3 || !(starts_with(at, end, "3F") || starts_with(at, end, "3f") ||
                          starts_with(at, end, "26"))) {
        return false;
    }
    *p = at + 2;
    return true;
}

/* The first word of a value, or as much of it as is needed to judge it. */
static const char *end_of_sample(const scan *s, const char *p, const char *stops) {
    const char *begin = p;
    while (p < s->end && p - begin < 128 && !is_space(*p) && !is_quote(*p) &&
           !strchr(stops, *p)) {
        p++;
    }
    return p;
}

/* SQL: `PASSWORD 'x'`, `IDENTIFIED BY 'x'`. `p` is the name, `q` the quote. */
static const char *mask_quoted_value(scan *s, const char *p, const char *name_end, const char *q) {
    bool by = s->identified && rt_same_word(p, name_end, "by");
    if (!by && (*p == '-' || rt_name_secrecy(p, name_end) == RT_HARMLESS)) return NULL;
    if (!memchr(q + 1, *q, (size_t)(s->end - q - 1))) return NULL;
    const char *end = end_of_word(s, q, ";,)");
    hide(s->out, q, end);
    return end;
}

#define NEAR 256

static bool is_between(char c) {
    return is_space(c) || is_quote(c) || c == '\\' || c == ',' || c == ';' || c == ':' || c == '=';
}

static bool names_a_secret(const char *key, const char *key_end, const char *name,
                           const char *name_end) {
    return (rt_is_name_of(key, key_end, "name") || rt_is_name_of(key, key_end, "key")) &&
           rt_name_secrecy(name, name_end) != RT_HARMLESS;
}

/*
 * `"name": "DB_PASSWORD", "value": "x"` and `Key=Password,Value=x`: `p` is at `value`. The
 * name can also come behind the value.
 */
static bool is_value_of_secret(const scan *s, const char *p, const char *name_end) {
    const char *ends[4]; /* name_end, name, key_end, key */
    const char *at = p;
    const char *limit = p - s->begin > NEAR ? p - NEAR : s->begin;
    if (!rt_is_name_of(p, name_end, "value")) return false;
    for (int i = 0; i < 4; i += 2) {
        while (at > limit && is_between(at[-1])) at--;
        ends[i] = at;
        while (at > limit && is_name_char(at[-1])) at--;
        ends[i + 1] = at;
    }
    if (ends[3] < ends[2] && names_a_secret(ends[3], ends[2], ends[1], ends[0])) return true;

    limit = s->end - name_end > 2 * NEAR ? name_end + 2 * NEAR : s->end;
    at = name_end;
    while (at < limit && is_between(*at)) at++;
    while (at < limit && !is_space(*at) && !is_quote(*at) && *at != ',') at++;
    while (at < limit && is_between(*at)) at++;
    for (int i = 0; i < 4; i += 2) {
        ends[i] = at;
        while (at < limit && is_name_char(*at)) at++;
        ends[i + 1] = at;
        while (at < limit && is_between(*at)) at++;
    }
    return ends[0] < ends[1] && names_a_secret(ends[0], ends[1], ends[2], ends[3]);
}

/*
 * `name=value`, `name: value` and `"name": "value"`. Returns the end of the value if
 * it was hidden, otherwise NULL.
 */
static const char *mask_assignment(scan *s, const char *p, const char *name_end) {
    const char *name = p;
    const char *q = name_end;
    bool query = is_parameter(s, &name, name_end);
    bool quoted_name = false;
    size_t sign = equals_sign(q, s->end);
    bool encoded = sign > 1;
    if (p > s->begin && !sign) { /* user[password]=x, $x['password'] = "x" */
        const char *at = q;
        if (at < s->end && is_quote(*at) && at[0] == p[-1]) at++;
        if (at < s->end && *at == ']') {
            q = at + 1;
            if (s->depth && at > name_end) s->depth--;
            sign = equals_sign(q, s->end);
        } else if (starts_with(at, s->end, "%5D") || starts_with(at, s->end, "%5d")) {
            sign = equals_sign(at + 3, s->end);
            if (sign) q = at + 3;
            encoded = sign > 1;
        }
    }
    bool index = q > name_end;
    if (!index) {
        if (s->end - q > 1 && *q == '\\' && is_quote(q[1])) q++;
        if (q < s->end && is_quote(*q) && starts_quoted(s, p)) {
            quoted_name = true;
            q++;
        } else {
            q = name_end;
        }
    }
    const char *gap = q;
    while (q < s->end && (*q == ' ' || *q == '\t')) q++;
    if (!index && q > name_end && q < s->end && is_quote(*q) && *q != open_quote(s)) {
        return mask_quoted_value(s, p, name_end, q);
    }
    if (!sign) sign = q < s->end && (*q == '=' || *q == ':') ? 1 : 0;
    if (!sign) return NULL;
    bool colon = *q == ':';
    if (colon && (starts_with(q, s->end, "::") || starts_with(q, s->end, "://"))) return NULL;
    q += sign;
    if (q < s->end && *q == '=') { /* := and == */
        colon = false;
        q++;
    } else if (!colon && q < s->end && *q == '>') { /* => */
        q++;
    }
    const char *value = q;
    while (value < s->end && (*value == ' ' || *value == '\t')) value++;
    bool space = value > q;
    rt_secrecy secrecy = rt_name_secrecy(name, name_end);
    if (!quoted_name && (p == s->begin || is_space(p[-1])) && rt_same_word(p, name_end, "key")) {
        return NULL; /* judge_word knows more */
    }
    if (secrecy == RT_HARMLESS) {
        if (!is_value_of_secret(s, p, name_end)) return NULL;
        secrecy = RT_SECRET;
        colon = false;
    }
    /* Uid=me;Pwd=/x */
    if (secrecy == RT_SECRET_IF_NO_PATH && p > s->begin && p[-1] == ';') secrecy = RT_SECRET;
    /* `PASSWORD= command` sets it to nothing. */
    if (!colon && space && gap + sign == q) value = q;
    if (value == s->end || (value == q && is_space(*value))) return value;

    /* Judge by the start of the value: it may turn out not to be skipped. */
    bool alone = !s->had_space && !s->script;
    const char *end = end_of_sample(s, value, quoted_name ? ",}]" : "");
    if (colon && !quoted_name && !index) {
        bool last = end == s->end || (starts_quoted(s, p) && *end == p[-1]);
        if (!rt_is_secret_header(p, name_end, value, end, last && (alone || starts_quoted(s, p)),
                                 s->message)) {
            return NULL;
        }
    } else if (end > value && !rt_is_secret_value(secrecy, value, end)) {
        return NULL;
    }

    if (quoted_name) {
        if (s->depth) s->depth--; /* we are past the quote that closes the name */
        end = end_of_word(s, value, ",}]");
    } else if (query || encoded) {
        end = encoded ? end_of_parameter(s, value, true) : end_of_word(s, value, "&#");
    } else if (starts_quoted(s, p) || alone) {
        end = end_of_quoted(s, value, "");
    } else if (colon && space) {
        end = end_of_quoted(s, value, "\n");
    } else {
        end = end_of_word(s, value, s->script ? ";&|)" : "");
    }
    hide(s->out, value, end);
    return end;
}

/* In a path or a message: only `?token=x` and names that leave no doubt. */
static const char *mask_plain_assignment(scan *s, const char *p, const char *name_end) {
    const char *name = p;
    bool query = is_parameter(s, &name, name_end);
    size_t sign = equals_sign(name_end, s->end);
    const char *value = name_end + sign;
    if (!sign) return NULL;
    if (query ? rt_name_secrecy(name, name_end) == RT_HARMLESS
              : !rt_announces_secret(name, name_end, false, false)) {
        return NULL;
    }
    const char *end = value;
    if (sign > 1) end = end_of_parameter(s, value, true);
    else while (end < s->end && !is_space(*end) && !strchr("&#/\\", *end)) end++;
    if (end == value) return NULL;
    hide(s->out, value, end);
    return end;
}

/* machine example.org login me password x */
static const char *mask_netrc(scan *s, const char *p, const char *name_end) {
    if (name_end - p > 1 && p > s->begin && p[-1] == '\\' && *p == 'n') p++; /* for printf */
    if (rt_same_word(p, name_end, "machine")) s->netrc = true;
    if (!s->netrc || !rt_same_word(p, name_end, "password")) return NULL;
    const char *value = name_end;
    while (value < s->end && is_space(*value)) value++;
    const char *end = value;
    while (end < s->end && !is_space(*end) && !is_quote(*end)) end++;
    if (value == name_end || end == value) return NULL;
    hide(s->out, value, end);
    return end;
}

/* Returns what is behind `-----BEGIN ... PRIVATE KEY-----`, or NULL. */
static const char *after_pem_header(const char *p, const char *end) {
    static const char begin[] = "-----BEGIN ", kind[] = "PRIVATE KEY";
    if (!starts_with(p, end, begin)) return NULL;
    p += strlen(begin);
    for (int i = 0; i < 32 && p < end && *p != '-'; i++, p++) {
        if (!starts_with(p, end, kind)) continue;
        p += strlen(kind);
        while (p < end && *p != '-' && *p != '\n' && i++ < 32) p++;
        while (p < end && *p == '-') p++;
        return p;
    }
    return NULL;
}

/* Finds what is a secret wherever it stands. */
static void go_through(scan *s) {
    const char *p = s->begin;
    while (p < s->end) {
        const char *next = NULL;
        if (is_space(*p) || (s->state && is_quote(*p))) {
            if (is_space(*p)) s->had_space = true;
            else track_quote(s, p);
            p++;
            continue;
        }
        bool first = p == s->begin;
        if (first || is_slash(p[-1]) || is_space(p[-1]) || is_quote(p[-1])) {
            const char *end = p;
            while (end < s->end && !is_space(*end) && !is_quote(*end) && !is_slash(*end)) end++;
            next = mask_bare_login(s, p, end);
        }
        bool boundary = first || !is_alnum(p[-1]);
        if (!next && boundary && *p == '-') {
            const char *key = after_pem_header(p, s->end);
            if (key) {
                hide(s->out, key, s->end);
                next = s->end;
            }
        }
        if (!next && boundary && is_alnum(*p)) {
            size_t prefix = 0;
            next = rt_end_of_token(p, s->end, &prefix);
            if (next) hide(s->out, p + prefix, next);
        }
        if (!next && is_name_char(*p) && (first || !is_name_char(p[-1]))) {
            const char *end = p;
            while (end < s->end && is_name_char(*end)) end++;
            next = s->state ? mask_assignment(s, p, end) : mask_plain_assignment(s, p, end);
            if (!next) next = mask_netrc(s, p, end);
            if (rt_same_word(p, end, "identified")) s->identified = true;
        }
        if (!next && *p == ':') {
            const char *user = after_scheme(s, p);
            if (user) next = mask_url_login(s, p, user);
        }
        p = next ? next : p + 1;
    }
}

/* ---- Arguments ---- */

/* `-v`, `--verbose` or a lone `-`: not the value of the option before it. */
static bool looks_like_option(const char *p, const char *end) {
    size_t n = (size_t)(end - p);
    if (n == 0 || p[0] != '-') return false;
    return n <= 2 || (p[1] == '-' && is_alnum(p[2]));
}

static void expect_value(rt_mask_state *state, rt_secrecy secrecy) {
    state->next = RT_NEXT_VALUE;
    state->secrecy = secrecy;
}

/* `name=value` */
static bool hide_after_equals(cuts *out, const char *p, const char *end) {
    const char *equals = memchr(p, '=', (size_t)(end - p));
    if (!equals || equals + 1 == end) return false;
    hide(out, equals + 1, end);
    return true;
}

/* `docker build --secret id=x,src=file` says where the secret is, not what it is. */
static bool describes_secret(const rt_tool *tool, const char *p, const char *end) {
    static const char *const keys[] = {"id=", "type=", "src=", "source=", "target=", "env="};
    if (!tool || !(tool->flags & RT_TOOL_BUILDS)) return false;
    for (size_t i = 0; i < COUNT(keys); i++) {
        if (starts_with(p, end, keys[i])) return true;
    }
    return false;
}

/* What the argument before this one said about it. Returns true if it is all hidden. */
static bool judge_by_previous(rt_mask_state *state, const char *p, const char *end, cuts *out) {
    static const char *const comparisons[] = {"=", "==", "!="};
    rt_next next = state->next;
    const char *password;
    state->next = RT_NEXT_PLAIN;
    if (next == RT_NEXT_PLAIN || p == end || looks_like_option(p, end)) return false;
    switch (next) {
    case RT_NEXT_LOGIN:
        password = password_of(state->tool, p, end);
        hide(out, password ? password : end, end);
        return password != NULL;
    case RT_NEXT_ASSIGNMENT:
        return hide_after_equals(out, p, end);
    case RT_NEXT_NAME:
        if (rt_name_secrecy(p, end) != RT_HARMLESS) expect_value(state, RT_SECRET);
        return false;
    case RT_NEXT_COMPARISON:
        if (is_one_of(p, end, comparisons, COUNT(comparisons))) expect_value(state, RT_SECRET);
        return false;
    case RT_NEXT_VALUE:
        if (!rt_is_secret_value(state->secrecy, p, end)) return false;
        if (describes_secret(state->tool, p, end)) return false;
        /* Authorization: Bearer <this> */
        if (is_scheme(p, end)) expect_value(state, RT_SECRET);
        hide(out, p, end);
        return true;
    default:
        return false;
    }
}

/* Long options, or short ones that mean the same to every tool. */
static bool judge_common_option(rt_mask_state *state, const char *p, const char *end, cuts *out) {
    static const char *const logins[] = {"-u", "-U", "--user", "--proxy-user", "--cert",
                                         "--proxy-cert"};
    static const char *const kept[] = {"-b", "--body", "--value", "--data", "--plaintext"};
    static const char *const messages[] = {"--message", "--title", "--body", "--notes"};
    static const char *const literal[] = {"--from-literal"};
    static const char *const names[] = {"--arg", "--argjson"};
    static const char *const commands[] = {"-exec", "-execdir", "-ok"};
    const char *equals = memchr(p, '=', (size_t)(end - p));
    const char *name_end = equals ? equals : end;
    if (is_one_of(p, name_end, logins, COUNT(logins))) {
        const char *password = equals ? password_of(state->tool, equals + 1, end) : NULL;
        if (!equals) state->next = RT_NEXT_LOGIN;
        hide(out, password ? password : end, end);
        return password != NULL;
    }
    if (is_one_of(p, name_end, literal, COUNT(literal))) {
        if (!equals) state->next = RT_NEXT_ASSIGNMENT;
        return equals && hide_after_equals(out, equals + 1, end);
    }
    if (rt_same_word(p, end, "-hmac")) expect_value(state, RT_SECRET);
    if (state->keeping && is_one_of(p, name_end, kept, COUNT(kept))) {
        if (equals) return hide_after_equals(out, p, end);
        expect_value(state, RT_SECRET);
    } else if (state->tool && state->tool->flags & RT_TOOL_HAS_MESSAGES) {
        bool is_message = is_one_of(p, end, messages, COUNT(messages)) ||
                          (end - p < 6 && p[1] != '-' && end[-1] == 'm'); /* -am */
        if (is_message) state->next = RT_NEXT_MESSAGE;
    }
    if (is_one_of(p, end, names, COUNT(names))) state->next = RT_NEXT_NAME; /* jq */
    if (is_one_of(p, end, commands, COUNT(commands))) { /* find */
        state->tool = NULL;
        state->named = false;
    }
    return false;
}

/* `c` is an option of the tool, and `rest` what is behind it in the same argument. */
static bool judge_letter(rt_mask_state *state, char c, const char *rest, const char *end,
                         cuts *out) {
    const rt_tool *tool = state->tool;
    if (strchr(tool->login, c)) {
        const char *password = password_of(tool, rest, end);
        if (rest == end) state->next = RT_NEXT_LOGIN;
        hide(out, password ? password : end, end);
        return password != NULL;
    }
    if (rest == end && strchr(tool->separate, c)) expect_value(state, RT_SECRET);
    if (rest == end || !strchr(tool->attached, c)) return false;
    hide(out, rest, end);
    return true;
}

static bool judge_short_option(rt_mask_state *state, const char *p, const char *end, cuts *out) {
    const rt_tool *tool = state->tool;
    size_t n = (size_t)(end - p);
    if (n < 2 || !is_alnum(p[1])) return false;
    if (state->logging_in && (p[1] == 'p' || (p[1] == 't' && rt_is_tool(tool, "uv")))) {
        if (n == 2) expect_value(state, RT_SECRET);
        hide(out, p + 2, end);
        return n > 2;
    }
    if (n > 2 && p[1] == 'b' && state->keeping) { /* gh secret set NAME -bvalue */
        hide(out, p + 2, end);
        return true;
    }
    if (n > 2 && (p[1] == 'u' || p[1] == 'U')) {
        const char *password = password_of(tool, p + 2, end);
        hide(out, password ? password : end, end);
        if (password) return true;
    }
    if (!tool) return false;
    if (rt_is_tool(tool, "htpasswd")) {
        if (memchr(p, 'n', n)) state->no_file = true;
        if (memchr(p, 'b', n)) state->batch = true;
        if (state->batch) state->secret_word = state->no_file ? 2 : 3;
        return false;
    }
    if (rt_is_tool(tool, "rar") && starts_with(p, end, "-hp")) { /* encrypts names, too */
        hide(out, p + 3, end);
        return n > 3;
    }
    if (rt_is_tool(tool, "sudo") && memchr(p, 'S', n)) state->reads_secret = true;
    if (!tool->others) return judge_letter(state, p[1], p + 2, end, out);
    /* curl -sSfLu user:password */
    for (const char *at = p + 1; at < end && is_alnum(*at); at++) {
        bool secret = strchr(tool->login, *at) || strchr(tool->separate, *at) ||
                      strchr(tool->attached, *at);
        if (secret) return judge_letter(state, *at, at + 1, end, out);
        if (strchr(tool->others, *at)) break;
    }
    return false;
}

static bool judge_option(rt_mask_state *state, const char *p, const char *end, cuts *out) {
    if (judge_common_option(state, p, end, out) || judge_short_option(state, p, end, out)) {
        return true;
    }
    if (rt_is_tool(state->tool, "pulumi")) { /* `--secret` says that the value is one */
        if (rt_same_word(p, end, "--plaintext")) state->secret_word = 0;
        if (rt_same_word(p, end, "--secret")) return false;
    }
    if (rt_same_word(p, end, "--with-token") || rt_is_secret_input(p, end)) {
        state->reads_secret = true;
    }
    if (rt_is_tool(state->tool, "aws") && rt_same_word(p, end, "--secret-id")) return false;
    if (end - p < 3) return false;
    for (const char *at = p; at < end; at++) {
        if (!is_name_char(*at)) return false;
    }
    rt_secrecy secrecy = rt_name_secrecy(p, end);
    if (secrecy != RT_HARMLESS) expect_value(state, secrecy);
    return false;
}

/* The word may be the name of the program or say what it does. */
static void learn_from_word(rt_mask_state *state, const char *p, const char *end) {
    static const char *const setting[] = {"set", "config", "configure", "put", "setx"};
    static const char *const keeping[] = {"secret", "secrets", "keyvault", "secretsmanager",
                                          "put-parameter", "put-secret-value"};
    static const char *const policies[] = {"find-identity", "verify-cert", "add-trusted-cert",
                                           "find-certificate"};
    const rt_tool *tool = rt_find_tool(p, end);
    bool first = !state->named;
    if (!memchr(p, '=', (size_t)(end - p)) && !(tool && tool->flags & RT_TOOL_STARTS_ANOTHER)) {
        state->named = true;
    }
    /* `x password find`: anywhere else such a word is only a word. */
    if (tool && tool->flags & (RT_TOOL_SEARCHES | RT_TOOL_WRITES | RT_TOOL_NAMES_KEYS) && !first) {
        tool = NULL;
    }
    if (tool) {
        state->tool = tool;
        if (tool->flags & RT_TOOL_KEEPS_SECRETS) state->keeping = true;
        if (tool->flags & RT_TOOL_READS_SECRET) state->reads_secret = true;
        state->secret_word = rt_words_until_secret(tool, NULL, NULL);
        if (state->secret_word) return;
    }
    if (rt_same_word(p, end, "bearer")) expect_value(state, RT_SECRET);
    unsigned count = rt_words_until_secret(state->tool, p, end);
    if (count) state->secret_word = count + 1; /* this word is not one of them */
    if (*p == '$') {
        const char *name = p + (end - p > 1 && p[1] == '{' ? 2 : 1);
        const char *name_end = end[-1] == '}' ? end - 1 : end;
        if (name < name_end && rt_name_secrecy(name, name_end) != RT_HARMLESS) {
            state->next = RT_NEXT_COMPARISON;
        }
        return;
    }
    bool only_word = (state->tool && state->tool->flags & RT_TOOL_SEARCHES) ||
                     (state->prose && !state->setting);
    if (state->next == RT_NEXT_PLAIN && !only_word &&
        rt_announces_secret(p, end, state->setting, state->prose)) {
        expect_value(state, RT_SECRET);
    }
    if (rt_same_word(p, end, "login")) state->logging_in = true;
    if (rt_same_word(p, end, "publish") &&
        (rt_is_tool(state->tool, "poetry") || rt_is_tool(state->tool, "uv"))) {
        state->logging_in = true;
    }
    if (rt_is_tool(state->tool, "security") && is_one_of(p, end, policies, COUNT(policies))) {
        state->tool = NULL; /* here -p is a policy */
    }
    if (is_one_of(p, end, setting, COUNT(setting))) state->setting = true;
    if (is_one_of(p, end, keeping, COUNT(keeping))) state->keeping = true;
}

static bool judge_word(rt_mask_state *state, const char *p, const char *end, bool spaces,
                       cuts *out) {
    if (!spaces) learn_from_word(state, p, end);
    else if (!state->named) state->tool = rt_find_tool(p, end); /* C:\Program Files\... */
    if (state->secret_word && --state->secret_word == 0) {
        state->secret_word = 1;
        state->next = RT_NEXT_PLAIN;
        hide(out, p, end);
        return true;
    }
    if (state->keeping && hide_after_equals(out, p, end)) return true;
    /* The value of a plain `KEY=` is hidden unless it is one of many variables. */
    const char *equals = memchr(p, '=', (size_t)(end - p));
    if (equals && rt_same_word(p, equals, "key") &&
        !(state->tool && state->tool->flags & RT_TOOL_NAMES_KEYS)) {
        return hide_after_equals(out, p, end);
    }
    return false;
}

/* Uses the place of the argument in the command. Returns true if all of it is dealt with. */
static bool judge_argument(rt_mask_state *state, const char *p, const char *end, bool spaces,
                           cuts *out) {
    if (judge_by_previous(state, p, end, out)) return true;
    if (p == end) return false;
    bool windows = *p == '/' && (rt_is_tool(state->tool, "xfreerdp") ||
                                 rt_is_tool(state->tool, "net") || rt_is_tool(state->tool, "net1"));
    if (windows) { /* options start with a slash */
        if (!starts_with(p, end, "/p:")) return false;
        hide(out, p + 3, end);
        return true;
    }
    if (*p == '-' ? judge_option(state, p, end, out) : judge_word(state, p, end, spaces, out)) {
        return true;
    }
    /* `Authorization:` as an argument of its own */
    if (end[-1] == ':' && !spaces && !state->prose) {
        const char *name = end - 1;
        while (name > p && is_name_char(name[-1])) name--;
        if (rt_name_secrecy(name, end - 1) != RT_HARMLESS) expect_value(state, RT_SECRET);
    }
    return false;
}

/* `-c`, `-lc`, `/c`: the next argument is a script. */
static bool introduces_script(const char *p, const char *end) {
    static const char *const known[] = {"/c", "/C", "-Command"};
    size_t n = (size_t)(end - p);
    if (is_one_of(p, end, known, COUNT(known))) return true;
    if (n < 2 || n > 5 || p[0] != '-' || p[n - 1] != 'c') return false;
    for (size_t i = 1; i < n; i++) {
        if (!is_alnum(p[i])) return false;
    }
    return true;
}

/* ---- Scripts ---- */

static void mask_text(rt_mask_state *state, const char *begin, const char *end, bool scanned,
                      int depth, cuts *out);

/* A text that is split into words. */
typedef struct words {
    const char *end;
    cuts *out;
    int depth;
    bool scanned; /* go_through has seen it as a whole */
    bool prose;
} words;

/* The word that `s` has just read. */
static void mask_word(const words *w, const rt_shell *s, rt_mask_state *state) {
    if (!s->pieces) {
        mask_text(state, s->from, s->to, w->scanned, w->depth + 1, w->out);
        return;
    }
    cuts found = {0};
    mask_text(state, s->word, s->word_end, false, w->depth + 1, &found);
    hide_in_script(&found, s, w->out);
    free(found.list);
}

/* What a command in a pipe gets from the one before it: `echo x | docker login`. */
typedef struct input {
    const char *from;
    const char *to;
} input;

#define MAX_INPUTS 4

typedef struct pipeline {
    input inputs[MAX_INPUTS];
    size_t count;
    bool reads_secret;
} pipeline;

static void add_input(pipeline *p, const char *from, const char *to) {
    if (p->count < MAX_INPUTS) {
        p->inputs[p->count].from = from;
        p->inputs[p->count++].to = to;
    } else { /* everything in between, too */
        p->inputs[MAX_INPUTS - 1].to = to;
    }
}

static void end_command(const words *w, rt_mask_state *state, pipeline *p, bool last) {
    if (state->reads_secret || state->logging_in || state->keeping) p->reads_secret = true;
    memset(state, 0, sizeof *state);
    state->prose = w->prose;
    if (!last) return;
    for (size_t i = 0; p->reads_secret && i < p->count; i++) {
        hide(w->out, p->inputs[i].from, p->inputs[i].to);
    }
    memset(p, 0, sizeof *p);
}

static const char *mask_script(void *context, const char *script, char stop);

/* Reads commands up to `stop` and returns where it is. */
static const char *mask_commands(words *w, const char *script, char stop) {
    rt_mask_state state = {0};
    pipeline line = {{{0}}, 0, false};
    const char *echo = NULL; /* the first argument of `echo` */
    const char *echo_end = NULL;
    rt_shell s;
    rt_token token;
    memset(&s, 0, sizeof s);
    s.p = script;
    s.end = w->end;
    s.stop = stop;
    s.inner = mask_script;
    s.context = w;
    state.prose = w->prose;
    do {
        token = rt_shell_next(&s);
        switch (token) {
        case RT_TOKEN_WORD: {
            const char *from = s.from, *to = s.to;
            bool writes = state.tool && state.tool->flags & RT_TOOL_WRITES;
            if (writes && !echo && *from != '-') echo = from;
            echo_end = to;
            mask_word(w, &s, &state);
            break;
        }
        case RT_TOKEN_INPUT:
            add_input(&line, s.from, s.to);
            /* fall through */
        case RT_TOKEN_FILE: {
            rt_mask_state alone = {0};
            mask_word(w, &s, &alone);
            break;
        }
        case RT_TOKEN_DOCUMENT:
            add_input(&line, s.from, s.to);
            /* fall through */
        case RT_TOKEN_COMMENT: {
            rt_mask_state alone = {0};
            alone.prose = true;
            mask_text(&alone, s.from, s.to, w->scanned, w->depth + 1, w->out);
            break;
        }
        default:
            if (echo) add_input(&line, echo, echo_end);
            echo = NULL;
            end_command(w, &state, &line, token != RT_TOKEN_PIPE);
            break;
        }
    } while (token != RT_TOKEN_END);
    if (s.failed) w->out->failed = true;
    rt_shell_free(&s);
    return s.p;
}

static const char *mask_script(void *context, const char *script, char stop) {
    words inner = *(const words *)context;
    if (++inner.depth >= MAX_DEPTH) return NULL;
    return mask_commands(&inner, script, stop);
}

/*
 * `["mysql", "-px"]` is a command, too. In an object every string is something of its own.
 */
static void mask_data(const words *w, const char *p) {
    rt_mask_state state = {0};
    rt_shell s;
    bool list = false;
    memset(&s, 0, sizeof s);
    s.end = w->end;
    while (p < w->end) {
        if (*p == '[' || *p == '{' || *p == ']' || *p == '}') {
            list = *p == '[';
            memset(&state, 0, sizeof state);
        }
        if (!is_quote(*p)) {
            p++;
            continue;
        }
        if (!list) {
            memset(&state, 0, sizeof state);
            state.prose = true;
        }
        p = rt_shell_string(&s, p + 1, *p);
        mask_word(w, &s, &state);
    }
    if (s.failed) w->out->failed = true;
    rt_shell_free(&s);
}

/* The start of `{...}` or `[...]`, also after `name=`, or NULL. */
static const char *find_data(const char *p, const char *end) {
    while (p < end && is_name_char(*p)) p++;
    if (p < end && *p == '=') p++;
    while (p < end && is_space(*p)) p++;
    while (end > p && is_space(end[-1])) end--;
    if (end - p < 2) return NULL;
    return (*p == '{' && end[-1] == '}') || (*p == '[' && end[-1] == ']') ? p : NULL;
}

/*
 * One argument, or one word of a script. `scanned` says that go_through has already seen it
 * as a part of something larger.
 */
static void mask_text(rt_mask_state *state, const char *begin, const char *end, bool scanned,
                      int depth, cuts *out) {
    rt_script script = state->script;
    bool message = state->next == RT_NEXT_MESSAGE;
    bool spaces = false;
    for (const char *p = begin; p < end && !spaces; p++) spaces = is_space(*p);
    if (script && !spaces && looks_like_option(begin, end)) script = RT_SCRIPT_NONE; /* -c -e */
    else state->script = RT_SCRIPT_NONE;
    if (introduces_script(begin, end)) {
        bool shell = state->tool && state->tool->flags & RT_TOOL_SHELL;
        state->script = shell ? RT_SCRIPT_SHELL : RT_SCRIPT_UNKNOWN;
    }
    bool runs_text = state->tool && state->tool->flags & RT_TOOL_RUNS_TEXT;
    if (runs_text && spaces && state->next == RT_NEXT_PLAIN) script = RT_SCRIPT_SHELL;
    bool done = script != RT_SCRIPT_SHELL && judge_argument(state, begin, end, spaces, out);
    /* Only an option that is an argument of its own says something about the next one. */
    if (spaces || begin == end) state->next = RT_NEXT_PLAIN;
    if (done) return;

    if (script != RT_SCRIPT_SHELL && !scanned) {
        scan s = {0};
        s.state = state;
        s.out = out;
        s.begin = s.word_end = begin;
        s.end = end;
        s.script = script != RT_SCRIPT_NONE;
        s.message = message;
        go_through(&s);
    }
    words w = {end, out, depth, script != RT_SCRIPT_SHELL, !script};
    const char *data = script == RT_SCRIPT_SHELL ? NULL : find_data(begin, end);
    if (!data && !spaces && !script) return;
    if (depth >= MAX_DEPTH) hide(out, begin, end);
    else if (data) mask_data(&w, data);
    if (depth < MAX_DEPTH && (!data || starts_with(data, end, "[ "))) {
        mask_commands(&w, begin, '\0'); /* also `[ "$TOKEN" = x ]` */
    }
}

/* ---- Interface ---- */

static void write_masked(cuts *c, const char *text, const char *end, rt_text *out) {
    tidy(c);
    const char *p = text;
    for (size_t i = 0; i < c->count && !c->failed; i++) {
        rt_text_add(out, p, (size_t)(c->list[i].from - p));
        rt_text_put(out, MASK);
        p = c->list[i].to;
    }
    if (c->failed) {
        rt_text_put(out, MASK);
        out->failed = true;
    } else {
        rt_text_add(out, p, (size_t)(end - p));
    }
    free(c->list);
}

void rt_mask_argument(rt_mask_state *state, const char *argument, rt_text *out) {
    cuts found = {0};
    const char *end = argument + strlen(argument);
    mask_text(state, argument, end, false, 0, &found);
    write_masked(&found, argument, end, out);
}

void rt_mask_string(const char *text, rt_text *out) {
    cuts found = {0};
    scan s = {0};
    s.out = &found;
    s.begin = s.word_end = text;
    s.end = text + strlen(text);
    go_through(&s);
    /* A command that was taken for the name of a program: "mysql -px". */
    if (strstr(text, " -")) {
        words w = {s.end, &found, 0, true, true};
        mask_commands(&w, text, '\0');
    }
    write_masked(&found, text, s.end, out);
}
