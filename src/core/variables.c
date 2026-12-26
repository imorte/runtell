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
    "TMP", "TEMP", "HOSTNAME", "MAIL", "TERM", "TERM_*", "TERMINFO*", "TERMCAP", "COLORTERM",
    "COLORFGBG", "COLUMNS", "LINES", "DISPLAY", "WAYLAND_*", "XDG_*", "DBUS_*", "SSH_AUTH_SOCK",
    "SSH_AGENT_PID", "SSH_CONNECTION", "SSH_CLIENT", "SSH_TTY", "TMUX", "TMUX_PANE", "STY",
    "WT_SESSION", "MSYSTEM", "ITERM_*", "VTE_VERSION", "KONSOLE_*", "DOMTERM", "FORCE_HYPERLINK",
    /* Its libraries */
    "LANG", "LANGUAGE", "LC_*", "TZ", "TZDIR", "TZFILE", "LD_*", "MALLOC_*", "GLIBC_*",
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
    "CLASSIC_SUFFIX", "SCD_SERVER", "SCDontUseServer", "LSD_SERVICE_BASE", "LS_IN_PROCESS_*",
    "LS_NO_*", "LS_PROCESS_WILL_BE_SANDBOXED", "PATH_I18NMODULE",
    /* Windows */
    "ALLUSERSPROFILE", "APPDATA", "LOCALAPPDATA", "COMMONPROGRAM*", "COMPUTERNAME", "COMSPEC",
    "DRIVERDATA", "HOMEDRIVE", "HOMEPATH", "LOGONSERVER", "NUMBER_OF_PROCESSORS", "OS", "PATHEXT",
    "PROCESSOR_*", "PROGRAMDATA", "PROGRAMFILES*", "PROGRAMW6432", "PROMPT", "PSMODULEPATH",
    "PUBLIC", "SESSIONNAME", "SYSTEMDRIVE", "SYSTEMROOT", "USERDOMAIN*", "USERPROFILE", "WINDIR",
    "OANOCACHE", "OAPERUSERTLIBREG", "OACACHEPARAMS", "CRYPT_DEBUG_FORCE_FREE_LIBRARY",
    "WAP_TEST_URI_CP_ACP", "MPCONFIG_*", "COMP_ENC_OPENSCOPE",
};

static const char *const tool_names[] = {
    /* Node.js and npm */
    "NODE", "NODE_*", "npm_*", "NPM_*", "UV_*", "INIT_CWD", "COLOR", "PREFIX", "DESTDIR", "NOPROXY",
    "DEBUG", "DEBUG_NOPT", "NOPT_DEBUG", "ARBORIST_DEBUG", "GRACEFUL_FS_PLATFORM",
    "TEST_GRACEFUL_FS_GLOBAL_PATCH", "TESTING_TAR_FAKE_PLATFORM", "_ISEXE_TEST_PLATFORM_",
    "WATCH_REPORT_DEPENDENCIES", "READABLE_STREAM", "LAMBDA_TASK_ROOT", "NO_DEPRECATION",
    "TRACE_DEPRECATION", "OSTYPE", "ELECTRON_*",
    /* Languages and compilers */
    "PYTHON*", "PIP_*", "VIRTUAL_ENV", "RUBYOPT", "RUBYLIB", "RUBY_*", "GEM_*", "BUNDLE_*",
    "PERL5*", "PERL_*", "PERLLIB", "PERLIO", "DPKG_*", "JAVA_*", "JDK_*", "CLASSPATH", "GOPATH",
    "GOROOT", "GOBIN", "GOOS", "GOARCH", "GOARM*", "GOAMD64", "GOFLAGS", "GOENV", "GOCACHE*",
    "GOMODCACHE", "GOTMPDIR", "GOPROXY", "GOPRIVATE", "GONOPROXY", "GONOSUM*", "GOSUMDB",
    "GOINSECURE", "GOTOOLCHAIN", "GOWORK", "GOEXPERIMENT", "GODEBUG", "GOGC", "GOMAXPROCS",
    "GOMEMLIMIT", "GOTRACEBACK", "GOVCS", "GOAUTH", "GOTELEMETRY*", "GO111MODULE", "GCCGO", "CGO_*",
    "DEBUG_HTTP2_GOROUTINES", "CARGO", "CARGO_*", "RUSTC*", "RUSTDOC*", "RUSTFLAGS", "RUSTUP_*",
    "RUST_*", "DOTNET_*", "COMPLUS_*", "COREHOST_*", "CC", "CXX", "CFLAGS", "CXXFLAGS", "CPPFLAGS",
    "LDFLAGS", "CPATH", "LIBRARY_PATH", "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH", "GCC_*",
    "COMPILER_PATH", "LPATH", "BINUTILS_ROOT", "DEPENDENCIES_OUTPUT", "SUNPRO_DEPENDENCIES",
    "MAKEFLAGS", "MAKELEVEL", "MAKEFILES", "MAKE_TERM*", "MAKE_TMPDIR", "MFLAGS", "CMAKE_*",
    "SDKROOT", "DEVELOPER_DIR", "MACOSX_DEPLOYMENT_TARGET", "XCODE_*", "ASAN_*", "UBSAN_*",
    "SOURCE_DATE_EPOCH",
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
    "BASH_*", "BASHOPTS", "ZDOTDIR", "HISTFILE", "HISTSIZE", "HISTCONTROL", "ENV", "IFS", "CDPATH",
    "KEYS", "CYGWIN", "CYGWIN_TESTING", "MSYS", "EXEPATH", "PLINK_PROTOCOL", "GETTEXT_MUI",
    "LIBCTF_DEBUG", "REQUEST_METHOD", "POWERSHELL_*", "PSMODULE*",
    "PSDISABLEMODULEANALYSISCACHECLEANUP", "PSEXECUTIONPOLICYPREFERENCE", "MSHENABLETRACE",
    /* Which build server is this? */
    "NODE_ENV", "CI", "CI_*", "CONTINUOUS_INTEGRATION", "BUILD_ID", "BUILD_NUMBER", "RUN_ID",
    "TASK_ID", "AC_APPCIRCLE", "AGOLA_GIT_REF", "ALPIC_HOST", "APPCENTER_BUILD_ID", "APPVEYOR",
    "BITBUCKET_COMMIT", "BITRISE_IO", "BUDDY_WORKSPACE_ID", "BUILDER_OUTPUT", "BUILDKITE",
    "CF_BUILD_ID", "CF_PAGES", "CIRCLECI", "CIRRUS_CI", "CM_BUILD_ID", "CODEBUILD_BUILD_ARN",
    "DRONE", "DSARI", "EARTHLY_CI", "EAS_BUILD", "GERRIT_PROJECT", "GITEA_ACTIONS",
    "GITHUB_ACTIONS", "GITLAB_CI", "GO_PIPELINE_LABEL", "HARNESS_BUILD_ID", "HUDSON_URL",
    "JENKINS_URL", "LAYERCI", "MAGNUM", "NETLIFY", "NEVERCODE", "NOW_BUILDER", "PROW_JOB_ID",
    "RELEASE_BUILD_ID", "RENDER", "SAILCI", "SCREWDRIVER", "SEMAPHORE", "STRIDER",
    "TEAMCITY_VERSION", "TF_BUILD", "TRAVIS", "VELA", "VERCEL", "WORKERS_CI", "XCS",
    "bamboo_planKey", "BAMBOO_PLANKEY",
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

typedef struct variable {
    const char *name;
    size_t length; /* there can be a `=` after it */
    const char *value; /* or NULL */
    bool set, missing; /* both if programs got different answers */
} variable;

typedef struct variables {
    rt_map by_name; /* hash of the name and the value -> index in `list` */
    variable *list; /* in order of appearance */
    size_t count;
    size_t capacity;
    bool failed;
} variables;

static void add_variable(variables *v, const char *name, size_t length, const char *value,
                         bool is_set) {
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
            variable *list = realloc(v->list, bigger * sizeof *list);
            if (!list) {
                v->failed = true;
                return;
            }
            v->list = list;
            v->capacity = bigger;
        }
        variable new_one = {name, length, value, false, false};
        v->list[v->count++] = new_one;
    }
    variable *known = &v->list[*slot];
    if (is_set) known->set = true;
    else known->missing = true;
}

/*
 * Node.js looks up each variable it has when it starts a program, to make a copy. That does not
 * mean that it cares about any of them. Such a copy is a long series of lookups with nothing
 * else in between, in a program that has asked for nearly everything it was started with.
 */
#define SHORTEST_COPY 8

/* What a process has looked up since its program started. */
typedef struct asker {
    size_t given;  /* how many variables it was started with, 0 if unknown */
    size_t found;  /* lookups with an answer */
    size_t series; /* where the current series starts, or NONE */
} asker;

#define NONE SIZE_MAX

typedef struct askers {
    rt_map by_process; /* -> index in `list` */
    asker *list;       /* one for each program */
    size_t count;
    size_t capacity;
} askers;

static asker *add_asker(askers *a, uint64_t process, size_t given) {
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
    asker new_one = {given, 0, NONE};
    a->list[a->count] = new_one;
    return &a->list[a->count++];
}

/* A program that has just started, with the number of variables it got. */
static bool add_program(askers *a, const rt_event *e) {
    size_t given = 0;
    if (e->u.process.env) {
        while (e->u.process.env[given]) given++;
    } else if (e->u.process.same_env) {
        const size_t *before = rt_map_find(&a->by_process, e->proc);
        if (!before) before = rt_map_find(&a->by_process, e->u.process.parent);
        if (before) given = a->list[*before].given;
    }
    return add_asker(a, e->proc, given) != NULL;
}

/*
 * A lookup with an answer. `length` is only counted for the first one of a series, where
 * `first` leads; `owner` is the program.
 */
typedef struct lookup {
    size_t first;
    size_t length;
    size_t owner;
} lookup;

static bool find_series(const rt_record *record, askers *a, lookup *lookups) {
    for (size_t i = 0; i < record->count; i++) {
        const rt_event *e = &record->events[i];
        if (e->type == RT_EVENT_PROCESS) {
            if (!add_program(a, e)) return false;
            continue;
        }
        const size_t *index = rt_map_find(&a->by_process, e->proc);
        asker *who = index ? &a->list[*index] : NULL;
        if (!who && !(who = add_asker(a, e->proc, 0))) return false;
        if (e->type != RT_EVENT_ENV || !e->u.env.is_set) {
            who->series = NONE;
            continue;
        }
        if (who->series == NONE) who->series = i;
        lookups[i].first = who->series;
        lookups[i].owner = (size_t)(who - a->list);
        lookups[who->series].length++;
        who->found++;
    }
    return true;
}

static bool is_copy(const askers *a, const lookup *lookups, size_t i) {
    const asker *who = &a->list[lookups[i].owner];
    return lookups[lookups[i].first].length >= SHORTEST_COPY && who->given &&
           who->found >= who->given - who->given / 10;
}

static void collect(variables *v, const rt_record *record, bool all) {
    askers a;
    memset(&a, 0, sizeof a);
    lookup *lookups = record->count ? calloc(record->count, sizeof *lookups) : NULL;
    if (record->count && (!lookups || !find_series(record, &a, lookups))) v->failed = true;
    for (size_t i = 0; i < record->count && !v->failed; i++) {
        const rt_event *e = &record->events[i];
        if (e->type != RT_EVENT_ENV) continue;
        if (!all && e->u.env.is_set && is_copy(&a, lookups, i)) continue;
        add_variable(v, e->u.env.name, strlen(e->u.env.name), e->u.env.value, e->u.env.is_set);
    }
    free(lookups);
    free(a.list);
    rt_map_free(&a.by_process);
}

/* ---- Showing ---- */

#define COLUMNS 100
#define LINES 3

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
    rt_show_string(&text, rt_text_string(&raw));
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

/* Did the command itself get this variable? If not, one of its programs has set it. */
static bool was_given(const rt_record *record, const variable *v) {
    for (size_t i = 0; i < record->count; i++) {
        const rt_event *e = &record->events[i];
        if (e->type != RT_EVENT_PROCESS) continue;
        if (!e->u.process.env) return true; /* nobody knows */
        for (size_t k = 0; e->u.process.env[k]; k++) {
            const char *name = e->u.process.env[k];
            if (strncmp(name, v->name, v->length) != 0) continue;
            if (!name[v->length] || name[v->length] == '=') return true;
        }
        return false;
    }
    return true;
}

/*
 * A tool that asks for its settings is no news, and neither are those that it makes for itself,
 * as npm does by the dozen. But one that the user has set matters.
 */
static bool is_worth_showing(const rt_record *record, const variable *v, bool set) {
    if (v->value && set) return !(v->length == 4 && strncmp(v->name, "LANG", 4) == 0);
    rt_variable_class class = rt_classify_variable(v->name, v->length);
    return class == RT_VARIABLE_OWN ||
           (class == RT_VARIABLE_TOOL && set && was_given(record, v));
}

/* The ones with a value are worth it even if no lookup was seen, but LANG is everywhere. */
static void add_values(variables *v, const rt_record *record) {
    for (size_t i = 0; i < record->count && !v->failed; i++) {
        const rt_event *e = &record->events[i];
        if (e->type != RT_EVENT_PROCESS || !e->u.process.env) continue;
        for (size_t k = 0; e->u.process.env[k]; k++) {
            const char *name = e->u.process.env[k], *equals = strchr(name, '=');
            if (!equals || strncmp(name, "LANG=", 5) == 0) continue;
            add_variable(v, name, (size_t)(equals - name), equals + 1, true);
        }
    }
}

static void show_lookups(const rt_record *record, const variables *v, bool all, bool set,
                         rt_text *out, size_t *left_out) {
    name_list names = {out, set ? "set" : "not set", all ? RT_NO_LIMIT : LINES, 0, 0, 0};
    for (size_t i = 0; i < v->count; i++) {
        const variable *one = &v->list[i];
        if (set ? !one->set : !one->missing) continue;
        if (all || is_worth_showing(record, one, set)) {
            put_name(&names, one->name, one->length, set ? one->value : NULL);
        } else {
            ++*left_out;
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

void rt_variables_show(const rt_record *record, bool all, rt_text *out, size_t *left_out) {
    variables v;
    memset(&v, 0, sizeof v);
    *left_out = 0;
    collect(&v, record, all);
    if (!all) add_values(&v, record);
    show_lookups(record, &v, all, true, out, left_out);
    show_lookups(record, &v, all, false, out, left_out);
    if (all) show_starts(record, out);
    if (v.failed) out->failed = true;
    free(v.list);
    rt_map_free(&v.by_name);
}
