#include "check.h"
#include "secrets.h"

#include <stdlib.h>

#define MAX_ARGUMENTS 16

/* Joins the masked arguments with " | ". */
static void mask(const char *const *argv, rt_text *out) {
    rt_mask_state state = {0};
    for (size_t i = 0; argv[i]; i++) {
        if (i) rt_text_put(out, " | ");
        rt_mask_argument(&state, argv[i], out);
    }
}

static void expect(int line, const char *expected, const char *const *argv) {
    rt_text got = {0};
    mask(argv, &got);
    check_text(line, "masking", rt_text_string(&got), expected);
    rt_text_free(&got);
}

#define EXPECT(expected, ...)                                                                      \
    do {                                                                                           \
        const char *const argv[] = {__VA_ARGS__, NULL};                                            \
        expect(__LINE__, expected, argv);                                                          \
    } while (0)

/* For arguments without secrets. */
#define SAME(argument) EXPECT(argument, argument)

static void test_options(void) {
    EXPECT("x | --password | *** | y", "x", "--password", "hunter2", "y");
    EXPECT("x | --password=*** | y", "x", "--password=hunter2 with space", "y");
    EXPECT("--token | *** | --api-key | ***", "--token", "a", "--api-key", "b");
    EXPECT("--api-key=*** | --apiKey=*** | -Dsonar.token=***", "--api-key=a", "--apiKey=b",
           "-Dsonar.token=c");
    EXPECT("--client-secret | *** | --db-pass | ***", "--client-secret", "a", "--db-pass", "-b1");
    EXPECT("--otp=*** | --auth | *** | --private-key | ***", "--otp=1", "--auth", "2",
           "--private-key", "3");
    EXPECT("/p:Password=*** | /password:***", "/p:Password=a", "/password:b");
    /* The next argument is another option. */
    EXPECT("--password | --verbose | x", "--password", "--verbose", "x");
    EXPECT("--password | -v | x", "--password", "-v", "x");
    EXPECT("--password |  | x", "--password", "", "x");
    /* These have no secret as their value. */
    EXPECT("--password-file | /a | --token-url=http://x", "--password-file", "/a",
           "--token-url=http://x");
    EXPECT("--password-stdin | host", "--password-stdin", "host");
    EXPECT("--no-auth | x | --passWithNoTests | x", "--no-auth", "x", "--passWithNoTests", "x");
    EXPECT("--author | me | --max-tokens | 5 | --tokenizer | t", "--author", "me", "--max-tokens",
           "5", "--tokenizer", "t");
    EXPECT("--public-key | k | --monkey | m", "--public-key", "k", "--monkey", "m");
}

static void test_tools(void) {
    EXPECT("/usr/bin/mysql | -uroot | -p*** | db", "/usr/bin/mysql", "-uroot", "-phunter2", "db");
    EXPECT("sshpass | -p | *** | ssh | host", "sshpass", "-p", "hunter2", "ssh", "host");
    EXPECT("docker | login | -u | bob | -p | ***", "docker", "login", "-u", "bob", "-p", "x");
    EXPECT("docker | run | -p | 80:80 | -u | 1000:1000", "docker", "run", "-p", "80:80", "-u",
           "1000:1000");
    EXPECT("curl | -u | bob:*** | --user=bob:*** | -ubob:***", "curl", "-u", "bob:pw",
           "--user=bob:pw", "-ubob:pw");
    EXPECT("curl | -sSu | bob:*** | x", "curl", "-sSu", "bob:pw", "x");
    EXPECT("sudo | -u | postgres | ls", "sudo", "-u", "postgres", "ls");
    EXPECT("x | -u | http://localhost:3000", "x", "-u", "http://localhost:3000");
    EXPECT("redis-cli | -a | ***", "redis-cli", "-a", "x");
    EXPECT("C:\\bin\\mysql.exe | -p***", "C:\\bin\\mysql.exe", "-pabc");
    EXPECT("openssl | -passin | pass:***", "openssl", "-passin", "pass:abc");
    EXPECT("mkdir | -p | dir", "mkdir", "-p", "dir");
}

static void test_urls(void) {
    EXPECT("postgres://bob:***@db/x", "postgres://bob:pw@db/x");
    EXPECT("postgres://bob:***@db/x", "postgres://bob:p@w@db/x");
    EXPECT("postgres://bob:***@db/x", "postgres://bob:p/w@db/x");
    EXPECT("--registry=https://bob:***@host/", "--registry=https://bob:pw@host/");
    EXPECT("https://***@host/x", "https://abcdef@host/x");
    EXPECT("https://***:***@host", "https://0123456789abcdef0123:x-oauth-basic@host");
    EXPECT("https://x/?a=1&token=***&b=2", "https://x/?a=1&token=abc&b=2");
    EXPECT("bob:***@host:21/x", "bob:pw@host:21/x");
    SAME("https://registry.npmjs.org:443/@babel/core");
    SAME("https://registry.npmjs.org/@babel/core/-/core-7.tgz");
    SAME("ssh://git@github.com/a/b.git");
    SAME("git@github.com:a/b.git");
    SAME("react17@npm:react@17");
    SAME("npm:react@17");
    SAME("nginx:1.25@sha256:0123456789");
    SAME("http://localhost:3000/a?b=c");
}

static void test_headers(void) {
    EXPECT("-H | Authorization: ***", "-H", "Authorization: Bearer abc def");
    EXPECT("-HAuthorization: ***", "-HAuthorization: Bearer abc");
    EXPECT("--header=Authorization: ***", "--header=Authorization: Bearer abc");
    EXPECT("Authorization: | *** | *** | x", "Authorization:", "Bearer", "abc", "x");
    EXPECT("X-Api-Key:***", "X-Api-Key:abc");
    EXPECT("Cookie: ***", "Cookie: a=b; c=d");
    EXPECT("PRIVATE-TOKEN: ***", "PRIVATE-TOKEN: abc");
    SAME("Accept: text/html");
    SAME("auth:login");
    SAME("ghcr.io/me/token-service:latest");
}

static void test_assignments(void) {
    EXPECT("env | DB_PASSWORD=*** | node", "env", "DB_PASSWORD=correct horse", "node");
    EXPECT("AWS_SECRET_ACCESS_KEY=***", "AWS_SECRET_ACCESS_KEY=abc/def+ghi=");
    EXPECT("--from-literal=password=***", "--from-literal=password=a b");
    EXPECT("NODE_ENV=production | PWD=/x | PGPASSWORD=***", "NODE_ENV=production", "PWD=/x",
           "PGPASSWORD=abc");
    EXPECT("TOKEN_FILE=/run/x | API_TOKEN=***", "TOKEN_FILE=/run/x", "API_TOKEN=x");
    EXPECT("-d | {\"user\":\"bob\",\"password\":***,\"n\":1}", "-d",
           "{\"user\":\"bob\",\"password\":\"a \\\"b\",\"n\":1}");
    EXPECT("{\"password\": ***}", "{\"password\": \"a b\"}");
    EXPECT("{\\\"token\\\":***}", "{\\\"token\\\":\\\"a b\\\"}");
    EXPECT("a=1&password=***&b=2", "a=1&password=x&b=2");
}

static void test_scripts(void) {
    EXPECT("sh | -c | PASSWORD=*** node x.js", "sh", "-c", "PASSWORD=abc node x.js");
    EXPECT("sh | -c | PASSWORD=*** node x.js", "sh", "-c", "PASSWORD=\"a b\" node x.js");
    EXPECT("sh | -c | PASSWORD=***; ls", "sh", "-c", "PASSWORD=abc; ls");
    EXPECT("sh | -c | PASSWORD= node x.js", "sh", "-c", "PASSWORD= node x.js");
    EXPECT("sh | -c | x --token *** --port 80", "sh", "-c", "x --token abc --port 80");
    EXPECT("sh | -c | x --token \"***\" y", "sh", "-c", "x --token \"a b\" y");
    EXPECT("bash | -lc | curl -H \"Authorization: ***\" http://x", "bash", "-lc",
           "curl -H \"Authorization: Bearer abc\" http://x");
    EXPECT("sh | -c | mysql -uroot -p*** db", "sh", "-c", "mysql -uroot -phunter2 db");
    EXPECT("sh | -c | curl -d '{\"password\":***}' x", "sh", "-c",
           "curl -d '{\"password\":\"a b\"}' x");
    /* Commands inside other arguments. */
    EXPECT("concurrently | mysql --password *** db", "concurrently", "mysql --password abc db");
    EXPECT("ssh | host | bash -c \"x --secret=*** y\"", "ssh", "host",
           "bash -c \"x --secret=abc y\"");
    /* The end of one text says nothing about the next argument. */
    EXPECT("git | commit | -m | add --token | --amend | x", "git", "commit", "-m", "add --token",
           "--amend", "x");
    SAME("Don't stop, it isn't over");
}

static void test_known_tokens(void) {
    EXPECT("ghp_***", "ghp_0123456789abcdefghij0123456789abcdef");
    EXPECT("x=ghp_***,y", "x=ghp_0123456789abcdefghij,y");
    EXPECT("sudo | -u | ghp_***", "sudo", "-u", "ghp_0123456789abcdefghij");
    EXPECT("AKIA*** eyJ***", "AKIA0123456789ABCDEF eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxIn0.abc-_1");
    EXPECT("https://hooks.slack.com/services/***", "https://hooks.slack.com/services/T0/B0/abcdef0");
    EXPECT("-----BEGIN PRIVATE KEY-----***", "-----BEGIN RSA PRIVATE KEY-----\nabc\n-----END");
    SAME("npm_config_cache=/tmp/a-very-long-directory-name-for-a-cache");
    SAME("sk-learn");
    SAME("0123456789abcdef0123456789abcdef01234567"); /* a commit */
}

/* Nothing here has a right answer, but it must end and stay within the text. */
static void test_garbage(void) {
    static const char pieces[] = "\"'\\ =:/@&?-{}\npassword--tokenBearer-ulogin://";
    unsigned long long seed = 20261225;
    for (int round = 0; round < 20000; round++) {
        char *argument = NULL;
        size_t length = (size_t)(seed >> 40) % 40;
        rt_mask_state state = {0};
        rt_text out = {0};
        for (int i = 0; i < 3; i++) {
            argument = malloc(length + 1);
            if (!argument) abort();
            for (size_t n = 0; n < length; n++) {
                seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
                argument[n] = pieces[(size_t)(seed >> 33) % (sizeof pieces - 1)];
            }
            argument[length] = '\0';
            rt_mask_argument(&state, argument, &out);
            free(argument);
        }
        CHECK(!out.failed);
        rt_text_free(&out);
    }
}

int main(void) {
    test_options();
    test_tools();
    test_urls();
    test_headers();
    test_assignments();
    test_scripts();
    test_known_tokens();
    test_garbage();
    return failures ? 1 : 0;
}
