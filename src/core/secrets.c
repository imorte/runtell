#include "secrets.h"

#include <stddef.h>
#include <string.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define MASK "***"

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

static bool starts_with(const char *p, const char *start) {
    return strncmp(p, start, strlen(start)) == 0;
}

static bool is_one_of(const char *p, const char *end, const char *const *list, size_t count) {
    for (size_t i = 0; i < count; i++) {
        if (strlen(list[i]) == (size_t)(end - p) && strncmp(p, list[i], (size_t)(end - p)) == 0) {
            return true;
        }
    }
    return false;
}

/* ---- Tools ---- */

struct rt_tool {
    const char *name;
    const char *separate; /* short options with a secret in the next argument */
    const char *attached; /* short options with the secret right behind them */
    const char *login;    /* short options with `user:password` in the next argument */
    enum {
        TAKES_GROUPS = 1, /* --user is `user:group` */
        TAKES_LOGIN = 2,  /* `<tool> login <secret>` */
        KEEPS_SECRETS = 4 /* `<tool> ... name=<secret>` */
    } flags;
};

static const struct rt_tool tools[] = {
    {"7z", "", "p", "", 0},
    {"7za", "", "p", "", 0},
    {"7zz", "", "p", "", 0},
    {"bcp", "P", "P", "", 0},
    {"buildah", "", "", "", TAKES_GROUPS},
    {"cargo", "", "", "", TAKES_LOGIN},
    {"chroot", "", "", "", TAKES_GROUPS},
    {"codecov", "t", "", "", 0},
    {"cqlsh", "p", "", "", 0},
    {"curl", "b", "b", "uUE", 0},
    {"docker", "", "", "", TAKES_GROUPS},
    {"docker-compose", "", "", "", TAKES_GROUPS},
    {"dotnet", "k", "", "", 0},
    {"http", "", "", "a", 0},
    {"https", "", "", "a", 0},
    {"ldapadd", "w", "w", "", 0},
    {"ldapmodify", "w", "w", "", 0},
    {"ldapsearch", "w", "w", "", 0},
    {"lftp", "", "", "u", 0},
    {"mariadb", "", "p", "", 0},
    {"mariadb-dump", "", "p", "", 0},
    {"mkpasswd", "", "", "", TAKES_LOGIN},
    {"mongo", "p", "", "", 0},
    {"mongodump", "p", "", "", 0},
    {"mongoexport", "p", "", "", 0},
    {"mongoimport", "p", "", "", 0},
    {"mongorestore", "p", "", "", 0},
    {"mongosh", "p", "", "", 0},
    {"mosquitto_pub", "P", "", "", 0},
    {"mosquitto_sub", "P", "", "", 0},
    {"mysql", "", "p", "", 0},
    {"mysqladmin", "", "p", "", 0},
    {"mysqldump", "", "p", "", 0},
    {"mysqlimport", "", "p", "", 0},
    {"mysqlsh", "", "p", "", 0},
    {"nerdctl", "", "", "", TAKES_GROUPS},
    {"openssl", "kK", "", "", 0},
    {"ovsx", "p", "", "", 0},
    {"podman", "", "", "", TAKES_GROUPS},
    {"psexec", "p", "", "", 0},
    {"rar", "", "p", "", 0},
    {"rdesktop", "p", "", "", 0},
    {"redis-cli", "a", "", "", 0},
    {"rpcclient", "", "", "U", 0},
    {"security", "pwPk", "", "", 0},
    {"setpriv", "", "", "", TAKES_GROUPS},
    {"smbclient", "", "", "U", 0},
    {"snmpget", "cAX", "", "", 0},
    {"snmpwalk", "cAX", "", "", 0},
    {"snyk", "", "", "", TAKES_LOGIN},
    {"sqlcmd", "P", "P", "", 0},
    {"ssh-keygen", "NP", "NP", "", 0},
    {"sshpass", "p", "p", "", 0},
    {"twine", "p", "", "", 0},
    {"unrar", "", "p", "", 0},
    {"unzip", "P", "P", "", 0},
    {"vault", "", "", "", TAKES_LOGIN | KEEPS_SECRETS},
    {"vercel", "t", "", "", 0},
    {"vsce", "p", "", "", 0},
    {"xh", "", "", "a", 0},
    {"zip", "P", "P", "", 0},
};

static const struct rt_tool *find_tool(const char *p, const char *end) {
    for (const char *at = p; at < end; at++) {
        if (is_slash(*at)) p = at + 1;
    }
    size_t n = (size_t)(end - p);
    if (n > 4 && strncmp(end - 4, ".exe", 4) == 0) n -= 4;
    for (size_t i = 0; i < COUNT(tools); i++) {
        if (strlen(tools[i].name) == n && strncmp(tools[i].name, p, n) == 0) return &tools[i];
    }
    return NULL;
}

static bool takes(const char *options, char option) {
    return option && strchr(options, option) != NULL;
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

/* Telegram: `bot123456:secret` in URLs, `123456789:secret` elsewhere. */
static const char *end_of_bot_token(const char *p, const char *end, size_t *prefix) {
    const char *at = p;
    bool named = starts_with(p, "bot");
    if (named) at += 3;
    const char *digits = at;
    while (at < end && is_digit(*at) && at - digits < 16) at++;
    if (at - digits < (named ? 3 : 6) || at == end || *at != ':') return NULL;
    const char *secret = ++at;
    while (at < end && (is_alnum(*at) || *at == '_' || *at == '-')) at++;
    /* Short ones are consumed too seldom to matter, and "1234567:80" is not a token. */
    if (at == secret || (!named && at - secret < 30)) return NULL;
    *prefix = (size_t)(secret - p);
    return at;
}

/* Returns the end of the token that starts at `p`, or NULL. */
static const char *end_of_known_token(const char *p, const char *end, size_t *prefix) {
    for (size_t i = 0; i < COUNT(known_tokens); i++) {
        const char *start = known_tokens[i].prefix;
        if (*start != *p || !starts_with(p, start)) continue;
        bool in_url = strchr(start, '/') != NULL;
        /* npm_config_... is a variable, npm's tokens have no more underscores. */
        bool only_alnum = strcmp(start, "npm_") == 0;
        const char *at = p + strlen(start);
        const char *secret = at;
        while (at < end && (only_alnum ? is_alnum(*at)
                                       : is_name_char(*at) || (in_url && *at == '/'))) {
            at++;
        }
        if ((size_t)(at - secret) < known_tokens[i].rest) continue;
        *prefix = strlen(start);
        return at;
    }
    if (*p == 'b' || is_digit(*p)) return end_of_bot_token(p, end, prefix);
    return NULL;
}

/* ---- Going through a text ---- */

#define MAX_QUOTES 8

typedef struct scan {
    rt_mask_state *state; /* NULL if this is not an argument */
    rt_text *out;
    const char *begin;
    const char *end;
    bool script;    /* a shell script: values end where the shell ends them */
    bool had_space; /* there was a space before this point */
    bool identified; /* SQL: IDENTIFIED BY '...' */
    char quotes[MAX_QUOTES]; /* open quotes, innermost last */
    size_t depth;

    /* The word that was last searched for an `@`, see last_at. */
    const char *word_end;
    const char *word_at;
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

/* ---- Logins ---- */

static bool is_scheme(const char *p, const char *end) {
    static const char *const schemes[] = {"bearer", "basic", "digest", "token"};
    for (size_t i = 0; i < COUNT(schemes); i++) {
        if (rt_same_word(p, end, schemes[i])) return true;
    }
    return false;
}

/* What stands between user and password: `:`, for some tools also `%` or `,`. */
static const char *login_separator(const scan *s, const char *p, const char *end) {
    const struct rt_tool *tool = s->state->tool;
    const char *colon = memchr(p, ':', (size_t)(end - p));
    if (colon || !tool) return colon;
    if (takes(tool->login, 'U')) return memchr(p, '%', (size_t)(end - p));
    return strcmp(tool->name, "lftp") == 0 ? memchr(p, ',', (size_t)(end - p)) : NULL;
}

/*
 * Returns where the password in `user:password` starts, or NULL if it is something else:
 * `1000:1000` is a user and a group, `http://...` a URL.
 */
static const char *password_of(const scan *s, const char *p, const char *end) {
    const char *separator = login_separator(s, p, end);
    if (!separator || separator + 1 == end || starts_with(separator, "://")) return NULL;
    if (s->state->tool && s->state->tool->flags & TAKES_GROUPS) return NULL;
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
    if (starts_with(at, "@sha")) return NULL; /* image:tag@sha256:... */
    for (size_t i = 0; i < COUNT(harmless); i++) {
        if (starts_with(p, harmless[i])) return NULL;
    }
    copy(s, p, colon + 1);
    rt_text_put(s->out, MASK);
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
    for (; host_end < s->end && !is_space(*host_end) && !strchr("/\\?#\"'", *host_end); host_end++) {
        if (*host_end == '@') at = host_end;
        if (*host_end == ':' && !colon) colon = host_end;
    }
    if (!at && colon && colon + 1 < host_end && !is_digit(colon[1])) {
        at = last_at(s, colon); /* not a port, so it is a password with a slash in it */
    }
    bool http = (scheme_end - s->begin >= 4 && starts_with(scheme_end - 4, "http")) ||
                (scheme_end - s->begin >= 5 && starts_with(scheme_end - 5, "https"));
    if (!at && colon && colon + 1 < host_end && !is_digit(colon[1]) && (http || !s->state)) {
        copy(s, p, colon + 1); /* not a port, so what follows the password was cut off */
        rt_text_put(s->out, MASK);
        return host_end;
    }
    if (!at) return p;
    if (colon > at) colon = NULL;
    const char *user_end = colon ? colon : at;
    /* Tokens are often passed as a user name. */
    bool git = user_end - p == 3 && starts_with(p, "git");
    if (user_end - p >= 20 || (http && !colon && !git)) rt_text_put(s->out, MASK);
    else copy(s, p, user_end);
    if (colon) rt_text_put(s->out, ":" MASK);
    return at;
}

/* ---- Options and words ---- */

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

/* `name=value` with the value hidden. Returns NULL if it is not of this kind. */
static const char *mask_after_equals(scan *s, const char *p, const char *end) {
    const char *equals = memchr(p, '=', (size_t)(end - p));
    if (!equals || equals + 1 == end) return NULL;
    copy(s, p, equals + 1);
    rt_text_put(s->out, MASK);
    return end;
}

/* Handles what earlier arguments said about this one. Returns its end or NULL. */
static const char *mask_awaited(scan *s, const char *p, const char *end) {
    rt_mask_state *state = s->state;
    rt_next next = state->next;
    const char *password;
    if (next == RT_NEXT_ARGUMENTS) {
        if (p == end || *p == '-') return NULL;
        rt_text_put(s->out, MASK);
        return end;
    }
    state->next = RT_NEXT_PLAIN;
    if (looks_like_option(p, end)) return NULL;
    switch (next) {
    case RT_NEXT_LOGIN:
        password = password_of(s, p, end);
        if (!password) return NULL;
        copy(s, p, password);
        break;
    case RT_NEXT_ASSIGNMENT:
        return mask_after_equals(s, p, end);
    case RT_NEXT_VALUE:
        if (!rt_is_secret_value(state->secrecy, p, end)) return NULL;
        /* Authorization: Bearer <this> */
        if (is_scheme(p, end)) expect_value(state, RT_SECRET);
        break;
    default:
        return NULL;
    }
    rt_text_put(s->out, MASK);
    return end;
}

/* Long options, or short ones that mean the same to every tool. */
static const char *mask_common_option(scan *s, const char *p, const char *end) {
    static const char *const logins[] = {"-u", "-U", "--user", "--proxy-user", "--cert",
                                         "--proxy-cert"};
    static const char *const kept[] = {"-b", "--body", "--value", "--data", "--plaintext"};
    static const char literal[] = "--from-literal";
    rt_mask_state *state = s->state;
    const char *equals = memchr(p, '=', (size_t)(end - p));
    const char *name_end = equals ? equals : end;
    if (is_one_of(p, name_end, logins, COUNT(logins))) {
        const char *password = equals ? password_of(s, equals + 1, end) : NULL;
        if (!equals) state->next = RT_NEXT_LOGIN;
        if (!password) return NULL;
        copy(s, p, password);
        rt_text_put(s->out, MASK);
        return end;
    }
    if (is_one_of(p, name_end, (const char *const[]){literal}, 1)) {
        if (!equals) state->next = RT_NEXT_ASSIGNMENT;
        if (!equals || equals + 1 == end) return NULL;
        copy(s, p, equals + 1);
        return mask_after_equals(s, equals + 1, end);
    }
    if (rt_same_word(p, end, "-hmac")) expect_value(state, RT_SECRET);
    if (state->keeping && is_one_of(p, name_end, kept, COUNT(kept))) {
        if (!equals) expect_value(state, RT_SECRET);
        else return mask_after_equals(s, p, end);
    }
    return NULL;
}

static const char *mask_short_option(scan *s, const char *p, const char *end) {
    rt_mask_state *state = s->state;
    const struct rt_tool *tool = state->tool;
    size_t n = (size_t)(end - p);
    if (n < 2 || !is_alnum(p[1])) return NULL;
    if (n == 2 && state->logging_in && p[1] == 'p') expect_value(state, RT_SECRET);
    if (n > 2 && p[1] == 'b' && state->keeping) { /* gh secret set NAME -bvalue */
        copy(s, p, p + 2);
        rt_text_put(s->out, MASK);
        return end;
    }
    if (n > 2 && (p[1] == 'u' || p[1] == 'U')) {
        const char *password = password_of(s, p + 2, end);
        if (password) {
            copy(s, p, password);
            rt_text_put(s->out, MASK);
            return end;
        }
    }
    if (!tool) return NULL;
    if (n == 2 && takes(tool->separate, p[1])) expect_value(state, RT_SECRET);
    /* curl -sSu user:password */
    if (n < 8 && takes(tool->login, end[-1])) state->next = RT_NEXT_LOGIN;
    if (n > 2 && takes(tool->attached, p[1])) {
        copy(s, p, p + 2);
        rt_text_put(s->out, MASK);
        state->next = RT_NEXT_PLAIN;
        return end;
    }
    return NULL;
}

/* A word that is not an option can still say what the next ones are. */
static void learn_from_word(scan *s, const char *p, const char *end) {
    static const char *const setting[] = {"set", "config", "configure", "put", "setx"};
    static const char *const keeping[] = {"secret", "secrets", "keyvault", "secretsmanager",
                                          "put-parameter", "put-secret-value"};
    static const char *const operators[] = {"&&", "||", "|", ";", "&"};
    rt_mask_state *state = s->state;
    if (s->script && is_one_of(p, end, operators, COUNT(operators))) {
        memset(state, 0, sizeof *state); /* another command */
        return;
    }
    bool whole = p == s->begin && end == s->end;
    bool prose = !whole && !s->script;
    const struct rt_tool *tool = find_tool(p, end);
    if (tool) {
        state->tool = tool;
        if (tool->flags & KEEPS_SECRETS) state->keeping = true;
    }
    if (rt_same_word(p, end, "bearer")) expect_value(state, RT_SECRET);
    if (state->tool && (rt_same_word(p, end, "login") || rt_same_word(p, end, "auth")) &&
        state->tool->flags & TAKES_LOGIN) {
        state->next = RT_NEXT_ARGUMENTS;
    }
    if (rt_same_word(p, end, "passwd") && state->tool && strcmp(state->tool->name, "openssl") == 0) {
        state->next = RT_NEXT_ARGUMENTS;
    }
    if (state->next == RT_NEXT_PLAIN && (whole || state->setting) &&
        rt_announces_secret(p, end, state->setting, prose)) {
        expect_value(state, RT_SECRET);
    }
    if (rt_same_word(p, end, "login")) state->logging_in = true;
    if (is_one_of(p, end, setting, COUNT(setting))) state->setting = true;
    if (is_one_of(p, end, keeping, COUNT(keeping))) state->keeping = true;
}

/* Called at the first character of each word of an argument. */
static const char *at_word(scan *s, const char *p) {
    const char *end = p;
    const char *done = NULL;
    if (s->state->next != RT_NEXT_PLAIN) {
        end = p == s->begin          ? s->end
              : starts_quoted(s, p) ? end_of_quoted(s, p, "")
                                    : end_of_word(s, p, s->script ? ";&|)" : "");
        done = mask_awaited(s, p, end);
        if (done) return done;
    }
    end = p;
    while (end < s->end && !is_space(*end) && !is_quote(*end)) end++;
    bool option = *p == '-';
    if (!option) {
        learn_from_word(s, p, end);
        done = mask_bare_login(s, p, end);
        if (done || !s->state->keeping) return done;
    }
    /* What follows in the same argument belongs to it, spaces or not. */
    if (p == s->begin && !s->script) end = s->end;
    if (!option) return mask_after_equals(s, p, end);
    done = mask_common_option(s, p, end);
    if (!done) done = mask_short_option(s, p, end);
    if (done || end - p < 3) return done;
    for (const char *at = p; at < end; at++) {
        if (!is_name_char(*at)) return NULL;
    }
    rt_secrecy secrecy = rt_name_secrecy(p, end);
    if (secrecy != RT_HARMLESS) expect_value(s->state, secrecy);
    return NULL;
}

/* ---- Assignments ---- */

/* The first word of a value, or as much of it as is needed to judge it. */
static const char *end_of_sample(const scan *s, const char *p, const char *stops) {
    const char *begin = p;
    while (p < s->end && p - begin < 512 && !is_space(*p) && !is_quote(*p) &&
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
    copy(s, p, q);
    rt_text_put(s->out, MASK);
    return end;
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
    if (q > name_end && q < s->end && is_quote(*q) && *q != open_quote(s)) {
        return mask_quoted_value(s, p, name_end, q);
    }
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
    rt_secrecy secrecy = rt_name_secrecy(p, name_end);
    if (secrecy == RT_HARMLESS) return NULL;
    /* `PASSWORD= command` sets it to nothing. */
    if (!colon && space && name_end + 1 == q) value = q;
    if (value == s->end || (value == q && is_space(*value))) {
        copy(s, p, value);
        if (colon && value == s->end) expect_value(s->state, RT_SECRET);
        return value;
    }

    /* Judge by the start of the value: it may turn out not to be skipped. */
    bool alone = !s->had_space && !s->script;
    const char *end = end_of_sample(s, value, quoted_name ? ",}]" : "");
    if (colon && !quoted_name) {
        bool last = end == s->end || (starts_quoted(s, p) && *end == p[-1]);
        if (!rt_is_secret_header(p, name_end, value, end, last && (alone || starts_quoted(s, p)))) {
            return NULL;
        }
    } else if (end > value && !rt_is_secret_value(secrecy, value, end)) {
        return NULL;
    }

    bool query = p > s->begin && (p[-1] == '?' || p[-1] == '&');
    if (quoted_name) {
        s->depth--; /* we are past the quote that closes the name */
        end = end_of_word(s, value, ",}]");
    } else if (query) {
        end = end_of_word(s, value, "&#");
    } else if (starts_quoted(s, p) || alone) {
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

/* In a path or a message: only `?token=x` and names that leave no doubt. */
static const char *mask_plain_assignment(scan *s, const char *p, const char *name_end) {
    const char *value = name_end + 1;
    bool query = p > s->begin && (p[-1] == '?' || p[-1] == '&');
    if (name_end >= s->end || *name_end != '=') return NULL;
    if (query ? rt_name_secrecy(p, name_end) == RT_HARMLESS
              : !rt_announces_secret(p, name_end, false, false)) {
        return NULL;
    }
    const char *end = value;
    while (end < s->end && !is_space(*end) && !strchr("&#/\\", *end)) end++;
    if (end == value) return NULL;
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

/* A private key in a file format that everybody uses. */
static bool is_pem_key(const char *p) {
    static const char begin[] = "-----BEGIN ";
    if (!starts_with(p, begin)) return false;
    p += strlen(begin);
    for (int i = 0; i < 32 && *p && *p != '-'; i++, p++) {
        if (starts_with(p, "PRIVATE KEY")) return true;
    }
    return false;
}

static void go_through(scan *s) {
    const char *p = s->begin;
    bool word_start = true;
    while (p < s->end) {
        const char *next = NULL;
        if (is_space(*p) || (s->state && is_quote(*p))) {
            if (is_space(*p)) s->had_space = true;
            else track_quote(s, p);
            rt_text_putc(s->out, *p++);
            word_start = true;
            continue;
        }
        if (word_start) {
            word_start = false;
            if (s->state) next = at_word(s, p);
        }
        if (!next && (p == s->begin || is_slash(p[-1]) || is_space(p[-1]))) {
            const char *end = p;
            while (end < s->end && !is_space(*end) && !is_quote(*end) && !is_slash(*end)) end++;
            next = mask_bare_login(s, p, end);
        }
        bool boundary = p == s->begin || !is_alnum(p[-1]);
        if (!next && boundary && is_pem_key(p)) {
            rt_text_put(s->out, "-----BEGIN PRIVATE KEY-----" MASK);
            next = s->end;
        }
        if (!next && boundary && is_alnum(*p)) {
            size_t prefix = 0;
            const char *end = end_of_known_token(p, s->end, &prefix);
            if (end) {
                copy(s, p, p + prefix);
                rt_text_put(s->out, MASK);
                next = end;
            }
        }
        if (!next && is_name_char(*p) && (p == s->begin || !is_name_char(p[-1]))) {
            const char *end = p;
            while (end < s->end && is_name_char(*end)) end++;
            next = s->state ? mask_assignment(s, p, end) : mask_plain_assignment(s, p, end);
            if (rt_same_word(p, end, "identified")) s->identified = true;
        }
        if (!next && *p == ':') {
            const char *user = after_scheme(s, p);
            if (user) {
                copy(s, p, user);
                next = mask_url_login(s, p, user);
            }
        }
        if (next) p = next;
        else rt_text_putc(s->out, *p++);
    }
    rt_text_put(s->out, "");
}

void rt_mask_argument(rt_mask_state *state, const char *argument, rt_text *out) {
    scan s = {0};
    s.state = state;
    s.out = out;
    s.begin = s.word_end = argument;
    s.end = argument + strlen(argument);
    s.script = state->next_is_script;
    state->next_is_script = introduces_script(argument);
    go_through(&s);
    /* Only an option that is an argument of its own says something about the next one. */
    if (s.had_space || s.begin == s.end) state->next = RT_NEXT_PLAIN;
}

void rt_mask_string(const char *text, rt_text *out) {
    scan s = {0};
    s.out = out;
    s.begin = s.word_end = text;
    s.end = text + strlen(text);
    go_through(&s);
}
