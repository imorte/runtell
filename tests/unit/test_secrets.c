#include "check.h"
#include "secrets.h"

#include <stdlib.h>
#include <time.h>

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

/* These are not secrets, although their names could mean one. */
static void test_harmless(void) {
    EXPECT("curl | --key | file.pem | x", "curl", "--key", "file.pem", "x");
    EXPECT("--key | /home/me/keys/Server1.key", "--key", "/home/me/keys/Server1.key");
    EXPECT("--key | *** | --key=***", "--key", "0123456789abcdef0123",
           "--key=Ab1/0123456789abcdef");
    EXPECT("sort | --key | 2 | --key=2,3", "sort", "--key", "2", "--key=2,3");
    EXPECT("--num-tokens | 5 | --max-tokens=100 | --tokens | ***", "--num-tokens", "5",
           "--max-tokens=100", "--tokens", "5a");
    EXPECT("{\"max_tokens\":100,\"token\":***}", "{\"max_tokens\":100,\"token\":1}");
    EXPECT("docker | run | --user | node:node | -u | a:b | --user=a:b", "docker", "run", "--user",
           "node:node", "-u", "a:b", "--user=a:b");
    EXPECT("git | commit | -m | Fix token: handle expiry", "git", "commit", "-m",
           "Fix token: handle expiry");
    SAME("token: fix the refresh");
    SAME("fix: set token expiry");
    SAME("Rename access_token field, drop the password column");
    SAME("npm run token:refresh");
    EXPECT("git | add | token.c | src/auth_token.c | x", "git", "add", "token.c",
           "src/auth_token.c", "x");
    EXPECT("kubectl | get | secret | db | -n | x", "kubectl", "get", "secret", "db", "-n", "x");
    EXPECT("git | config | credential.helper | store", "git", "config", "credential.helper",
           "store");
    EXPECT("docker | run | --rm | token-service | node", "docker", "run", "--rm", "token-service",
           "node");
}

/* The name of the secret is an argument of its own. */
static void test_words(void) {
    EXPECT("aws | configure | set | aws_secret_access_key | *** | --profile | x", "aws",
           "configure", "set", "aws_secret_access_key", "abc", "--profile", "x");
    EXPECT("npm | config | set | //registry.npmjs.org/:_authToken | ***", "npm", "config", "set",
           "//registry.npmjs.org/:_authToken", "abc");
    EXPECT("npm | config | set | //r/:_authToken=***", "npm", "config", "set",
           "//r/:_authToken=abc");
    EXPECT("poetry | config | pypi-token.pypi | ***", "poetry", "config", "pypi-token.pypi", "abc");
    EXPECT("setx | API_TOKEN | ***", "setx", "API_TOKEN", "abc");
    EXPECT("x | password | *** | y", "x", "password", "hunter2", "y");
    EXPECT("ngrok | authtoken | ***", "ngrok", "authtoken", "abc");
    EXPECT("sh | -c | aws configure set aws_secret_access_key *** && ls", "sh", "-c",
           "aws configure set aws_secret_access_key abc && ls");
    EXPECT("ssh | host | aws configure set aws_secret_access_key ***", "ssh", "host",
           "aws configure set aws_secret_access_key abc");
    /* Stores for secrets. */
    EXPECT("gh | secret | set | N | --body | *** | -b | *** | --body=*** | -b***", "gh", "secret",
           "set", "N", "--body", "a", "-b", "b", "--body=c", "-bd");
    EXPECT("gh | pr | create | --body | text", "gh", "pr", "create", "--body", "text");
    EXPECT("aws | ssm | put-parameter | --name | n | --value | ***", "aws", "ssm", "put-parameter",
           "--name", "n", "--value", "abc");
    EXPECT("fly | secrets | set | FOO=*** | BAR=***", "fly", "secrets", "set", "FOO=a b", "BAR=c");
    EXPECT("vault | kv | put | secret/x | foo=***", "vault", "kv", "put", "secret/x", "foo=abc");
    EXPECT("kubectl | --from-literal=foo=*** | --from-literal | bar=***", "kubectl",
           "--from-literal=foo=a b", "--from-literal", "bar=c");
    /* Logins without an option. */
    EXPECT("vault | login | -no-print | ***", "vault", "login", "-no-print", "abc");
    EXPECT("cargo | login | --registry | *** | ***", "cargo", "login", "--registry", "x", "abc");
    EXPECT("docker | login | registry.example.com", "docker", "login", "registry.example.com");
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
    EXPECT("openssl | enc | -k | *** | -K | ***", "openssl", "enc", "-k", "a", "-K", "b");
    EXPECT("mkdir | -p | dir", "mkdir", "-p", "dir");
    EXPECT("curl | --cert | f.pem:*** | --cert=f.pem:*** | -E | f:*** | --cert | f.pem", "curl",
           "--cert", "f.pem:pw", "--cert=f.pem:pw", "-E", "f:pw", "--cert", "f.pem");
    EXPECT("twine | upload | -u | me | -p | ***", "twine", "upload", "-u", "me", "-p", "pw");
    EXPECT("security | unlock-keychain | -p | *** | x.keychain", "security", "unlock-keychain",
           "-p", "pw", "x.keychain");
    EXPECT("smbclient | -U | u%*** | -Uu%***", "smbclient", "-U", "u%pw", "-Uu%pw");
    EXPECT("ssh-keygen | -N | *** | -f | x", "ssh-keygen", "-N", "pw", "-f", "x");
    EXPECT("ssh-keygen | -N |  | -f | x", "ssh-keygen", "-N", "", "-f", "x");
    EXPECT("mysql | -p***", "mysql", "-pwith a space");
    EXPECT("sh | -c | docker login -p *** && mkdir -p x", "sh", "-c",
           "docker login -p pw && mkdir -p x");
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
    EXPECT("/w/https:/bob:***@host/x", "/w/https:/bob:pw@host/x");
    EXPECT("/w/bob:***@host/x", "/w/bob:pw@host/x");
    EXPECT("https://bob:***", "https://bob:pw");
    SAME("docker://alpine:latest");
    SAME("docker.io/library/nginx:1.25@sha256:0123456789");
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
    EXPECT("psql | -c | ALTER USER a WITH PASSWORD ***;", "psql", "-c",
           "ALTER USER a WITH PASSWORD 'a b';");
    EXPECT("mysql | -e | CREATE USER a IDENTIFIED BY ***", "mysql", "-e",
           "CREATE USER a IDENTIFIED BY 'a b'");
    EXPECT("mysql | -e | SELECT password FROM users ORDER BY 'a'", "mysql", "-e",
           "SELECT password FROM users ORDER BY 'a'");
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
    EXPECT("https://hooks.slack.com/services/***",
           "https://hooks.slack.com/services/T0/B0/abcdef0");
    EXPECT("-----BEGIN PRIVATE KEY-----***", "-----BEGIN RSA PRIVATE KEY-----\nabc\n-----END");
    EXPECT("https://api.telegram.org/bot123456:***/sendMessage",
           "https://api.telegram.org/bot123456:AAE-x_y/sendMessage");
    EXPECT("123456789:***", "123456789:AAE0123456789abcdefghij0123456789ab");
    SAME("robot123456:80");
    SAME("1234567:80");
    SAME("npm_config_cache=/tmp/a-very-long-directory-name-for-a-cache");
    SAME("sk-learn");
    SAME("0123456789abcdef0123456789abcdef01234567"); /* a commit */
}

static void expect_string(int line, const char *text, const char *expected) {
    rt_text once = {0}, twice = {0};
    rt_mask_string(text, &once);
    check_text(line, text, rt_text_string(&once), expected);
    /* What is shown was masked before it was saved. */
    rt_mask_string(rt_text_string(&once), &twice);
    check_text(line, "a second time", rt_text_string(&twice), expected);
    rt_text_free(&twice);
    rt_text_free(&once);
}

#define STRING(text, expected) expect_string(__LINE__, text, expected)
#define SAME_STRING(text) STRING(text, text)

/* Paths and messages. */
static void test_strings(void) {
    STRING("$PROJECT/https:/user:pw@localhost:1/a/b.git/HEAD",
           "$PROJECT/https:/user:***@localhost:1/a/b.git/HEAD");
    STRING("/w/https://user:pw@localhost:1/a", "/w/https://user:***@localhost:1/a");
    STRING("C:\\w\\https:\\user:pw@host\\a", "C:\\w\\https:\\user:***@host\\a");
    STRING("/w/https:/user:p/w@host/a", "/w/https:/user:***@host/a");
    STRING("/w/https:/pw0@host/a", "/w/https:/***@host/a");
    STRING("/w/user:pw@host:21/a", "/w/user:***@host:21/a");
    STRING("/w/https:/x/?token=pw&a=1", "/w/https:/x/?token=***&a=1");
    STRING("/w/ghp_0123456789abcdefghij/x", "/w/ghp_***/x");
    STRING("/w/https:/api.telegram.org/bot123456:abc/x",
           "/w/https:/api.telegram.org/bot123456:***/x");
    STRING("cannot start 'https://user:pw@host/x y': no such file",
           "cannot start 'https://user:***@host/x y': no such file");
    STRING("DB_PASSWORD=pw: command not found", "DB_PASSWORD=*** command not found");
    SAME_STRING("");
    SAME_STRING("/usr/lib/x86_64-linux-gnu/libssl.so.3");
    SAME_STRING("C:/Users/me/x");
    SAME_STRING("/w/node_modules/@babel/core@7.1/index.js");
    SAME_STRING("/w/data/key=1/token_type=x/a.parquet");
    SAME_STRING("/w/password: x/y");
    SAME_STRING("/w/it's/\"a\"");
    SAME_STRING("/go/pkg/mod/cache/download/golang.org/x/sys/@v/v0.1.0.mod");
    SAME_STRING("ssh:/git@github.com/a/b.git");
}

/*
 * Every piece takes a few hundredths of a second. Reading ahead to the end again and again
 * would take minutes. The limit leaves room for slow and busy machines.
 */
static void test_speed(void) {
    static const char *const pieces[] = {
        "ab://", "ab://b:c/", "ab://b:c@", "https://b:c/", "a://", "https:/",
        "sk-",  "npm_",    "npm_=",  "\"",
        "'",     "\"'",      "\\\"",    "a=",      "a:",   "a: ",     "a ",     "-",
        "-u ",   "password ", "token: ", "token:",  "key=", "\"key\":", "{\"a\":", "-----BEGIN ",
        "eyJ",   "bot123:",  "123456:",  "@",       "a@",   "a:b@c ",  "PASSWORD '", "set ",
        "bearer ", "login ", "BY '",     "password  ", "?token=", "--password=", "hooks.slack.com/",
    };
#ifdef RT_ARENA_EXACT
    enum { SIZE = 40000 }; /* with sanitizers everything is ten times slower */
#else
    enum { SIZE = 300000 };
#endif
    char *text = malloc(SIZE + 1);
    rt_text out = {0};
    if (!text) abort();
    for (size_t i = 0; i < sizeof pieces / sizeof *pieces; i++) {
        size_t n = strlen(pieces[i]);
        clock_t begin = clock();
        for (size_t at = 0; at < SIZE; at++) text[at] = pieces[i][at % n];
        text[SIZE] = '\0';
        for (int kind = 0; kind < 3; kind++) {
            rt_mask_state state = {0};
            state.next_is_script = kind == 1;
            rt_text_clear(&out);
            if (kind < 2) rt_mask_argument(&state, text, &out);
            else rt_mask_string(text, &out);
        }
        if (clock() - begin > 8 * CLOCKS_PER_SEC) {
            fprintf(stderr, "very slow: %s\n", pieces[i]);
            failures++;
        }
    }
    rt_text_free(&out);
    free(text);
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
            rt_mask_string(argument, &out);
            free(argument);
        }
        CHECK(!out.failed);
        rt_text_free(&out);
    }
}

int main(void) {
    test_options();
    test_harmless();
    test_words();
    test_tools();
    test_urls();
    test_headers();
    test_assignments();
    test_scripts();
    test_known_tokens();
    test_strings();
    test_speed();
    test_garbage();
    return failures ? 1 : 0;
}
