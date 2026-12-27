#include "variables.h"

#include "display.h"
#include "map.h"
#include "secret_names.h"

#include <stdlib.h>
#include <string.h>

/* ---- Classes ---- */

/* With a `*` at the end all names that start like this. */
static const char *const system_names[] = {
    /* The user and the computer */
    "HOME", "PATH", "PWD", "OLDPWD", "USER", "USERNAME", "LOGNAME", "SHELL", "SHLVL", "_", "TMPDIR",
    "TMP", "TEMP", "HOSTNAME", "TERM", "TERM_PROGRAM*", "TERM_SESSION_ID", "TERM_FEATURES",
    "TERMINFO*", "TERMCAP", "COLORTERM", "COLORFGBG", "COLUMNS", "LINES", "DISPLAY", "WAYLAND_*",
    "XDG_*", "DBUS_*", "SSH_AUTH_SOCK", "SSH_AGENT_PID", "SSH_CONNECTION", "SSH_CLIENT", "SSH_TTY",
    "TMUX", "TMUX_PANE", "STY", "WT_SESSION", "MSYSTEM", "ITERM_*", "VTE_VERSION", "KONSOLE_*",
    "DOMTERM", "FORCE_HYPERLINK",
    /* Its libraries */
    "LANG", "GETTEXT_*", "LANGUAGE", "LC_*", "TZ", "TZDIR", "TZFILE", "LD_*", "MALLOC_*", "GLIBC_*",
    "GCONV_PATH", "NLSPATH", "LOCPATH", "LOCALDOMAIN", "RES_OPTIONS", "RES_DEBUG", "RESOLV_*",
    "HOSTALIASES", "POSIXLY_CORRECT", "CHARSETALIASDIR", "ICU_*", "ICONV_*", "GLIBCXX_TUNABLES",
    "P11_KIT_*", "NETTLE_*", "GNUTLS_*", "__*",
    /* macOS */
    "DYLD_*", "Malloc*", "CMD_ENV", "COMMAND_MODE", "XPC_*", "LIBXPC_*", "LIBDISPATCH_*",
    "LIBTRACE_*", "PTHREAD_*", "ASL_*", "OBJC_*", "OS_ACTIVITY*", "OS_LOG_*", "OSLogRateLimit",
    "ACTIVITY_LOG_STDERR", "FEATUREFLAGS_*", "SECURITYSESSIONID", "CFNETWORK_*", "CFBundle*",
    "CFFIXED_USER_HOME", "CFLOG*", "CFNumber*", "CFPREFERENCES_*", "CFProcessPath",
    "CFPropertyList*", "CFString*", "CFZombieLevel", "CF_CHARSET_PATH", "NSDO*",
    "NSDeallocateZombies", "NSDebugEnabled", "NSDisable*", "NSObjC*", "NSString*", "NSSwift*",
    "NSUnbufferedIO", "NSZombieEnabled", "NEXT_ROOT", "APPLE_FRAMEWORKS_ROOT",
    "IPHONE_SIMULATOR_ROOT", "SYSINFO_CONF_ENABLE", "XBS_*", "OAKeepAllocationStatistics",
    "CLASSIC_SUFFIX", "DIRHELPER_USER_DIR_SUFFIX", "SCD_SERVER", "SCDontUseServer",
    "LSD_SERVICE_BASE", "LS_IN_PROCESS_*", "LS_NO_*", "LS_PROCESS_WILL_BE_SANDBOXED",
    "PATH_I18NMODULE", "CORESERVICESD_*", "CFSwiftBundle", "TERMPATH", "NCURSES_*",
    /* Windows */
    "ALLUSERSPROFILE", "APPDATA", "LOCALAPPDATA", "COMMONPROGRAM*", "COMPUTERNAME", "COMSPEC",
    "DRIVERDATA", "HOMEDRIVE", "HOMEPATH", "LOGONSERVER", "NUMBER_OF_PROCESSORS", "OS", "PATHEXT",
    "PROCESSOR_*", "PROGRAMDATA", "PROGRAMFILES*", "PROGRAMW6432", "PROMPT", "PSMODULEPATH",
    "SESSIONNAME", "SYSTEMDRIVE", "SYSTEMROOT", "USERDOMAIN*", "USERPROFILE", "WINDIR", "OANOCACHE",
    "OAPERUSERTLIBREG", "OACACHEPARAMS", "CRYPT_DEBUG_FORCE_FREE_LIBRARY", "WAP_TEST_URI_CP_ACP",
    "MPCONFIG_*", "COMP_ENC_OPENSCOPE",
};

static const char *const tool_names[] = {
    /* Node.js and npm */
    "NODE", "NODE_OPTIONS", "NODE_PATH", "NODE_DEBUG*", "NODE_DISABLE_*", "NODE_EXTRA_CA_CERTS",
    "NODE_ICU_DATA", "NODE_NO_*", "NODE_PENDING_*", "NODE_PRESERVE_*", "NODE_REDIRECT_*",
    "NODE_REPL_*", "NODE_SKIP_*", "NODE_TEST_*", "NODE_TLS_*", "NODE_USE_*", "NODE_V8_*",
    "NODE_COMPILE_CACHE*", "NODE_CHANNEL_*", "NODE_UNIQUE_ID", "NODE_CLUSTER_*", "NODE_RUN_*",
    "NODE_EXPERIMENTAL_*", "NODE_INSPECT_*", "NODE_WATCH*", "NODE_GYP_*", "NODE_VERSION", "npm_*",
    "NPM_*", "UV_*", "INIT_CWD", "COLOR", "PREFIX", "DESTDIR", "NOPROXY", "DEBUG", "DEBUG_NOPT",
    "NOPT_DEBUG", "ARBORIST_DEBUG", "GRACEFUL_FS_PLATFORM", "TEST_GRACEFUL_FS_GLOBAL_PATCH",
    "TESTING_TAR_FAKE_PLATFORM", "_ISEXE_TEST_PLATFORM_", "WATCH_REPORT_DEPENDENCIES",
    "READABLE_STREAM", "LAMBDA_TASK_ROOT", "NO_DEPRECATION", "TRACE_DEPRECATION", "OSTYPE",
    "ELECTRON_*",
    /* Languages and compilers */
    "PYTHON*", "PIP_*", "VIRTUAL_ENV", "RUBYOPT", "RUBYLIB", "RUBY_*", "GEMRC", "RUBYGEMS_*",
    "RUBYGEMS_CREDENTIAL_STORE", "BUNDLER_*", "THOR_*", "DEBUG_RESOLVER", "IPV4_FALLBACK_ENABLED",
    "GEM_HOME", "GEM_PATH", "GEM_SPEC_CACHE", "GEM_SKIP", "GEM_REQUIRE*", "GEM_COMMAND", "BUNDLE_*",
    "PERL5*", "PERL_*", "PERLLIB", "PERLIO", "DPKG_*", "_JAVA_*", "JAVA_LIBRARY_PATH", "JAVA_HOME",
    "JAVA_OPTS", "JAVA_OPTIONS", "JAVA_TOOL_OPTIONS", "JAVA_VERSION", "JAVA_LAUNCHER_*", "JAVACMD",
    "JDK_*", "CLASSPATH", "GOPATH", "GOROOT", "GOBIN", "GOOS", "GOARCH", "GOARM*", "GOAMD64",
    "GOFLAGS", "GOENV", "GOCACHE*", "GOMODCACHE", "GOTMPDIR", "GOPROXY", "GOPRIVATE", "GONOPROXY",
    "GONOSUM*", "GOSUMDB", "GOINSECURE", "GOTOOLCHAIN", "GOWORK", "GOEXPERIMENT", "GODEBUG", "GOGC",
    "GOMAXPROCS", "GOMEMLIMIT", "GOTRACEBACK", "GOVCS", "GOAUTH", "GOTELEMETRY*", "GO111MODULE",
    "GCCGO", "CGO_*", "DEBUG_HTTP2_GOROUTINES", "CARGO", "CARGO_*", "RUSTC*", "RUSTDOC*",
    "RUSTFLAGS", "RUSTUP_*", "RUST_*", "DOTNET_*", "COMPLUS_*", "COREHOST_*", "CC", "CXX", "CFLAGS",
    "CXXFLAGS", "CPPFLAGS", "LDFLAGS", "CPATH", "LIBRARY_PATH", "C_INCLUDE_PATH",
    "CPLUS_INCLUDE_PATH", "GCC_*", "COMPILER_PATH", "LPATH", "BINUTILS_ROOT", "DEPENDENCIES_OUTPUT",
    "SUNPRO_DEPENDENCIES", "MAKEFLAGS", "MAKELEVEL", "MAKEFILES", "MAKE_TERM*", "MAKE_TMPDIR",
    "MFLAGS", "CMAKE_*", "ASAN_*", "UBSAN_*", "SOURCE_DATE_EPOCH", "ZERO_AR_DATE", "M4PATH",
    "OBJCPLUS_INCLUDE_PATH", "LLVM_*", "CLANG_*", "CCC_*", "CC_PRINT_*", "CC_LOG_*", "SWIFT_*",
    "DISABLE_CRASH_RECOVERY_C99", "FORCE_CLANG_DIAGNOSTICS_CRASH", "DEBUGINFOD_*",
    "bar", /* LLVM asks for it, only so that no compiler leaves some of its code out */
    /* Xcode and the command line tools */
    "xcrun_*", "TOOLCHAINS", "EXTERNAL_TOOLCHAINS_DIR", "SDKROOT", "SRCROOT", "DEVELOPER_DIR",
    "XCODE_*", "RC_XBS", "RC_Project*", "RC_BASE_PROJECT_NAME", "RC_DEBUG_*", "RC_BUILDIT",
    "RC_UUID_SALT", "MANPATH", "SYSTEM_VERSION_COMPAT", "COMMAND_MAKE", "COMMAND_M4",
    "MACOSX_DEPLOYMENT_TARGET", "IPHONEOS_DEPLOYMENT_TARGET", "TVOS_DEPLOYMENT_TARGET",
    "WATCHOS_DEPLOYMENT_TARGET", "XROS_DEPLOYMENT_TARGET", "BRIDGEOS_DEPLOYMENT_TARGET",
    "DRIVERKIT_DEPLOYMENT_TARGET", "AS_SECURE_LOG_FILE", "LIBLTO_PATH", "OTOOL_PATH", "STRIP_LD",
    "STRIP_NLISTS", "DSYMUTIL_*", "LLBUILD_*", "COMPILER_DISABLE_SWIFT",
    "COMPILER_SOURCE_METADATA_DIR",
    /* .NET */
    "COR_*", "CORECLR_*", "APPDOMAIN_MANAGER_*", "BINDINGCONFIGURATION", "ISOLATION_DELEGATION",
    "RELPATH", "HEAPVERIFY", "UNSUPPORTEDCOMPATSWITCHESENABLED", "USE_LEGACY_IDENTITY_FORMAT",
    "UOHWAITBGCSIZEINCPERCENT", "PINNABLEBUFFERCACHE_*", "DTRACE_DEBUG", "BGC*", "GCGEN*",
    "GCHEAP*", "GCDGEN*", "GCDTARGETTCP", "GCDBGCRATIO", "GCLOH*", "GCLOG*", "GCLATENCY*",
    "GCREGION*", "GCBREAKONOOM", "GCCACHESIZEFROMSYSCONF", "GCCOMPACTRATIO", "GCCONFIGLOGENABLED",
    "GCCONSERVATIVE", "GCCONSERVEMEMORY", "GCCPUGROUP", "GCDYNAMICADAPTATIONMODE", "GCENABLE*",
    "GCFORCECOMPACT", "GCHIGHMEMPERCENT", "GCLARGEPAGES", "GCLOWSKIPRATIO", "GCMAXHEAPCOUNT",
    "GCNOAFFINITIZE", "GCNUMAAWARE", "GCPROVMODESTRESS", "GCSEGMENTSIZE", "GCSPINCOUNTUNIT",
    "GCTOTALPHYSICALMEMORY", "GCWRITEBARRIER",
    /* Other tools */
    "GIT_ASKPASS", "GIT_*", "GCM_*", "HOMEBREW_*", "CURL_*", "NETRC", "OPENSSL_*", "SSL_CERT_*",
    "SSLKEYLOGFILE", "SSH_ASKPASS", "SSH_ASKPASS_REQUIRE", "GNUPGHOME", "DOCKER_HOST",
    "DOCKER_CONFIG", "DOCKER_CONTEXT", "DOCKER_CERT_PATH", "DOCKER_TLS*", "DOCKER_BUILDKIT",
    "DOCKER_API_VERSION", "DOCKER_CLI_*", "DOCKER_DEFAULT_PLATFORM", "HTTP_PROXY", "HTTPS_PROXY",
    "ALL_PROXY", "NO_PROXY", "http_proxy", "https_proxy", "all_proxy", "no_proxy", "EDITOR",
    "VISUAL", "PAGER", "LESS", "LESSOPEN", "LESSCHARSET", "MORE", "LV", "BROWSER", "NO_COLOR",
    "FORCE_COLOR", "CLICOLOR", "CLICOLOR_FORCE", "LS_COLORS", "LSCOLORS", "BLOCKSIZE", "BLOCK_SIZE",
    "LS_BLOCK_SIZE", "LS_SAMESORT", "LS_COLWIDTHS", "QUOTING_STYLE", "TIME_STYLE", "GREP_*",
    "BASH_*", "BASHOPTS", "ZDOTDIR", "HISTFILE", "HISTSIZE", "HISTCONTROL", "IFS", "CDPATH",
    "CYGWIN", "CYGWIN_TESTING", "MSYS", "EXEPATH", "PLINK_PROTOCOL", "LIBCTF_DEBUG",
    "REQUEST_METHOD", "POWERSHELL_*", "PSMODULE*", "PSDISABLEMODULEANALYSISCACHECLEANUP",
    "PSEXECUTIONPOLICYPREFERENCE", "MSHENABLETRACE",
    /* Which build server is this? */
    "NODE_ENV", "CI", "CI_NAME", "CI_APP_ID", "CI_BUILD_ID", "CI_BUILD_NUMBER", "CI_XCODE_*",
    "CONTINUOUS_INTEGRATION", "BUILD_ID", "BUILD_NUMBER", "RUN_ID", "TASK_ID", "AC_APPCIRCLE",
    "AGOLA_GIT_REF", "ALPIC_HOST", "APPCENTER_BUILD_ID", "APPVEYOR", "BITBUCKET_COMMIT",
    "BITRISE_IO", "BUDDY_WORKSPACE_ID", "BUILDER_OUTPUT", "BUILDKITE", "CF_BUILD_ID", "CF_PAGES",
    "CIRCLECI", "CIRRUS_CI", "CM_BUILD_ID", "CODEBUILD_BUILD_ARN", "DRONE", "DSARI", "EARTHLY_CI",
    "EAS_BUILD", "GERRIT_PROJECT", "GITEA_ACTIONS", "GITHUB_ACTIONS", "GITLAB_CI",
    "GO_PIPELINE_LABEL", "HARNESS_BUILD_ID", "HUDSON_URL", "JENKINS_URL", "LAYERCI", "MAGNUM",
    "NETLIFY", "NEVERCODE", "NOW_BUILDER", "PROW_JOB_ID", "RELEASE_BUILD_ID", "RENDER", "SAILCI",
    "SCREWDRIVER", "SEMAPHORE", "STRIDER", "TEAMCITY_VERSION", "TF_BUILD", "TRAVIS", "VELA",
    "VERCEL", "WORKERS_CI", "XCS", "bamboo_planKey", "BAMBOO_PLANKEY",
};

static bool is_among(const char *const *names, size_t count, const char *name, size_t length,
                     bool exactly) {
    for (size_t i = 0; i < count; i++) {
        size_t n = strlen(names[i]);
        bool start_only = names[i][n - 1] == '*';
        if (start_only == exactly) continue;
        if (start_only ? length < n - 1 : length != n) continue;
        if (strncmp(name, names[i], start_only ? n - 1 : n) == 0) return true;
    }
    return false;
}

rt_variable_class rt_classify_variable(const char *name, size_t length) {
    static const size_t system_count = sizeof system_names / sizeof *system_names;
    static const size_t tool_count = sizeof tool_names / sizeof *tool_names;
    if (is_among(system_names, system_count, name, length, true)) return RT_VARIABLE_SYSTEM;
    if (is_among(tool_names, tool_count, name, length, true)) return RT_VARIABLE_TOOL;
    /* A password matters whoever asks for it: NPM_TOKEN is not one of npm's many settings. */
    if (rt_name_secrecy(name, name + length) == RT_SECRET) return RT_VARIABLE_OWN;
    if (is_among(system_names, system_count, name, length, false)) return RT_VARIABLE_SYSTEM;
    if (is_among(tool_names, tool_count, name, length, false)) return RT_VARIABLE_TOOL;
    return RT_VARIABLE_OWN;
}

/* ---- Collecting ---- */

typedef enum lookup_kind { LOOKUP_SET, LOOKUP_MISSING, LOOKUP_COPIED } lookup_kind;

static void add_variable(rt_variables *v, const char *name, size_t length, const char *value,
                         lookup_kind kind) {
    /* Two programs can have different values, and that can be the point. */
    uint64_t key = rt_hash(0, name, length);
    if (value) key = rt_hash(key, value, strlen(value) + 1);
    size_t *slot = rt_map_add(&v->by_name, key, v->count);
    if (!slot) {
        v->failed = true;
        return;
    }
    if (*slot == v->count) {
        if (v->count == v->capacity) {
            size_t bigger = v->capacity ? v->capacity * 2 : 64;
            rt_variable *list = realloc(v->list, bigger * sizeof *list);
            if (!list) {
                v->failed = true;
                return;
            }
            v->list = list;
            v->capacity = bigger;
        }
        rt_variable new_one = {name, length, value, false, false, false};
        v->list[v->count++] = new_one;
    }
    rt_variable *known = &v->list[*slot];
    if (kind == LOOKUP_SET) known->set = true;
    if (kind == LOOKUP_MISSING) known->missing = true;
    if (kind == LOOKUP_COPIED) known->copied = true;
}

/*
 * Node.js looks up each variable it has when it starts a program, to make a copy. That does not
 * mean that it cares about any of them. Such a copy is a long series of lookups with nothing
 * else in between, and at its end the program has asked for everything it was started with. One
 * in twenty may be missing: a program can take variables away.
 */
#define SHORTEST_COPY 8
#define MISSING_IN_COPY 20

#define NONE SIZE_MAX

/* What a process has looked up since its program started. */
typedef struct asker {
    size_t start;  /* the event that says what it was started with, or NONE */
    size_t given;  /* how many variables that were */
    size_t found;  /* how many of them it has looked up */
    size_t series; /* where the current series starts, or NONE */
} asker;

/* For a lookup with an answer. All but `first` counts only for the first one of a series. */
typedef struct lookup {
    size_t first;
    size_t length;
    bool is_copy;
    bool has_begun; /* the copy, see is_copied */
    bool is_new;    /* the program did not find it before */
} lookup;

typedef struct askers {
    rt_map by_process; /* -> index in `list` */
    rt_map given;      /* hash of a start and a name */
    rt_map found;      /* hash of an asker and a name */
    rt_map missing;    /* the same */
    asker *list;       /* one for each program */
    size_t count;
    size_t capacity;
} askers;

static uint64_t hash_name(size_t owner, const char *name) {
    return rt_hash(rt_hash(0, &owner, sizeof owner), name, strcspn(name, "="));
}

/* Adds the name. Returns 1 if it is a new one, 0 if not, and -1 if out of memory. */
static int add_name(rt_map *names, size_t owner, const char *name) {
    size_t before = names->count;
    if (!rt_map_add(names, hash_name(owner, name), 0)) return -1;
    return names->count > before;
}

static asker *add_asker(askers *a, uint64_t process, asker new_one) {
    if (a->count == a->capacity) {
        size_t bigger = a->capacity ? a->capacity * 2 : 32;
        asker *list = realloc(a->list, bigger * sizeof *list);
        if (!list) return NULL;
        a->list = list;
        a->capacity = bigger;
    }
    size_t *slot = rt_map_add(&a->by_process, process, a->count);
    if (!slot) return NULL;
    *slot = a->count;
    a->list[a->count] = new_one;
    return &a->list[a->count++];
}

static const asker unknown_asker = {NONE, 0, 0, NONE};

/* A program that has just started. */
static bool add_program(askers *a, const rt_event *e, size_t index) {
    asker new_one = unknown_asker;
    if (e->u.process.env) {
        new_one.start = index;
        for (size_t i = 0; e->u.process.env[i]; i++) {
            int added = add_name(&a->given, index, e->u.process.env[i]);
            if (added < 0) return false;
            new_one.given += (size_t)added;
        }
    } else if (e->u.process.same_env) {
        const size_t *before = rt_map_find(&a->by_process, e->proc);
        if (!before) before = rt_map_find(&a->by_process, e->u.process.parent);
        if (before) {
            new_one.start = a->list[*before].start;
            new_one.given = a->list[*before].given;
        }
    }
    return add_asker(a, e->proc, new_one) != NULL;
}

static bool add_lookup(askers *a, asker *who, const rt_event *e, lookup *lookups, size_t index) {
    if (who->series == NONE) who->series = index;
    if (rt_map_find(&a->given, hash_name(who->start, e->u.env.name))) {
        int added = add_name(&a->found, (size_t)(who - a->list), e->u.env.name);
        if (added < 0) return false;
        who->found += (size_t)added;
    }
    lookups[index].first = who->series;
    lookups[index].is_new =
        rt_map_find(&a->missing, hash_name((size_t)(who - a->list), e->u.env.name)) != NULL;
    lookup *series = &lookups[who->series];
    series->length++;
    series->is_copy = series->length >= SHORTEST_COPY && who->given &&
                      who->given - who->found <= who->given / MISSING_IN_COPY;
    return true;
}

static bool find_copies(const rt_record *record, askers *a, lookup *lookups) {
    for (size_t i = 0; i < record->count; i++) {
        const rt_event *e = &record->events[i];
        if (e->type == RT_EVENT_PROCESS) {
            if (!add_program(a, e, i)) return false;
            continue;
        }
        const size_t *index = rt_map_find(&a->by_process, e->proc);
        asker *who = index ? &a->list[*index] : add_asker(a, e->proc, unknown_asker);
        if (!who) return false;
        if (e->type == RT_EVENT_ENV && e->u.env.is_set) {
            if (!add_lookup(a, who, e, lookups, i)) return false;
            continue;
        }
        who->series = NONE;
        if (e->type == RT_EVENT_ENV &&
            add_name(&a->missing, (size_t)(who - a->list), e->u.env.name) < 0) {
            return false;
        }
    }
    return true;
}

/*
 * Right before the copy the program can have asked for something that it needs. Nobody can tell
 * exactly where that ends, but a copy soon comes to HOME or PATH.
 *
 * A variable that the program did not find before has been set since then, so somebody cares about
 * it. If the program asks for it once more after the copy, the record does not say so: each
 * answer is in there only once.
 */
static bool is_copied(lookup *lookups, size_t index, const rt_event *e) {
    lookup *series = &lookups[lookups[index].first];
    if (!series->is_copy) return false;
    if (!series->has_begun && !e->u.env.value) {
        series->has_begun =
            rt_classify_variable(e->u.env.name, strlen(e->u.env.name)) != RT_VARIABLE_OWN;
    }
    return series->has_begun && !lookups[index].is_new;
}

/* The variables that the command itself got, or NULL if nobody knows. */
static const char *const *first_environment(const rt_record *record) {
    for (size_t i = 0; i < record->count; i++) {
        const rt_event *e = &record->events[i];
        if (e->type == RT_EVENT_PROCESS) return e->u.process.env;
    }
    return NULL;
}

rt_status rt_variables_collect(rt_variables *v, const rt_record *record, bool all, rt_error *err) {
    askers a;
    memset(v, 0, sizeof *v);
    memset(&a, 0, sizeof a);
    v->given = first_environment(record);
    lookup *lookups = record->count ? calloc(record->count, sizeof *lookups) : NULL;
    if (record->count && (!lookups || !find_copies(record, &a, lookups))) v->failed = true;
    for (size_t i = 0; i < record->count && !v->failed; i++) {
        const rt_event *e = &record->events[i];
        if (e->type != RT_EVENT_ENV) continue;
        const char *name = e->u.env.name;
        if (!all && e->u.env.is_set && is_copied(lookups, i, e)) {
            add_variable(v, name, strlen(name), NULL, LOOKUP_COPIED);
        } else {
            add_variable(v, name, strlen(name), e->u.env.value,
                         e->u.env.is_set ? LOOKUP_SET : LOOKUP_MISSING);
        }
    }
    free(lookups);
    free(a.list);
    rt_map_free(&a.by_process);
    rt_map_free(&a.given);
    rt_map_free(&a.found);
    rt_map_free(&a.missing);
    return v->failed ? rt_fail(err, RT_ERR_NOMEM, 0, "out of memory") : RT_OK;
}

void rt_variables_free(rt_variables *v) {
    free(v->list);
    rt_map_free(&v->by_name);
    memset(v, 0, sizeof *v);
}

/* ---- Showing ---- */

#define COLUMNS 100
#define LINES 3
#define LONGEST 60 /* one variable, with its value */

/* Names after a title, several on each line. */
typedef struct name_list {
    rt_text *out;
    const char *title;
    size_t lines; /* no more than this */
    size_t used;
    size_t column;
    size_t hidden;
} name_list;

static void put_name(name_list *l, const char *name, size_t length, const char *value) {
    rt_text raw = {0}, text = {0};
    rt_text_add(&raw, name, length);
    if (value) {
        rt_text_putc(&raw, '=');
        rt_text_put(&raw, value);
    }
    if (l->lines == RT_NO_LIMIT) rt_show_string(&text, rt_text_string(&raw));
    else rt_show_shortened(&text, rt_text_string(&raw), LONGEST);
    if (raw.failed || text.failed) l->out->failed = true;
    rt_text_free(&raw);
    if (l->hidden || (l->used && l->column + text.length + 2 > COLUMNS && l->used == l->lines)) {
        l->hidden++;
    } else {
        if (!l->used || l->column + text.length + 2 > COLUMNS) {
            rt_text_format(l->out, l->used ? ",\n  %-15s" : "  %-15s", l->used ? "" : l->title);
            l->used++;
            l->column = 17;
        } else {
            rt_text_put(l->out, ", ");
            l->column += 2;
        }
        rt_text_put(l->out, rt_text_string(&text));
        l->column += text.length;
    }
    rt_text_free(&text);
}

static void end_names(name_list *l) {
    if (l->hidden) rt_text_format(l->out, " and %zu more", l->hidden);
    if (l->used) rt_text_putc(l->out, '\n');
}

/* If the command did not get this variable, one of its programs has set it. */
static bool was_given(const char *const *env, const rt_variable *v) {
    for (size_t i = 0; env && env[i]; i++) {
        if (strncmp(env[i], v->name, v->length) != 0) continue;
        if (!env[i][v->length] || env[i][v->length] == '=') return true;
    }
    return !env;
}

/*
 * A tool that asks for its settings is no news, and neither are those that it makes for itself,
 * as npm does by the dozen. But one that the user has set matters.
 */
bool rt_variable_matters(const rt_variables *v, const rt_variable *one, bool set) {
    if (one->value && set) return !(one->length == 4 && strncmp(one->name, "LANG", 4) == 0);
    rt_variable_class class = rt_classify_variable(one->name, one->length);
    return class == RT_VARIABLE_OWN ||
           (class == RT_VARIABLE_TOOL && set && was_given(v->given, one));
}

/* LANG is everywhere. */
void rt_variables_add_values(rt_variables *v, const rt_record *record) {
    for (size_t i = 0; i < record->count && !v->failed; i++) {
        const rt_event *e = &record->events[i];
        if (e->type != RT_EVENT_PROCESS || !e->u.process.env) continue;
        for (size_t k = 0; e->u.process.env[k]; k++) {
            const char *name = e->u.process.env[k], *equals = strchr(name, '=');
            if (!equals || strncmp(name, "LANG=", 5) == 0) continue;
            add_variable(v, name, (size_t)(equals - name), equals + 1, LOOKUP_SET);
        }
    }
}

static void show_lookups(const rt_variables *v, bool all, bool set,
                         rt_text *out, rt_variables_rest *rest) {
    name_list names = {out, set ? "set" : "not set", all ? RT_NO_LIMIT : LINES, 0, 0, 0};
    for (size_t i = 0; i < v->count; i++) {
        const rt_variable *one = &v->list[i];
        if (set ? !one->set : !one->missing) continue;
        if (all || rt_variable_matters(v, one, set)) {
            put_name(&names, one->name, one->length, set ? one->value : NULL);
        } else {
            rest->common++;
        }
    }
    end_names(&names);
}

/* ---- What programs were started with ---- */

/* The lists are sorted. Shows what is in `list` but not in `other`. */
static void show_difference(rt_text *out, const char *title, const char *const *list,
                            const char *const *other) {
    name_list names = {out, title, RT_NO_LIMIT, 0, 0, 0};
    for (size_t i = 0; list[i]; i++) {
        while (other && *other && strcmp(*other, list[i]) < 0) other++;
        if (other && *other && strcmp(*other, list[i]) == 0) continue;
        put_name(&names, list[i], strlen(list[i]), NULL);
    }
    end_names(&names);
}

static void show_start(rt_text *out, const rt_event *e, const char *const *before) {
    const char *const path_only[] = {e->u.process.path, NULL};
    bool complete = !before;
    rt_text_put(out, complete ? "  All that " : "  ");
    rt_show_command(out, NULL, e->u.process.argv ? e->u.process.argv : path_only, 60);
    rt_text_put(out, complete ? " was started with:\n" : " was started with others:\n");
    show_difference(out, complete ? "" : "  added", e->u.process.env, before);
    if (before) show_difference(out, "  not there", before, e->u.process.env);
}

/* Each list is compared with the one that the program before it had, or else the parent. */
static void show_starts(const rt_record *record, rt_text *out) {
    rt_map current = {NULL, 0, 0}; /* process -> index of the event with its list */
    for (size_t i = 0; i < record->count; i++) {
        const rt_event *e = &record->events[i];
        if (e->type != RT_EVENT_PROCESS) continue;
        const size_t *known = rt_map_find(&current, e->proc);
        if (!known) known = rt_map_find(&current, e->u.process.parent);
        size_t before = known ? *known : SIZE_MAX;
        if (e->u.process.env) {
            show_start(out, e, before == SIZE_MAX ? NULL : record->events[before].u.process.env);
            before = i;
        } else if (!e->u.process.same_env) {
            before = SIZE_MAX;
        }
        size_t *slot = rt_map_add(&current, e->proc, before);
        if (!slot) {
            out->failed = true;
            break;
        }
        *slot = before;
    }
    rt_map_free(&current);
}

void rt_variables_show(const rt_record *record, bool all, rt_text *out, rt_variables_rest *rest) {
    rt_variables v;
    rt_error err;
    memset(rest, 0, sizeof *rest);
    rt_variables_collect(&v, record, all, &err);
    if (!all) rt_variables_add_values(&v, record);
    show_lookups(&v, all, true, out, rest);
    show_lookups(&v, all, false, out, rest);
    for (size_t i = 0; i < v.count; i++) {
        const rt_variable *one = &v.list[i];
        rest->copied += one->copied && !one->set && !one->missing;
    }
    if (all) show_starts(record, out);
    if (v.failed) out->failed = true;
    rt_variables_free(&v);
}
