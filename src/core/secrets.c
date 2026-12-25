#include "secrets.h"

#include <stddef.h>
#include <string.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define MASK "***"

/* ---- Characters ---- */

static bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static bool is_quote(char c) {
    return c == '"' || c == '\'';
}

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

static bool is_upper(char c) {
    return c >= 'A' && c <= 'Z';
}

static bool is_alnum(char c) {
    return is_digit(c) || is_upper(c) || (c >= 'a' && c <= 'z');
}

static bool is_name_char(char c) {
    return is_alnum(c) || c == '_' || c == '-' || c == '.';
}

static char to_lower(char c) {
    return is_upper(c) ? (char)(c - 'A' + 'a') : c;
}

static bool one_of(const char *word, const char *const *list, size_t count) {
    for (size_t i = 0; i < count; i++) {
        if (strcmp(word, list[i]) == 0) return true;
    }
    return false;
}

static bool ends_with(const char *s, const char *end) {
    size_t n = strlen(s), m = strlen(end);
    return n >= m && strcmp(s + n - m, end) == 0;
}

/* ---- Names ---- */

#define MAX_NAME 128
#define MAX_WORDS 16

/* A name such as `--dbPassword` or `DB_PASSWORD` in lower case. */
typedef struct name {
    char joined[MAX_NAME + 1];           /* "dbpassword" */
    char split[MAX_NAME + MAX_WORDS + 1]; /* "db\0password\0" */
    const char *words[MAX_WORDS];
    size_t count;
} name;

static void split_name(const char *p, const char *end, name *out) {
    size_t joined = 0, split = 0;
    bool new_word = true;
    out->count = 0;
    if (end - p > MAX_NAME) p = end - MAX_NAME; /* the end of a name says what it is */
    for (const char *at = p; at < end; at++) {
        if (!is_alnum(*at)) {
            new_word = true;
            continue;
        }
        if (at > p && is_upper(*at) && !is_upper(at[-1]) && is_alnum(at[-1])) new_word = true;
        if (new_word && out->count < MAX_WORDS) {
            if (split) out->split[split++] = '\0';
            out->words[out->count++] = out->split + split;
        }
        new_word = false;
        out->split[split++] = to_lower(*at);
        out->joined[joined++] = to_lower(*at);
    }
    out->split[split] = '\0';
    out->joined[joined] = '\0';
}

/* Enough on their own, wherever they are in the name. */
static bool has_strong_word(const char *s) {
    static const char *const strong[] = {
        "password",  "passwd",     "passphrase", "passcode",      "secret",
        "token",     "credential", "apikey",     "accesskey",     "privatekey",
        "signingkey", "encryptionkey", "authorization", "bearer", "cookie",
        "mnemonic",
    };
    for (size_t i = 0; i < COUNT(strong); i++) {
        const char *found = strstr(s, strong[i]);
        if (!found) continue;
        /* tokenize, tokenizer */
        if (strcmp(strong[i], "token") == 0 && strncmp(found, "tokeniz", 7) == 0) continue;
        return true;
    }
    return false;
}

/* These mean a secret only at the end: `DB_PASS`, but not `--pass-with-no-tests`. */
static bool ends_in_weak_word(const name *n) {
    static const char *const weak[] = {"auth", "key", "pwd",   "jwt",       "pat", "otp",
                                       "sig",  "psk", "creds", "signature", "pw"};
    static const char *const harmless_keys[] = {"public", "sort", "primary", "foreign", "cache"};
    const char *last = n->words[n->count - 1];
    if (ends_with(last, "pass")) return !ends_with(last, "bypass") && !ends_with(last, "compass");
    if (!one_of(last, weak, COUNT(weak))) return false;
    return n->count == 1 || strcmp(last, "key") != 0 ||
           !one_of(n->words[n->count - 2], harmless_keys, COUNT(harmless_keys));
}

/* `--password-file x` names a file, `--no-password` takes no value. */
static bool is_about_a_secret(const name *n) {
    static const char *const first[] = {"no", "ask", "max", "min"};
    static const char *const last[] = {"file", "path", "dir",  "stdin", "url",
                                       "env",  "type", "name", "ttl",   "helper"};
    return one_of(n->words[0], first, COUNT(first)) ||
           one_of(n->words[n->count - 1], last, COUNT(last));
}

static bool names_a_secret(const char *p, const char *end) {
    name n;
    split_name(p, end, &n);
    if (n.count == 0 || is_about_a_secret(&n)) return false;
    /* PWD is the current directory, DB_PWD is not. */
    if (n.count == 1 && strcmp(n.words[0], "pwd") == 0 && *p != '-') return false;
    return has_strong_word(n.joined) || ends_in_weak_word(&n);
}

/*
 * `X-Api-Key: value`. Colons are common, so this is stricter than for `=`: names of
 * images and scripts, as in `token-service:latest` and `auth:login`, do not count.
 */
static bool names_a_secret_header(const char *p, const char *end, bool space_follows) {
    name n;
    if (!names_a_secret(p, end)) return false;
    split_name(p, end, &n);
    if (space_follows || has_strong_word(n.words[n.count - 1])) return true;
    return ends_in_weak_word(&n) && (n.count > 1 || strcmp(n.words[0], "pass") == 0);
}

/* ---- Tools whose short options are secrets ---- */

struct rt_tool {
    const char *name;
    const char *separate; /* options whose value is the next argument */
    const char *attached; /* options whose value follows without a space */
};

static const struct rt_tool tools[] = {
    {"mysql", "", "p"},      {"mysqldump", "", "p"}, {"mysqladmin", "", "p"},
    {"mysqlimport", "", "p"}, {"mariadb", "", "p"},  {"mariadb-dump", "", "p"},
    {"sshpass", "p", "p"},   {"curl", "b", "b"},     {"redis-cli", "a", ""},
    {"zip", "P", "P"},       {"unzip", "P", "P"},    {"7z", "", "p"},
    {"7za", "", "p"},        {"7zz", "", "p"},       {"mongo", "p", ""},
    {"mongosh", "p", ""},    {"mongodump", "p", ""}, {"sqlcmd", "P", "P"},
    {"ldapsearch", "w", "w"}, {"ldapmodify", "w", "w"},
};

static const struct rt_tool *find_tool(const char *p, const char *end) {
    for (const char *at = p; at < end; at++) {
        if (*at == '/' || *at == '\\') p = at + 1;
    }
    size_t n = (size_t)(end - p);
    if (n > 4 && strncmp(end - 4, ".exe", 4) == 0) n -= 4;
    for (size_t i = 0; i < COUNT(tools); i++) {
        if (strlen(tools[i].name) == n && strncmp(tools[i].name, p, n) == 0) return &tools[i];
    }
    return NULL;
}

/* ---- Tokens that are recognised by how they look ---- */

static const struct {
    const char *prefix;
    size_t rest; /* fewer characters than this after the prefix: something else */
} known_tokens[] = {
    {"ghp_", 16},      {"gho_", 16},      {"ghu_", 16},      {"ghs_", 16},
    {"ghr_", 16},      {"github_pat_", 16}, {"glpat-", 12},  {"gldt-", 12},
    {"glsa_", 20},     {"npm_", 30},      {"pypi-", 40},     {"sk-", 20},
    {"sk_live_", 12},  {"sk_test_", 12},  {"rk_live_", 12},  {"rk_test_", 12},
    {"whsec_", 16},    {"xoxa-", 10},     {"xoxb-", 10},     {"xoxe-", 10},
    {"xoxp-", 10},     {"xoxr-", 10},     {"xoxs-", 10},     {"xapp-", 10},
    {"AKIA", 16},      {"ASIA", 16},      {"AIza", 30},      {"ya29.", 20},
    {"eyJ", 30},       {"hf_", 20},       {"hvs.", 20},      {"dop_v1_", 20},
    {"shpat_", 20},    {"lin_api_", 20},  {"ntn_", 30},      {"SG.", 30},
    {"AGE-SECRET-KEY-", 20},
    {"hooks.slack.com/services/", 10},
    {"discord.com/api/webhooks/", 10},
};

/* Returns the end of the token that starts at `p`, or NULL. */
static const char *end_of_known_token(const char *p, const char *end, size_t *prefix) {
    for (size_t i = 0; i < COUNT(known_tokens); i++) {
        const char *start = known_tokens[i].prefix;
        if (*start != *p || strncmp(p, start, strlen(start)) != 0) continue;
        bool in_url = strchr(start, '/') != NULL;
        const char *at = p + strlen(start);
        while (at < end && (is_name_char(*at) || (in_url && *at == '/'))) at++;
        /* npm_config_... is a variable name */
        if (at < end && *at == '=') continue;
        if ((size_t)(at - p) - strlen(start) < known_tokens[i].rest) continue;
        *prefix = strlen(start);
        return at;
    }
    return NULL;
}

/* ---- Going through an argument ---- */

#define MAX_QUOTES 8

typedef struct scan {
    rt_mask_state *state;
    rt_text *out;
    const char *begin;
    const char *end;
    bool script;    /* a shell script: values end where the shell ends them */
    bool had_space; /* there was a space before this point */
    char quotes[MAX_QUOTES]; /* open quotes, innermost last */
    size_t depth;
} scan;

static char open_quote(const scan *s) {
    return s->depth ? s->quotes[s->depth - 1] : '\0';
}

static void copy(scan *s, const char *from, const char *to) {
    rt_text_add(s->out, from, (size_t)(to - from));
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

static bool is_scheme(const char *p, const char *end) {
    static const char *const schemes[] = {"bearer", "basic", "digest", "token"};
    for (size_t i = 0; i < COUNT(schemes); i++) {
        size_t n = 0;
        while (p + n < end && schemes[i][n] && to_lower(p[n]) == schemes[i][n]) n++;
        if (p + n == end && !schemes[i][n]) return true;
    }
    return false;
}

/* `-v`, `--verbose` or a lone `-`: not the value of the option before it. */
static bool looks_like_option(const char *p, const char *end) {
    size_t n = (size_t)(end - p);
    if (n == 0 || p[0] != '-') return false;
    return n <= 2 || (p[1] == '-' && is_alnum(p[2]));
}

/* `user:password`, but not `1000:1000`, a user and a group, and not a URL. */
static bool is_login(const char *p, const char *end) {
    const char *colon = memchr(p, ':', (size_t)(end - p));
    if (!colon || strncmp(colon, "://", 3) == 0) return false;
    for (const char *at = p; at < end; at++) {
        if (!is_digit(*at) && at != colon) return true;
    }
    return false;
}

static void mask_login(scan *s, const char *p) {
    copy(s, p, strchr(p, ':') + 1);
    rt_text_put(s->out, MASK);
}

/* Handles the value of the option before it. Returns the end of the value or NULL. */
static const char *mask_awaited(scan *s, const char *p, const char *end) {
    rt_mask_state *state = s->state;
    int next = state->next;
    state->next = RT_NEXT_PLAIN;
    if (next == RT_NEXT_PLAIN || looks_like_option(p, end)) return NULL;
    if (next == RT_NEXT_LOGIN) {
        if (!is_login(p, end)) return NULL;
        mask_login(s, p);
        return end;
    }
    rt_text_put(s->out, MASK);
    if (is_scheme(p, end)) state->next = RT_NEXT_SECRET; /* Authorization: Bearer <this> */
    return end;
}

/* What a word means for the words after it. */
static const char *mask_option(scan *s, const char *p, const char *end) {
    static const char *const logins[] = {"-u", "-U", "--user", "--proxy-user"};
    rt_mask_state *state = s->state;
    size_t n = (size_t)(end - p);
    if (*p != '-') {
        const struct rt_tool *tool = find_tool(p, end);
        if (tool) state->tool = tool;
        if (n == 5 && strncmp(p, "login", 5) == 0) state->logging_in = true;
        if (is_scheme(p, end) && to_lower(p[1]) == 'e') state->next = RT_NEXT_SECRET;
        return NULL;
    }
    for (size_t i = 0; i < COUNT(logins); i++) {
        size_t m = strlen(logins[i]);
        if (n < m || strncmp(p, logins[i], m) != 0) continue;
        if (n == m) {
            state->next = RT_NEXT_LOGIN;
            return NULL;
        }
        if ((m > 2 && p[m] != '=') || !is_login(p + m, end)) continue;
        mask_login(s, p);
        return end;
    }
    /* curl -sSu user:password */
    if (state->tool && strcmp(state->tool->name, "curl") == 0 && n < 8 && p[1] != '-' &&
        end[-1] == 'u') {
        state->next = RT_NEXT_LOGIN;
        return NULL;
    }
    if (n >= 2 && is_alnum(p[1])) {
        const struct rt_tool *tool = state->tool;
        if (n == 2 && ((tool && strchr(tool->separate, p[1])) ||
                       (state->logging_in && p[1] == 'p'))) {
            state->next = RT_NEXT_SECRET;
            return NULL;
        }
        if (n > 2 && tool && strchr(tool->attached, p[1])) {
            copy(s, p, p + 2);
            rt_text_put(s->out, MASK);
            return end;
        }
    }
    for (const char *at = p; at < end; at++) {
        if (!is_name_char(*at)) return NULL;
    }
    if (n > 2 && names_a_secret(p, end)) state->next = RT_NEXT_SECRET;
    return NULL;
}

/* `user:password@host` without a scheme. Versions of packages look alike. */
static const char *mask_bare_login(scan *s, const char *p, const char *end) {
    static const char *const harmless[] = {"npm:", "git:", "github:", "file:", "workspace:"};
    const char *at = memchr(p, '@', (size_t)(end - p));
    const char *colon = at ? memchr(p, ':', (size_t)(at - p)) : NULL;
    if (!colon || colon == p || at == colon + 1 || at + 1 == end) return NULL;
    if (memchr(p, '/', (size_t)(at - p))) return NULL;
    if (strncmp(at, "@sha", 4) == 0) return NULL; /* image:tag@sha256:... */
    for (size_t i = 0; i < COUNT(harmless); i++) {
        if (strncmp(p, harmless[i], strlen(harmless[i])) == 0) return NULL;
    }
    copy(s, p, colon + 1);
    rt_text_put(s->out, MASK);
    return at;
}

/* Called at the first character of each word. Returns where to go on, or NULL. */
static const char *at_word(scan *s, const char *p) {
    const char *end = p;
    if (s->state->next != RT_NEXT_PLAIN) {
        end = p == s->begin          ? s->end
              : starts_quoted(s, p) ? end_of_quoted(s, p, "")
                                    : end_of_word(s, p, s->script ? ";&|)" : "");
        const char *done = mask_awaited(s, p, end);
        if (done) return done;
    }
    end = p;
    while (end < s->end && !is_space(*end) && !is_quote(*end)) end++;
    const char *done = mask_option(s, p, end);
    return done ? done : mask_bare_login(s, p, end);
}

/* After `://`: hides what stands before the `@`. */
static const char *mask_url_login(scan *s, const char *p) {
    const char *end = end_of_word(s, p, "");
    const char *host_end = p;
    const char *at = NULL;
    while (host_end < end && !strchr("/?#\"'", *host_end)) {
        if (*host_end == '@') at = host_end;
        host_end++;
    }
    const char *colon = memchr(p, ':', (size_t)((at ? at : host_end) - p));
    if (!at && colon && colon + 1 < host_end && !is_digit(colon[1])) {
        /* Not a port, so it is a password with a slash in it. */
        for (const char *q = host_end; q < end; q++) {
            if (*q == '@') at = q;
        }
    }
    if (!at) return p;
    const char *user_end = colon ? colon : at;
    /* Tokens are often passed as a user name. */
    bool git = user_end - p == 3 && strncmp(p, "git", 3) == 0;
    bool http = p - s->begin >= 7 && (strncmp(p - 7, "http", 4) == 0 || strncmp(p - 7, "ttps", 4) == 0);
    if (user_end - p >= 20 || (http && !colon && !git)) rt_text_put(s->out, MASK);
    else copy(s, p, user_end);
    if (colon) rt_text_put(s->out, ":" MASK);
    return at;
}

/*
 * `name=value`, `name: value` and `"name": "value"`. Returns the end of the value if
 * it was hidden, otherwise NULL.
 */
static const char *mask_assignment(scan *s, const char *p, const char *name_end) {
    const char *q = name_end;
    bool quoted_name = false;
    if (s->end - q > 1 && *q == '\\' && is_quote(q[1])) q++;
    if (q < s->end && is_quote(*q) && starts_quoted(s, p)) {
        quoted_name = true;
        q++;
    } else {
        q = name_end;
    }
    while (q < s->end && (*q == ' ' || *q == '\t')) q++;
    if (q == s->end || (*q != '=' && *q != ':')) return NULL;
    bool colon = *q == ':';
    if (colon && s->end - q > 1 && (q[1] == ':' || (q[1] == '/' && s->end - q > 2 && q[2] == '/'))) {
        return NULL; /* Token::new, token://host */
    }
    q++;
    if (q < s->end && *q == '=') { /* := and == */
        colon = false;
        q++;
    }
    const char *value = q;
    while (value < s->end && (*value == ' ' || *value == '\t')) value++;
    bool space = value > q;
    if (colon && !quoted_name) {
        if (!names_a_secret_header(p, name_end, space || value == s->end)) return NULL;
    } else if (!names_a_secret(p, name_end)) {
        return NULL;
    }
    /* `PASSWORD= command` sets it to nothing. */
    if (!colon && space && name_end + 1 == q) value = q;
    if (value == s->end || (value == q && is_space(*value))) {
        copy(s, p, value);
        if (colon && value == s->end) s->state->next = RT_NEXT_SECRET;
        return value;
    }

    const char *end;
    if (quoted_name) {
        s->depth--; /* we are past the quote that closes the name */
        end = end_of_word(s, value, ",}]");
    } else if (p > s->begin && (p[-1] == '?' || p[-1] == '&')) {
        end = end_of_word(s, value, "&#");
    } else if (starts_quoted(s, p)) {
        end = end_of_quoted(s, value, "");
    } else if (!s->script && !s->had_space) {
        end = end_of_quoted(s, value, "");
    } else if (colon && space) {
        end = end_of_quoted(s, value, "\n");
    } else {
        end = end_of_word(s, value, s->script ? ";&|)" : "");
    }
    copy(s, p, value);
    rt_text_put(s->out, MASK);
    return end;
}

/* `-c`, `-lc`, `/c`: the next argument is a script. */
static bool introduces_script(const char *argument) {
    size_t n = strlen(argument);
    if (strcmp(argument, "/c") == 0 || strcmp(argument, "/C") == 0) return true;
    if (strcmp(argument, "-Command") == 0) return true;
    if (n < 2 || n > 5 || argument[0] != '-' || argument[n - 1] != 'c') return false;
    for (size_t i = 1; i < n; i++) {
        if (!is_alnum(argument[i])) return false;
    }
    return true;
}

void rt_mask_argument(rt_mask_state *state, const char *argument, rt_text *out) {
    static const char pem[] = "-----BEGIN ";
    scan s = {state, out, argument, argument + strlen(argument), state->next_is_script, false, {0}, 0};
    const char *p = argument;
    bool word_start = true;
    state->next_is_script = introduces_script(argument);
    while (p < s.end) {
        const char *next = NULL;
        if (is_space(*p) || is_quote(*p)) {
            if (is_quote(*p)) track_quote(&s, p);
            else s.had_space = true;
            rt_text_putc(out, *p++);
            word_start = true;
            continue;
        }
        if (word_start) {
            word_start = false;
            next = at_word(&s, p);
        }
        bool boundary = p == argument || !is_alnum(p[-1]);
        if (!next && boundary && strncmp(p, pem, strlen(pem)) == 0 && strstr(p, "PRIVATE KEY")) {
            rt_text_put(out, "-----BEGIN PRIVATE KEY-----" MASK);
            next = s.end;
        }
        if (!next && boundary && is_alnum(*p)) {
            size_t prefix = 0;
            const char *end = end_of_known_token(p, s.end, &prefix);
            if (end) {
                copy(&s, p, p + prefix);
                rt_text_put(out, MASK);
                next = end;
            }
        }
        if (!next && is_name_char(*p) && (p == argument || !is_name_char(p[-1]))) {
            const char *end = p;
            while (end < s.end && is_name_char(*end)) end++;
            next = mask_assignment(&s, p, end);
        }
        if (!next && s.end - p > 3 && strncmp(p, "://", 3) == 0) {
            copy(&s, p, p + 3);
            next = mask_url_login(&s, p + 3);
        }
        if (next) p = next;
        else rt_text_putc(out, *p++);
    }
    /* Only an option that is an argument of its own says something about the next one. */
    if (s.had_space || s.begin == s.end) state->next = RT_NEXT_PLAIN;
    rt_text_put(out, "");
}
