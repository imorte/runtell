/* Which files get a fingerprint, and that it is always the same one. */
#include "check.h"
#include "contents.h"
#include "sha256.h"

#include <stdlib.h>

static const struct {
    const char *path;
    bool runs;
    rt_content_way way;
} expected[] = {
    {"/usr/bin/node", true, RT_CONTENT_PARTS},
    {"/usr/lib/libssl.so.3", true, RT_CONTENT_PARTS},
    {"$PROJECT/build/app", true, RT_CONTENT_PARTS},
    {"$PROJECT/package.json", false, RT_CONTENT_WHOLE},
    {"$PROJECT/src/main.js", false, RT_CONTENT_WHOLE},
    {"$PROJECT/node_modules/x/package.json", false, RT_CONTENT_WHOLE},
    {"$PROJECT/node_modules/x/index.js", false, RT_CONTENT_SKIP},
    {"~/.config/tool/settings.toml", false, RT_CONTENT_WHOLE},
    {"$PROJECT/src/tokenizer.js", false, RT_CONTENT_WHOLE},
    {"$PROJECT/src/password-reset.ts", false, RT_CONTENT_WHOLE},
    {"/usr/lib/libsecret-1.so.0", true, RT_CONTENT_PARTS},
    {"$PROJECT/.venv/lib/python3.12/site-packages/x/__init__.py", false, RT_CONTENT_WHOLE},
    {"/usr/share/zoneinfo/UTC", false, RT_CONTENT_SKIP},
    {"/dev/urandom", false, RT_CONTENT_SKIP},
    {"$TMP/x", false, RT_CONTENT_SKIP},
    /* These hold secrets. */
    {"$PROJECT/.env", false, RT_CONTENT_SIZE_ONLY},
    {"$PROJECT/.env.local", false, RT_CONTENT_SIZE_ONLY},
    {"~/.npmrc", false, RT_CONTENT_SIZE_ONLY},
    {"~/.ssh/config", false, RT_CONTENT_SIZE_ONLY},
    {"~/.aws/credentials", false, RT_CONTENT_SIZE_ONLY},
    {"$PROJECT/certs/server.key", false, RT_CONTENT_SIZE_ONLY},
    {"$PROJECT/config/secrets.yml", false, RT_CONTENT_SIZE_ONLY},
    {"$PROJECT/db_password.txt", false, RT_CONTENT_SIZE_ONLY},
    {"$PROJECT/.envrc", false, RT_CONTENT_SIZE_ONLY},
    {"$PROJECT/.git/config", false, RT_CONTENT_SIZE_ONLY},
    {"$PROJECT/terraform.tfstate.backup", false, RT_CONTENT_SIZE_ONLY},
    {"$PROJECT/config/database.yml", false, RT_CONTENT_SIZE_ONLY},
    {"$PROJECT/wp-config.php", false, RT_CONTENT_SIZE_ONLY},
    {"$PROJECT/src/main/resources/application-prod.yml", false, RT_CONTENT_SIZE_ONLY},
    {"$PROJECT/.env", true, RT_CONTENT_SIZE_ONLY}, /* somebody has run it as a script */
};

typedef struct memory {
    const unsigned char *data;
    size_t size;
    size_t read;
} memory;

static bool read_memory(void *file, uint64_t at, void *buffer, size_t size) {
    memory *m = file;
    if (at > m->size || size > m->size - at) return false;
    memcpy(buffer, m->data + at, size);
    m->read += size;
    return true;
}

/* Valid until the next call. */
static const char *hash_of(const void *data, size_t size, bool whole, size_t *read) {
    static char hash[RT_CONTENT_DIGITS + 1];
    memory m = {data, size, 0};
    CHECK(rt_content_fingerprint(read_memory, &m, size, whole, hash));
    *read = m.read;
    CHECK(m.read == rt_content_amount(size, whole));
    return hash;
}

static void test_sha256(void) {
    static const struct {
        const char *text;
        size_t times;
        const char *digest;
    } known[] = {
        {"", 1, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"},
        {"abc", 1, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
        {"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 1,
         "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"},
        {"a", 1000000, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"},
    };
    for (size_t i = 0; i < sizeof known / sizeof *known; i++) {
        unsigned char digest[RT_SHA256_SIZE];
        char digits[2 * RT_SHA256_SIZE + 1];
        rt_sha256 sha;
        rt_sha256_begin(&sha);
        for (size_t k = 0; k < known[i].times; k++) {
            rt_sha256_add(&sha, known[i].text, strlen(known[i].text));
        }
        rt_sha256_end(&sha, digest);
        for (int k = 0; k < RT_SHA256_SIZE; k++) snprintf(digits + 2 * k, 3, "%02x", digest[k]);
        CHECK_TEXT(digits, known[i].digest);
    }
}

static void test_fingerprint(void) {
    const size_t size = 3 * 1024 * 1024 + 5;
    size_t read;
    char hash[RT_CONTENT_DIGITS + 1];
    unsigned char *data = malloc(size);
    if (!data) abort();
    for (size_t i = 0; i < size; i++) data[i] = (unsigned char)(i * 7 + i / 251);

    /* Records of different versions must agree, so these never change. */
    CHECK_TEXT(hash_of("", 0, true, &read), "e3b0");
    CHECK_TEXT(hash_of("abc", 3, true, &read), "ba78");

    strcpy(hash, hash_of(data, size, true, &read));
    CHECK(read == size);
    data[size / 2] ^= 1;
    CHECK(strcmp(hash_of(data, size, true, &read), hash) != 0);
    data[size / 2] ^= 1;

    /* Parts: the first and the last byte are among them. */
    strcpy(hash, hash_of(data, size, false, &read));
    CHECK(read == RT_CONTENT_PIECES * RT_CONTENT_PIECE);
    data[0] ^= 1;
    CHECK(strcmp(hash_of(data, size, false, &read), hash) != 0);
    data[0] ^= 1;
    data[size - 1] ^= 1;
    CHECK(strcmp(hash_of(data, size, false, &read), hash) != 0);

    /* A file that has become shorter in the meantime. */
    memory m = {data, 100, 0};
    CHECK(!rt_content_fingerprint(read_memory, &m, 200, true, hash));
    free(data);
}

/* Line ends of Windows make no difference, wherever a piece ends. */
static void test_line_ends(void) {
    const size_t lines = 20000;
    size_t read;
    char *unix_text = malloc(2 * lines + 2), *windows_text = malloc(3 * lines + 2);
    if (!unix_text || !windows_text) abort();
    for (size_t shift = 0; shift < 3; shift++) {
        char *u = unix_text, *w = windows_text, hash[RT_CONTENT_DIGITS + 1];
        for (size_t i = 0; i < shift; i++) *u++ = *w++ = 'x';
        for (size_t i = 0; i < lines; i++) {
            *u++ = *w++ = (char)('a' + i % 26);
            *w++ = '\r';
            *u++ = *w++ = '\n';
        }
        strcpy(hash, hash_of(unix_text, (size_t)(u - unix_text), true, &read));
        CHECK_TEXT(hash_of(windows_text, (size_t)(w - windows_text), true, &read), hash);
    }
    /* But a lone one is a byte like all others. */
    char hash[RT_CONTENT_DIGITS + 1];
    strcpy(hash, hash_of("a\rb\r", 4, true, &read));
    CHECK(strcmp(hash_of("ab\r", 3, true, &read), hash) != 0);
    CHECK(strcmp(hash_of("a\rb", 3, true, &read), hash) != 0);
    free(unix_text);
    free(windows_text);
}

static void test_list(void) {
    rt_arena arena = {NULL};
    rt_content_files files;
    memset(&files, 0, sizeof files);
    CHECK(rt_content_files_add(&files, &arena, "$PROJECT/a.json", "/p/a.json", false));
    /* Whatever is written first is not worth anything, however many files that are. */
    for (int i = 0; i < 1000; i++) {
        char path[40];
        snprintf(path, sizeof path, "$PROJECT/new/%d.json", i);
        CHECK(rt_content_files_changed(&files, path));
        CHECK(rt_content_files_add(&files, &arena, path, path, false));
    }
    CHECK(rt_content_files_add(&files, &arena, "$PROJECT/b.json", "/p/b.json", false));
    CHECK(rt_content_files_changed(&files, "$PROJECT/b.json"));
    CHECK(rt_content_files_add(&files, &arena, "$PROJECT/a.json", "/p/a.json", true));
    CHECK(rt_content_files_add(&files, &arena, "/usr/share/x", "/usr/share/x", false));
    CHECK(files.count == 2);
    CHECK_TEXT(files.list[0].raw, "/p/a.json");
    CHECK(files.list[0].way == RT_CONTENT_PARTS && !files.list[0].changed);
    CHECK(files.list[1].changed);
    rt_content_files_free(&files);
    rt_arena_free(&arena);
}

static void test_source(void) {
    static const char *const pairs[][2] = {
        {"$PROJECT/pkg/__pycache__/mod.cpython-312.pyc", "$PROJECT/pkg/mod.py"},
        {"C:\\p\\__pycache__\\mod.cpython-312.opt-1.pyc", "C:\\p\\mod.py"},
        {"__pycache__/mod.pyc", "mod.py"},
        {"$PROJECT/pkg/mod.pyc", ""},
        {"$PROJECT/x__pycache__/mod.py", ""},
        {"/__pycache__/.pyc", ""},
        {".pyc", ""},
    };
    for (size_t i = 0; i < sizeof pairs / sizeof *pairs; i++) {
        rt_text got = {0};
        CHECK(rt_content_source(pairs[i][0], &got) == (pairs[i][1][0] != '\0'));
        CHECK_TEXT(rt_text_string(&got), pairs[i][1]);
        rt_text_free(&got);
    }
}

int main(void) {
    for (size_t i = 0; i < sizeof expected / sizeof *expected; i++) {
        const rt_content_way way = rt_content_way_of(expected[i].path, expected[i].runs);
        if (way == expected[i].way) continue;
        fprintf(stderr, "%s: %d instead of %d\n", expected[i].path, (int)way, (int)expected[i].way);
        failures++;
    }
    test_sha256();
    test_fingerprint();
    test_line_ends();
    test_list();
    test_source();
    return failures ? 1 : 0;
}
