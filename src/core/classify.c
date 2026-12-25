#include "classify.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static char to_lower(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

/* Windows and macOS do not care about case, and nobody relies on it elsewhere. */
static bool starts_with(const char *s, const char *start) {
    for (; *start; s++, start++) {
        if (to_lower(*s) != to_lower(*start)) return false;
    }
    return true;
}

static bool ends_with(const char *s, const char *end) {
    size_t n = strlen(s), m = strlen(end);
    return n >= m && starts_with(s + n - m, end);
}

static bool starts_with_any(const char *path, const char *const *list, size_t count) {
    for (size_t i = 0; i < count; i++) {
        if (starts_with(path, list[i])) return true;
    }
    return false;
}

/* `list` has directories such as "/node_modules/". */
static bool contains_any(const char *path, const char *const *list, size_t count) {
    for (const char *p = strchr(path, '/'); p; p = strchr(p + 1, '/')) {
        if (starts_with_any(p, list, count)) return true;
    }
    return false;
}

/* The rest of the path after "C:", or the path itself. */
static const char *without_drive(const char *path) {
    return path[0] && path[1] == ':' && path[2] == '/' ? path + 2 : path;
}

static bool is_device(const char *path) {
    static const char *const starts[] = {"/dev/", "/proc/", "/sys/", "//./"};
    static const char *const names[] = {"nul", "con", "conin$", "conout$"};
    if (starts_with_any(path, starts, COUNT(starts))) return true;
    for (size_t i = 0; i < COUNT(names); i++) {
        if (starts_with(path, names[i]) && strlen(path) == strlen(names[i])) return true;
    }
    return false;
}

static bool is_cache(const char *path) {
    static const char *const starts[] = {
        "~/Library/Caches/",      "~/.cargo/registry/", "~/.cargo/git/", "~/go/pkg/mod/",
        "~/.m2/repository/",      "~/.gradle/caches/",  "~/.nuget/packages/",
        "~/AppData/Local/Microsoft/Windows/", "~/AppData/Local/npm-cache/_cacache/",
        "~/AppData/Local/pip/cache/", "~/.npm/_npx/", "/var/cache/", "/var/folders/",
    };
    static const char *const anywhere[] = {"/.cache/", "/_cacache/", "/__pycache__/",
                                           "/.pytest_cache/", "/.mypy_cache/", "/.ccache/"};
    return starts_with_any(path, starts, COUNT(starts)) ||
           contains_any(path, anywhere, COUNT(anywhere));
}

static bool is_managed(const char *path) {
    static const char *const anywhere[] = {"/node_modules/", "/site-packages/",
                                           "/dist-packages/", "/vendor/bundle/", "/.venv/",
                                           "/.git/"};
    return contains_any(path, anywhere, COUNT(anywhere));
}

static bool is_system(const char *path) {
    static const char *const starts[] = {
        "/usr/",        "/lib/",       "/lib64/",     "/bin/",
        "/sbin/",       "/etc/",       "/run/",       "/var/",
        "/opt/",        "/System/",    "/Library/",   "/Applications/",
        "/nix/store/",  "/snap/",      "/Windows/",   "/Program Files/",
        "/Program Files (x86)/", "/ProgramData/",
    };
    return starts_with_any(without_drive(path), starts, COUNT(starts));
}

static const char *base_name(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

static bool is_config_name(const char *path) {
    static const char *const names[] = {
        "Makefile",        "GNUmakefile", "Dockerfile",   "Gemfile",     "Rakefile",
        "Pipfile",         "Procfile",    "Justfile",     "Vagrantfile", "CMakeLists.txt",
        "CMakePresets.json", "package.json", "composer.json", "deno.json", "settings.json",
        "config.json",     "go.mod",      "go.sum",       "go.work",     "pom.xml",
        "build.gradle",    "setup.py",    "netrc",        ".netrc",      ".gitconfig",
        "gitconfig",       ".gitignore",  ".gitattributes", ".gitmodules", ".dockerignore",
        ".npmignore",      ".tool-versions", ".node-version", ".python-version",
        ".ruby-version",   ".editorconfig", ".git-credentials", ".profile", ".bash_profile",
        ".zprofile",       ".zshenv",     "pip.conf",     "nuget.config",
    };
    static const char *const extensions[] = {
        ".toml", ".yaml", ".yml",  ".ini",  ".cfg",       ".conf",       ".cnf",
        ".config", ".properties", ".plist", ".env", ".lock", "-lock.json", "-lock.yaml",
        ".config.js", ".config.cjs", ".config.mjs", ".config.ts", ".config.json",
        ".gradle.kts",
    };
    const char *name = base_name(path);
    size_t length = strlen(name);
    if (starts_with(name, ".env") && (name[4] == '\0' || name[4] == '.')) return true;
    if (name[0] == '.' && (ends_with(name, "rc") || ends_with(name, "rc.json") ||
                           ends_with(name, "rc.js") || ends_with(name, "rc.cjs"))) {
        return true;
    }
    if (starts_with(name, "tsconfig") && ends_with(name, ".json")) return true;
    if (starts_with(name, "requirements") && ends_with(name, ".txt")) return true;
    for (size_t i = 0; i < COUNT(names); i++) {
        if (length == strlen(names[i]) && starts_with(name, names[i])) return true;
    }
    for (size_t i = 0; i < COUNT(extensions); i++) {
        if (length > strlen(extensions[i]) && ends_with(name, extensions[i])) return true;
    }
    return false;
}

/* Settings and keys live here under any name. */
static bool is_config_place(const char *path) {
    static const char *const starts[] = {"~/.config/", "~/.ssh/",    "~/.aws/",
                                         "~/.kube/",   "~/.docker/", "~/.gnupg/"};
    return starts_with_any(path, starts, COUNT(starts)) || ends_with(path, "/.git/config");
}

/* Of the many files in /etc only a few tell something about the command. */
static bool is_system_config(const char *path) {
    static const char *const places[] = {"/etc/", "/usr/local/etc/", "/opt/homebrew/etc/"};
    static const char *const names[] = {"npmrc", "gitconfig"};
    const char *name = base_name(path);
    if (!starts_with_any(path, places, COUNT(places))) return false;
    for (size_t i = 0; i < COUNT(names); i++) {
        if (strcmp(name, names[i]) == 0) return true;
    }
    return ends_with(name, ".toml") || ends_with(name, ".yaml") || ends_with(name, ".yml");
}

rt_class rt_classify(const char *path) {
    if (is_device(path)) return RT_CLASS_DEVICE;
    if (is_cache(path)) return RT_CLASS_CACHE;
    if (is_system_config(path)) return RT_CLASS_CONFIG;
    if (is_system(path)) return RT_CLASS_SYSTEM;
    if (is_config_place(path)) return RT_CLASS_CONFIG;
    if (is_managed(path)) return RT_CLASS_MANAGED;
    if (is_config_name(path)) return RT_CLASS_CONFIG;
    return RT_CLASS_OTHER;
}
