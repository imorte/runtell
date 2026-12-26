#include "secret_names.h"

#include <string.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define MAX_NAME 128
#define MAX_WORDS 16

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

static bool is_upper(char c) {
    return c >= 'A' && c <= 'Z';
}

static bool is_alnum(char c) {
    return is_digit(c) || is_upper(c) || (c >= 'a' && c <= 'z');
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

bool rt_same_word(const char *s, const char *end, const char *word) {
    while (s < end && *word && to_lower(*s) == *word) {
        s++;
        word++;
    }
    return s == end && !*word;
}

/* ---- Splitting a name into words ---- */

/* `--dbPassword` or `DB_PASSWORD` in lower case. */
typedef struct words {
    char joined[MAX_NAME + 1];            /* "dbpassword" */
    char split[MAX_NAME + MAX_WORDS + 1]; /* "db\0password\0" */
    const char *list[MAX_WORDS];
    size_t count;
    const char *last;
} words;

static void split_name(const char *p, const char *end, words *out) {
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
            out->list[out->count++] = out->split + split;
        }
        new_word = false;
        out->split[split++] = to_lower(*at);
        out->joined[joined++] = to_lower(*at);
    }
    out->split[split] = '\0';
    out->joined[joined] = '\0';
    out->last = out->count ? out->list[out->count - 1] : "";
}

/* ---- Words that mean a secret ---- */

/* Enough on their own, wherever they are in the name. */
static bool has_strong_word(const char *s) {
    static const char *const strong[] = {
        "password",   "passwd",        "passphrase",    "passcode", "secret", "token",
        "credential", "apikey",        "accesskey",     "privatekey", "secretkey", "signingkey",
        "encryptionkey", "authorization", "bearer", "cookie", "mnemonic", "authkey", "masterkey",
        "sharedkey", "sessionkey", "connectionstring",
    };
    if (strlen(s) < strlen("token")) return false; /* the shortest one */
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
static bool ends_in_weak_word(const words *w) {
    static const char *const weak[] = {"auth", "key", "pwd",   "jwt",       "pat", "otp",
                                       "sig",  "psk", "creds", "signature", "pw"};
    static const char *const harmless_keys[] = {"public", "sort",       "primary", "foreign",
                                                "cache",  "partition",  "range",   "shard",
                                                "unique", "clustering", "routing", "group",
                                                "parameter"};
    if (ends_with(w->last, "pass")) {
        return !ends_with(w->last, "bypass") && !ends_with(w->last, "compass");
    }
    if (!one_of(w->last, weak, COUNT(weak))) return false;
    return w->count == 1 || strcmp(w->last, "key") != 0 ||
           !one_of(w->list[w->count - 2], harmless_keys, COUNT(harmless_keys));
}

/* `--password-file x` names a file, `--no-password` takes no value. */
static bool is_about_a_secret(const words *w) {
    static const char *const first[] = {"no", "ask"};
    static const char *const last[] = {"file", "path", "dir",  "stdin",  "url",   "env",   "type",
                                       "name", "ttl",  "helper", "count", "limit", "length", "fd"};
    return one_of(w->list[0], first, COUNT(first)) || one_of(w->last, last, COUNT(last));
}

static bool is_secret_name(const words *w) {
    if (w->count == 0 || is_about_a_secret(w)) return false;
    return has_strong_word(w->joined) || ends_in_weak_word(w);
}

/* `password` needs no more explanation; `token` and `secret` have other meanings. */
static bool is_password(const words *w) {
    return ends_with(w->last, "password") || ends_with(w->last, "passphrase") ||
           ends_with(w->last, "passwd") || (ends_in_weak_word(w) && ends_with(w->last, "pass"));
}

/* ---- Interface ---- */

rt_secrecy rt_name_secrecy(const char *p, const char *end) {
    words w;
    split_name(p, end, &w);
    if (!is_secret_name(&w)) return RT_HARMLESS;
    /* PWD is the current directory, but not in `Uid=me;Pwd=x`. */
    if (w.count == 1 && strcmp(w.last, "pwd") == 0 && *p != '-') {
        return strncmp(p, "Pwd", 3) == 0 ? RT_SECRET : RT_SECRET_IF_NO_PATH;
    }
    if (w.count == 1 && strcmp(w.last, "key") == 0 && *p == '-') return RT_SECRET_IF_RANDOM;
    if (strcmp(w.last, "tokens") == 0) return RT_SECRET_IF_NO_NUMBER;
    return RT_SECRET;
}

bool rt_looks_random(const char *s, const char *end, size_t shortest) {
    bool digit = false, letter = false, upper = false, slash = false;
    if ((size_t)(end - s) < shortest || *s == '/' || *s == '~') return false;
    for (; s < end; s++) {
        if (is_digit(*s)) digit = true;
        else if (is_upper(*s)) letter = upper = true;
        else if (is_alnum(*s)) letter = true;
        else if (*s == '/') slash = true;
        else if (!strchr("+=_-", *s)) return false;
    }
    return digit && letter && (upper || !slash);
}

/* `100`, `10k`, `1.5M`, `10_000` */
static bool is_amount(const char *s, const char *end) {
    if (s == end || !is_digit(*s)) return false;
    while (s < end && (is_digit(*s) || *s == '.' || *s == ',' || *s == '_')) s++;
    if (s < end && strchr("kKmMbB", *s)) s++;
    return s == end;
}

static bool is_path(const char *s, const char *end) {
    if (s == end || strchr("/\\~$`", *s)) return true;
    if (*s == '.') return end - s == 1 || s[1] == '/' || s[1] == '.' || s[1] == '\\';
    if (*s == '%') return end[-1] == '%';
    return end - s > 1 && s[1] == ':' && is_alnum(*s);
}

bool rt_is_secret_value(rt_secrecy secrecy, const char *value, const char *end) {
    switch (secrecy) {
    case RT_HARMLESS:
        return false;
    case RT_SECRET:
        return true;
    case RT_SECRET_IF_RANDOM:
        return rt_looks_random(value, end, 16);
    case RT_SECRET_IF_NO_NUMBER:
        return !is_amount(value, end);
    case RT_SECRET_IF_NO_PATH:
        return !is_path(value, end);
    }
    return true;
}

/* One of the words people write, perhaps with a comma behind it. */
static bool is_plain_word(const char *s, const char *end) {
    while (end > s && strchr(",.;:!?", end[-1])) end--;
    if (s == end) return false;
    for (; s < end; s++) {
        if (is_digit(*s) || !is_alnum(*s)) return false;
    }
    return true;
}

bool rt_is_secret_header(const char *p, const char *name_end, const char *value, const char *end,
                         bool alone, bool message) {
    words w;
    bool space = value > name_end + 1;
    split_name(p, name_end, &w);
    if (!is_secret_name(&w)) return false;
    if (message && !alone && is_plain_word(value, end)) return false;
    if (is_password(&w) || ends_with(w.last, "authorization")) return true;
    if (w.count > 1) return space || has_strong_word(w.last) || ends_in_weak_word(&w);
    /* One general word. `Token: x` is a header, `token: fix the test` is a sentence. */
    if (ends_with(w.last, "cookie") && memchr(value, '=', (size_t)(end - value))) return true;
    return (alone && space) || rt_looks_random(value, end, 8);
}

bool rt_is_secret_input(const char *p, const char *end) {
    words w;
    split_name(p, end, &w);
    if (w.count < 2 || (strcmp(w.last, "stdin") != 0 && strcmp(w.last, "fd") != 0)) return false;
    w.last = w.list[--w.count - 1];
    return has_strong_word(w.joined) || ends_in_weak_word(&w);
}

bool rt_is_name_of(const char *p, const char *end, const char *what) {
    words w;
    split_name(p, end, &w);
    return w.count && strcmp(w.last, what) == 0;
}

bool rt_announces_secret(const char *p, const char *end, bool after_set, bool compound) {
    static const char *const closed[] = {"authtoken", "accesstoken", "apitoken", "apikey",
                                         "setapikey", "secretkey",   "accesskey", "privatekey",
                                         "requirepass", "masterauth"};
    words w;
    bool plain = true;
    /* npm config set //registry.npmjs.org/:_authToken x */
    for (const char *at = p; at < end; at++) {
        if (*at == ':') p = at + 1;
    }
    for (const char *at = p; at < end; at++) {
        if (!is_alnum(*at) && !strchr("_-.", *at)) return false;
        if (*at == '-' || *at == '.') plain = false; /* names of files, images, scripts */
    }
    if (p == end || *p == '-') return false;
    split_name(p, end, &w);
    if (!is_secret_name(&w)) return false;
    bool closed_compound = one_of(w.joined, closed, COUNT(closed));
    if (compound && w.count == 1 && !closed_compound) return false;
    if (after_set) return true;
    if (!has_strong_word(w.last) && !ends_in_weak_word(&w)) return false;
    if (w.count == 1) {
        return closed_compound || strcmp(w.last, "password") == 0 ||
               strcmp(w.last, "passphrase") == 0;
    }
    return plain && has_strong_word(w.joined);
}
