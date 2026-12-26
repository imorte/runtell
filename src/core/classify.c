#include "classify.h"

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

static const char *base_name(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

static bool is_device(const char *path) {
    static const char *const starts[] = {"/dev/", "/proc/", "/sys/", "//./"};
    static const char *const names[] = {"nul", "con", "conin$", "conout$"};
    if (starts_with(path, "/dev/shm/")) return false; /* ordinary files, but in memory */
    if (starts_with_any(path, starts, COUNT(starts))) return true;
    for (size_t i = 0; i < COUNT(names); i++) {
        if (starts_with(path, names[i]) && strlen(path) == strlen(names[i])) return true;
    }
    return false;
}

bool rt_is_lasting_device(const char *path) {
    static const char *const starts[] = {
        "/dev/disk",  "/dev/rdisk", "/dev/sd",     "/dev/hd",    "/dev/vd",
        "/dev/nvme",  "/dev/mmcblk", "/dev/mapper/", "/dev/loop", "/proc/sys/",
        "/sys/",      "//./PhysicalDrive",
    };
    return starts_with_any(path, starts, COUNT(starts));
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
    path = without_drive(path);
    if (starts_with_any(path, starts, COUNT(starts))) return true;
    for (size_t i = 0; i < COUNT(starts); i++) { /* "/usr" itself */
        if (starts_with(starts[i], path) && strlen(path) + 1 == strlen(starts[i])) return true;
    }
    /* Every program with a macOS framework reads this. */
    return strcmp(base_name(path), ".CFUserTextEncoding") == 0;
}

bool rt_is_shared_place(const char *path) {
    static const char *const starts[] = {"/etc/", "/usr/local/etc/", "/opt/", "/var/",
                                         "/ProgramData/"};
    static const char *const packages[] = {"/opt/homebrew/", "/opt/local/"};
    path = without_drive(path);
    if (starts_with_any(path, packages, COUNT(packages))) {
        return starts_with(path, "/opt/homebrew/etc/") || starts_with(path, "/opt/local/etc/");
    }
    return starts_with_any(path, starts, COUNT(starts));
}

bool rt_is_env_file(const char *path) {
    const char *name = base_name(path);
    return starts_with(name, ".env") && (name[4] == '\0' || name[4] == '.');
}

/* A word such as "password" in the name of a program or of a page about it means nothing. */
static bool is_source(const char *name) {
    static const char *const endings[] = {
        ".js", ".cjs", ".mjs", ".jsx", ".ts", ".tsx", ".vue", ".svelte", ".py", ".rb", ".php", ".go",
        ".rs", ".c", ".h", ".cc", ".cpp", ".hpp", ".cs", ".java", ".kt", ".swift", ".scala", ".lua",
        ".pl", ".pm", ".sql", ".css", ".scss", ".html", ".md", ".rst", ".snap", ".map",
    };
    for (size_t i = 0; i < COUNT(endings); i++) {
        if (ends_with(name, endings[i])) return true;
    }
    return false;
}

bool rt_holds_secrets(const char *path) {
    static const char *const places[] = {
        "~/.ssh/", "~/.aws/", "~/.gnupg/", "~/.kube/", "~/.docker/", "~/.azure/", "~/.fly/",
        "~/.config/gcloud/", "~/.config/gh/", "~/.config/hub", "~/.config/glab-cli/",
        "~/.config/rclone/", "~/.config/doctl/", "~/.config/stripe/", "~/.config/netlify/",
        "~/.config/configstore/", "~/.config/pypoetry/", "~/.config/op/",
    };
    static const char *const names[] = {
        ".npmrc", "npmrc", ".netrc", "netrc", "_netrc", ".pypirc", ".yarnrc", ".yarnrc.yml",
        ".git-credentials", ".pgpass", "pgpass.conf", ".my.cnf", ".htpasswd", ".dockercfg",
        "pip.conf", "pip.ini", "nuget.config", "auth.json", "auth.toml", ".vault-token",
        ".vault_pass", ".vault-pass", "id_rsa", "id_dsa", "id_ecdsa", "id_ed25519", ".envrc",
        ".dev.vars", ".curlrc", ".wgetrc", ".sentryclirc", ".terraformrc", "terraform.rc",
        "wp-config.php", "database.yml", "gradle.properties", "key.properties",
        "keystore.properties", "local.settings.json",
    };
    static const char *const endings[] = {
        ".pem", ".key", ".p8", ".p12", ".pfx", ".jks", ".keystore", ".kdbx", ".ppk", ".env",
        ".tfvars", ".tfvars.json", ".tfstate", ".tfstate.backup",
    };
    static const char *const words[] = {"secret", "credential", "password", "passwd", "token"};
    const char *name = base_name(path);
    if (rt_is_env_file(path) || starts_with_any(path, places, COUNT(places))) return true;
    if (ends_with(path, "/.git/config")) return true; /* https://user:password@... */
    for (size_t i = 0; i < COUNT(names); i++) {
        if (strcmp(name, names[i]) == 0) return true;
    }
    for (size_t i = 0; i < COUNT(endings); i++) {
        if (ends_with(name, endings[i])) return true;
    }
    if (is_source(name)) return false;
    /* application.yml, application-prod.properties: Spring keeps everything there. */
    if (starts_with(name, "application") && (ends_with(name, ".yml") || ends_with(name, ".yaml") ||
                                             ends_with(name, ".properties"))) {
        return true;
    }
    for (const char *p = name; *p; p++) {
        if (starts_with_any(p, words, COUNT(words))) return true;
    }
    return false;
}

static bool is_known_name(const char *path) {
    static const char *const names[] = {
        "Makefile",        "GNUmakefile", "Dockerfile",   "Gemfile",     "Rakefile",
        "Pipfile",         "Procfile",    "Justfile",     "Vagrantfile", "CMakeLists.txt",
        "CMakePresets.json", "package.json", "composer.json", "deno.json", "settings.json",
        "config.json",     "go.mod",      "go.sum",       "go.work",     "pom.xml",
        "build.gradle",    "setup.py",    "netrc",        ".netrc",      ".gitconfig",
        "gitconfig",       ".gitignore",  ".gitattributes", ".gitmodules", ".dockerignore",
        ".npmignore",      ".tool-versions", ".node-version", ".python-version",
        ".ruby-version",   ".editorconfig", ".git-credentials", ".profile", ".bash_profile",
        ".zprofile",       ".zshenv",     "pip.conf",     "nuget.config", "npmrc",
        "Cargo.toml",      "pyproject.toml", "docker-compose.yml", "docker-compose.yaml",
        "compose.yml",     "compose.yaml",
    };
    static const char *const endings[] = {".config.js", ".config.cjs", ".config.mjs",
                                          ".config.ts", ".config.json"};
    const char *name = base_name(path);
    size_t length = strlen(name);
    /* .eslintrc, .eslintrc.json; the exact ending does not matter. */
    if (name[0] == '.') {
        const char *dot = strchr(name + 1, '.');
        size_t stem = dot ? (size_t)(dot - name) : length;
        if (stem > 3 && starts_with(name + stem - 2, "rc")) return true;
    }
    if (starts_with(name, "tsconfig") && ends_with(name, ".json")) return true;
    if (starts_with(name, "requirements") && ends_with(name, ".txt")) return true;
    for (size_t i = 0; i < COUNT(names); i++) {
        if (length == strlen(names[i]) && starts_with(name, names[i])) return true;
    }
    for (size_t i = 0; i < COUNT(endings); i++) {
        if (length > strlen(endings[i]) && ends_with(name, endings[i])) return true;
    }
    return false;
}

static bool is_config_name(const char *path) {
    static const char *const extensions[] = {
        ".toml", ".yaml", ".yml",  ".ini",  ".cfg",       ".conf",       ".cnf",
        ".config", ".properties", ".plist", ".env", ".lock", "-lock.json", "-lock.yaml",
        ".gradle.kts",
    };
    const char *name = base_name(path);
    if (is_known_name(path)) return true;
    for (size_t i = 0; i < COUNT(extensions); i++) {
        if (strlen(name) > strlen(extensions[i]) && ends_with(name, extensions[i])) return true;
    }
    return false;
}

/* Settings and keys live here under any name. */
static bool is_config_place(const char *path) {
    static const char *const starts[] = {"~/.config/", "~/.ssh/",    "~/.aws/",
                                         "~/.kube/",   "~/.docker/", "~/.gnupg/"};
    return starts_with_any(path, starts, COUNT(starts)) || ends_with(path, "/.git/config");
}

/* Of the many files in /etc and /opt only a few tell something about the command. */
static bool is_shared_config(const char *path) {
    return rt_is_shared_place(path) && !is_managed(path) &&
           (is_known_name(path) || ends_with(path, ".toml") || ends_with(path, ".yaml") ||
            ends_with(path, ".yml"));
}

rt_class rt_classify(const char *path) {
    if (is_device(path)) return RT_CLASS_DEVICE;
    if (rt_is_env_file(path)) return RT_CLASS_CONFIG; /* wherever it is */
    if (is_cache(path)) return RT_CLASS_CACHE;
    if (is_shared_config(path)) return RT_CLASS_CONFIG;
    if (is_system(path)) return RT_CLASS_SYSTEM;
    if (is_config_place(path)) return RT_CLASS_CONFIG;
    if (is_managed(path)) return RT_CLASS_MANAGED;
    if (is_config_name(path)) return RT_CLASS_CONFIG;
    return RT_CLASS_OTHER;
}

bool rt_is_known_config(const char *path) {
    return rt_classify(path) == RT_CLASS_CONFIG && is_known_name(path);
}

bool rt_fails_everywhere(const char *path) {
    return strcmp(path, "/dev/tty") == 0 || starts_with(path, "/proc/") ||
           strcmp(path, "/etc/svc.conf") == 0 || strcmp(path, "/etc/netsvc.conf") == 0;
}
