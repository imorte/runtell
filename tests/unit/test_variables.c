/* Which variables are worth a word. */
#include "check.h"
#include "variables.h"

static const struct {
    const char *name;
    rt_variable_class class;
} expected[] = {
    {"DATABASE_URL", RT_VARIABLE_OWN},
    {"API_KEY", RT_VARIABLE_OWN},
    {"PORT", RT_VARIABLE_OWN},
    {"GOOGLE_APPLICATION_CREDENTIALS", RT_VARIABLE_OWN}, /* not a setting of Go */
    {"CF_ACCOUNT_ID", RT_VARIABLE_OWN},                  /* nor of CoreFoundation */
    {"NSQ_HOST", RT_VARIABLE_OWN},
    {"SSH_KEY_FILE", RT_VARIABLE_OWN},
    {"PATHS", RT_VARIABLE_OWN},
    {"NODE_PORT", RT_VARIABLE_OWN}, /* a server that somebody has written, not Node.js */
    {"JAVA_SERVICE_URL", RT_VARIABLE_OWN},
    {"CI_BUCKET", RT_VARIABLE_OWN},
    {"GEM_STORE", RT_VARIABLE_OWN},
    {"TERM_LIMIT", RT_VARIABLE_OWN},
    {"PUBLIC", RT_VARIABLE_OWN},
    {"MAIL", RT_VARIABLE_OWN},
    {"BARS", RT_VARIABLE_OWN},
    {"CC_ACCOUNT", RT_VARIABLE_OWN}, /* nothing for a compiler */
    {"ENV", RT_VARIABLE_OWN},
    {"", RT_VARIABLE_OWN},
    /* A tool may ask for it, but without it something will not work. */
    {"NPM_TOKEN", RT_VARIABLE_OWN},
    {"NODE_AUTH_TOKEN", RT_VARIABLE_OWN},
    {"npm_config_password", RT_VARIABLE_OWN},
    {"NODE_OPTIONS", RT_VARIABLE_TOOL},
    {"NODE_ENV", RT_VARIABLE_TOOL},
    {"NODE_DEBUG_NATIVE", RT_VARIABLE_TOOL},
    {"BUNDLER_SETUP", RT_VARIABLE_TOOL},
    {"npm_config_cache", RT_VARIABLE_TOOL},
    {"GOFLAGS", RT_VARIABLE_TOOL},
    {"GITHUB_ACTIONS", RT_VARIABLE_TOOL},
    {"SSH_ASKPASS", RT_VARIABLE_TOOL},
    {"HTTPS_PROXY", RT_VARIABLE_TOOL},
    {"SDKROOT", RT_VARIABLE_TOOL},
    {"xcrun_verbose", RT_VARIABLE_TOOL},
    {"CLANG_MODULE_CACHE_PATH", RT_VARIABLE_TOOL},
    {"HOME", RT_VARIABLE_SYSTEM},
    {"LC_ALL", RT_VARIABLE_SYSTEM},
    {"SSH_AUTH_SOCK", RT_VARIABLE_SYSTEM},
    {"XPC_SERVICE_NAME", RT_VARIABLE_SYSTEM},
    {"PROGRAMFILES(X86)", RT_VARIABLE_SYSTEM},
};

int main(void) {
    for (size_t i = 0; i < sizeof expected / sizeof *expected; i++) {
        const char *name = expected[i].name;
        rt_variable_class got = rt_classify_variable(name, strlen(name));
        if (got == expected[i].class) continue;
        fprintf(stderr, "%s: class %d instead of %d\n", name, (int)got, (int)expected[i].class);
        failures++;
    }
    CHECK(rt_classify_variable("HOME=/x", 4) == RT_VARIABLE_SYSTEM);
    return failures ? 1 : 0;
}
