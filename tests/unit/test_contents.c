/* Which files get a fingerprint, and that it is always the same one. */
#include "check.h"
#include "contents.h"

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
    {"/etc/passwd.d/x", false, RT_CONTENT_SKIP},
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

static uint64_t hash_of(const unsigned char *data, size_t size, bool whole, size_t *read) {
    memory m = {data, size, 0};
    uint64_t hash = 0;
    CHECK(rt_content_fingerprint(read_memory, &m, size, whole, &hash));
    *read = m.read;
    return hash;
}

static void test_fingerprint(void) {
    const size_t size = 3 * 1024 * 1024 + 5;
    size_t read;
    uint64_t hash;
    unsigned char *data = malloc(size);
    if (!data) abort();
    for (size_t i = 0; i < size; i++) data[i] = (unsigned char)(i * 7 + i / 251);

    /* Records of different versions must agree, so these numbers never change. */
    CHECK(hash_of(data, 0, true, &read) == 0xcbf29ce484222325u);
    hash = hash_of((const unsigned char *)"runtell", 7, true, &read);
    if (hash != 0x4b6903cb1adfb61eu) printf("the hash is %016llx\n", (unsigned long long)hash), failures++;

    hash = hash_of(data, size, true, &read);
    CHECK(read == size);
    data[size / 2] ^= 1;
    CHECK(hash_of(data, size, true, &read) != hash);
    data[size / 2] ^= 1;

    /* Parts: the first and the last byte are among them. */
    hash = hash_of(data, size, false, &read);
    CHECK(read == RT_CONTENT_PIECES * RT_CONTENT_PIECE);
    data[0] ^= 1;
    CHECK(hash_of(data, size, false, &read) != hash);
    data[0] ^= 1;
    data[size - 1] ^= 1;
    CHECK(hash_of(data, size, false, &read) != hash);

    /* A file that has become shorter in the meantime. */
    memory m = {data, 100, 0};
    CHECK(!rt_content_fingerprint(read_memory, &m, 200, true, &hash));
    free(data);
}

static void test_changed(void) {
    rt_arena arena = {NULL};
    rt_content_files files;
    memset(&files, 0, sizeof files);
    CHECK(rt_content_files_add(&files, &arena, "$PROJECT/a.json", "/p/a.json", RT_CONTENT_READ));
    CHECK(rt_content_files_add(&files, &arena, "$PROJECT/b.json", "/p/b.json", RT_CONTENT_CHANGED));
    CHECK(rt_content_files_add(&files, &arena, "$PROJECT/b.json", "/p/b.json", RT_CONTENT_READ));
    CHECK(rt_content_files_add(&files, &arena, "$PROJECT/a.json", "/p/a.json", RT_CONTENT_RUN));
    CHECK(files.count == 2);
    CHECK_TEXT(files.list[0].raw, "/p/a.json");
    CHECK(rt_content_way_of(&files.list[0]) == RT_CONTENT_PARTS);
    CHECK(rt_content_way_of(&files.list[1]) == RT_CONTENT_SKIP);
    rt_content_files_free(&files);
    rt_arena_free(&arena);
}

int main(void) {
    for (size_t i = 0; i < sizeof expected / sizeof *expected; i++) {
        rt_content_file file = {expected[i].path, "", expected[i].runs, false};
        if (rt_content_way_of(&file) == expected[i].way) continue;
        fprintf(stderr, "%s: %d instead of %d\n", file.path, (int)rt_content_way_of(&file),
                (int)expected[i].way);
        failures++;
    }
    test_fingerprint();
    test_changed();
    return failures ? 1 : 0;
}
