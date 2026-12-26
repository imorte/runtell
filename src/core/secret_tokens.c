#include "secret_tokens.h"

#include <stdbool.h>
#include <string.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

typedef enum characters {
    ANY,    /* letters, digits, `_`, `-`, `.`, and `/` if the prefix has one */
    ALNUM,  /* npm_config_... is a variable, npm's tokens have no more underscores */
    HEX,
    RANDOM  /* like ANY, but `sk-learn-examples.py` is a file */
} characters;

static const struct {
    const char *prefix;
    size_t rest; /* fewer characters than this after the prefix: something else */
    characters kind;
} tokens[] = {
    /* Code and packages */
    {"ghp_", 16, ANY},
    {"gho_", 16, ANY},
    {"ghu_", 16, ANY},
    {"ghs_", 16, ANY},
    {"ghr_", 16, ANY},
    {"github_pat_", 16, ANY},
    {"glpat-", 12, ANY},
    {"gldt-", 12, ANY},
    {"glrt-", 12, ANY},
    {"glrtr-", 12, ANY},
    {"glcbt-", 12, ANY},
    {"glptt-", 12, ANY},
    {"glft-", 12, ANY},
    {"glimt-", 12, ANY},
    {"glagent-", 12, ANY},
    {"gloas-", 12, ANY},
    {"glsoat-", 12, ANY},
    {"glffct-", 12, ANY},
    {"ATATT3", 20, ANY}, /* Atlassian */
    {"ATCTT3", 20, ANY},
    {"ATBB", 24, ALNUM},
    {"npm_", 30, ALNUM},
    {"pypi-", 40, ANY},
    {"rubygems_", 30, ALNUM},
    {"cio", 32, ALNUM}, /* crates.io */
    {"dckr_pat_", 16, ANY},
    {"dckr_oat_", 16, ANY},
    {"CCIPAT_", 16, ANY}, /* CircleCI */
    {"CCIPRJ_", 16, ANY},
    {"bkua_", 20, ALNUM}, /* Buildkite */
    {"sntrys_", 20, ANY},
    {"sntryu_", 20, ANY},
    {"figd_", 20, ANY},
    {"lin_api_", 20, ANY},
    {"lin_oauth_", 20, ANY},
    {"ntn_", 30, ANY},
    {"PMAK-", 20, ANY}, /* Postman */
    /* Clouds and servers */
    {"AKIA", 16, ANY},
    {"ASIA", 16, ANY},
    {"AIza", 30, ANY},
    {"GOCSPX-", 16, ANY},
    {"ya29.", 20, ANY},
    {"1//0", 30, ANY}, /* Google, to get new tokens */
    {"LTAI", 16, ALNUM}, /* Alibaba */
    {"dop_v1_", 20, ANY},
    {"doo_v1_", 20, ANY},
    {"dor_v1_", 20, ANY},
    {"dapi", 32, HEX}, /* Databricks */
    {"dp.pt.", 20, ANY}, /* Doppler */
    {"dp.st.", 20, ANY},
    {"dp.ct.", 20, ANY},
    {"dp.sa.", 20, ANY},
    {"dp.scim.", 20, ANY},
    {"dp.audit.", 20, ANY},
    {"fo1_", 20, ANY}, /* Fly.io */
    {"fm1r_", 20, ANY},
    {"fm1a_", 20, ANY},
    {"fm2_", 20, ANY},
    {"hvs.", 20, ANY}, /* Vault */
    {"hvb.", 20, ANY},
    {"hvr.", 20, ANY},
    {"pul-", 30, ALNUM},
    {"tskey-", 12, ANY},
    {"sbp_", 30, ANY}, /* Supabase */
    {"sb_secret_", 16, ANY},
    {"glsa_", 20, ANY}, /* Grafana */
    {"glc_", 30, ANY},
    {"NRAK-", 20, ANY}, /* New Relic */
    {"AGE-SECRET-KEY-", 20, ANY},
    {"eyJ", 30, ANY}, /* JWT */
    /* Payments, shops, messages */
    {"sk_live_", 12, ANY},
    {"sk_test_", 12, ANY},
    {"rk_live_", 12, ANY},
    {"rk_test_", 12, ANY},
    {"whsec_", 16, ANY},
    {"sq0atp-", 20, ANY},
    {"sq0csp-", 20, ANY},
    {"shpat_", 20, ANY},
    {"shpca_", 20, ANY},
    {"shppa_", 20, ANY},
    {"shpss_", 20, ANY},
    {"xoxa-", 10, ANY},
    {"xoxb-", 10, ANY},
    {"xoxc-", 10, ANY},
    {"xoxd-", 10, ANY},
    {"xoxe-", 10, ANY},
    {"xoxp-", 10, ANY},
    {"xoxr-", 10, ANY},
    {"xoxs-", 10, ANY},
    {"xapp-", 10, ANY},
    {"SG.", 30, ANY},
    {"SK", 32, HEX}, /* Twilio */
    {"key-", 32, HEX}, /* Mailgun */
    {"xkeysib-", 30, ANY},
    {"xsmtpsib-", 30, ANY},
    {"hooks.slack.com/services/", 10, ANY},
    {"hooks.slack.com/workflows/", 10, ANY},
    {"hooks.slack.com/triggers/", 10, ANY},
    {"discord.com/api/webhooks/", 10, ANY},
    {"discordapp.com/api/webhooks/", 10, ANY},
    /* Models */
    {"sk-", 20, RANDOM},
    {"gsk_", 20, ANY},
    {"xai-", 20, ANY},
    {"hf_", 20, ANY},
    {"r8_", 30, ANY},
    {"nvapi-", 20, ANY},
    {"pplx-", 30, ANY},
    {"pcsk_", 20, ANY},
    {"lsv2_pt_", 20, ANY},
    {"lsv2_sk_", 20, ANY},
    {"tgp_v1_", 20, ANY},
};

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

static bool is_alnum(char c) {
    return is_digit(c) || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static bool belongs(characters kind, bool in_url, char c) {
    switch (kind) {
    case ALNUM:
        return is_alnum(c);
    case HEX:
        return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    default:
        return is_alnum(c) || c == '_' || c == '-' || c == '.' || (in_url && c == '/');
    }
}

/* Near the start there are 16 characters in a row that nobody would write by hand. */
static bool has_random_part(const char *p, const char *end) {
    size_t length = 0;
    bool digit = false, upper = false, lower = false;
    if (end - p > 64) end = p + 64;
    for (; p < end; p++) {
        if (!is_alnum(*p)) {
            if (!belongs(ANY, false, *p)) return false;
            length = 0;
            digit = upper = lower = false;
            continue;
        }
        length++;
        if (is_digit(*p)) digit = true;
        else if (*p >= 'a') lower = true;
        else upper = true;
        if (length >= 16 && (digit || (upper && lower))) return true;
    }
    return false;
}

/* Telegram: `bot123456:secret` in URLs, `123456789:secret` elsewhere. */
static const char *end_of_bot_token(const char *p, const char *end, size_t *prefix) {
    const char *at = p;
    bool named = end - p > 3 && memcmp(p, "bot", 3) == 0;
    if (named) at += 3;
    const char *digits = at;
    while (at < end && is_digit(*at) && at - digits < 16) at++;
    if (at - digits < (named ? 3 : 6) || at == end || *at != ':') return NULL;
    const char *secret = ++at;
    while (at < end && (is_alnum(*at) || *at == '_' || *at == '-')) at++;
    /* "1234567:80" is not a token. */
    if (at == secret || (!named && at - secret < 30)) return NULL;
    *prefix = (size_t)(secret - p);
    return at;
}

const char *rt_end_of_token(const char *p, const char *end, size_t *prefix) {
    for (size_t i = 0; i < COUNT(tokens); i++) {
        const char *start = tokens[i].prefix;
        if (*start != *p) continue;
        size_t n = strlen(start);
        if ((size_t)(end - p) < n + tokens[i].rest || memcmp(p, start, n) != 0) continue;
        bool in_url = strchr(start, '/') != NULL;
        const char *secret = p + n;
        const char *at = secret;
        if (tokens[i].kind == RANDOM && !has_random_part(secret, end)) continue;
        while (at < end && belongs(tokens[i].kind, in_url, *at)) at++;
        if ((size_t)(at - secret) < tokens[i].rest) continue;
        *prefix = n;
        return at;
    }
    if (*p == 'b' || is_digit(*p)) return end_of_bot_token(p, end, prefix);
    return NULL;
}
