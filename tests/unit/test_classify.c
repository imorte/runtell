#include "check.h"
#include "classify.h"

static const struct {
    const char *path;
    rt_class class;
} cases[] = {
    {"$PROJECT/package.json", RT_CLASS_CONFIG},
    {"$PROJECT/.env", RT_CLASS_CONFIG},
    {"$PROJECT/.env.local", RT_CLASS_CONFIG},
    {"$PROJECT/.eslintrc", RT_CLASS_CONFIG},
    {"$PROJECT/.eslintrc.json", RT_CLASS_CONFIG},
    {"$PROJECT/vite.config.ts", RT_CLASS_CONFIG},
    {"$PROJECT/tsconfig.build.json", RT_CLASS_CONFIG},
    {"$PROJECT/Cargo.toml", RT_CLASS_CONFIG},
    {"$PROJECT/Cargo.lock", RT_CLASS_CONFIG},
    {"$PROJECT/pnpm-lock.yaml", RT_CLASS_CONFIG},
    {"$PROJECT/.git/config", RT_CLASS_CONFIG},
    {"$PROJECT/makefile", RT_CLASS_CONFIG},
    {"~/.npmrc", RT_CLASS_CONFIG},
    {"~/.ssh/id_ed25519", RT_CLASS_CONFIG},
    {"~/.config/tool/anything", RT_CLASS_CONFIG},
    {"/etc/gitconfig", RT_CLASS_CONFIG},
    {"/opt/homebrew/etc/npmrc", RT_CLASS_CONFIG},
    {"/opt/app/.env", RT_CLASS_CONFIG},
    {"/usr/src/app/.env.production", RT_CLASS_CONFIG},
    {"$PROJECT/node_modules/.cache/.env", RT_CLASS_CONFIG},
    {"/opt/app/config.json", RT_CLASS_CONFIG},
    {"/opt/app/.npmrc", RT_CLASS_CONFIG},
    {"/etc/pip.conf", RT_CLASS_CONFIG},
    {"$PROJECT/.mocharc.jsonc", RT_CLASS_CONFIG},

    {"$PROJECT/src/main.c", RT_CLASS_OTHER},
    {"$PROJECT/environment", RT_CLASS_OTHER},
    {"$PROJECT/.environment", RT_CLASS_OTHER},
    {"$PROJECT/march", RT_CLASS_OTHER},
    {"$PROJECT/usr/lib/x", RT_CLASS_OTHER},
    {"$TMP/x", RT_CLASS_OTHER},
    {"D:/data/x", RT_CLASS_OTHER},
    {"", RT_CLASS_OTHER},
    {"/", RT_CLASS_OTHER},

    {"$PROJECT/node_modules/a/package.json", RT_CLASS_MANAGED},
    {"$PROJECT/.git/HEAD", RT_CLASS_MANAGED},
    {"~/.venv/lib/python3/site-packages/x.py", RT_CLASS_MANAGED},

    {"/usr/lib/libc.so.6", RT_CLASS_SYSTEM},
    {"/usr/lib/node_modules/npm/index.js", RT_CLASS_SYSTEM},
    {"/usr/lib/node_modules/npm/package.json", RT_CLASS_SYSTEM},
    {"/opt/homebrew/lib/node_modules/npm/package.json", RT_CLASS_SYSTEM},
    {"/opt/tools/node_modules/a/package.json", RT_CLASS_SYSTEM},
    {"/usr/local/go/go.mod", RT_CLASS_SYSTEM},
    {"/var", RT_CLASS_SYSTEM},
    {"~/.CFUserTextEncoding", RT_CLASS_SYSTEM},
    {"/etc/passwd", RT_CLASS_SYSTEM},
    {"/etc/ssl/openssl.cnf", RT_CLASS_SYSTEM},
    {"/System/Library/x", RT_CLASS_SYSTEM},
    {"C:/Windows/System32/ntdll.dll", RT_CLASS_SYSTEM},
    {"C:/WINDOWS/system32/ntdll.dll", RT_CLASS_SYSTEM},
    {"C:/Program Files/nodejs/node.exe", RT_CLASS_SYSTEM},

    {"~/.cache/x", RT_CLASS_CACHE},
    {"~/.npm/_cacache/index-v5/a", RT_CLASS_CACHE},
    {"$PROJECT/node_modules/.cache/x", RT_CLASS_CACHE},
    {"$PROJECT/a/__pycache__/x.pyc", RT_CLASS_CACHE},
    {"~/Library/Caches/x", RT_CLASS_CACHE},

    {"/dev/null", RT_CLASS_DEVICE},
    {"/proc/self/maps", RT_CLASS_DEVICE},
    {"//./pipe/x", RT_CLASS_DEVICE},
    {"NUL", RT_CLASS_DEVICE},
    {"nullable", RT_CLASS_OTHER},
    {"/dev/shm/x", RT_CLASS_OTHER},
};

int main(void) {
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        rt_class got = rt_classify(cases[i].path);
        if (got == cases[i].class) continue;
        fprintf(stderr, "%s: class %d, expected %d\n", cases[i].path, (int)got,
                (int)cases[i].class);
        failures++;
    }
    return failures ? 1 : 0;
}
