#include "variables.h"

#include "display.h"
#include "map.h"

#include <stdlib.h>
#include <string.h>

/* ---- Classes ---- */

typedef struct pattern {
    const char *name; /* with a `*` at the end all that start like this */
    rt_variable_class class;
} pattern;

static const pattern patterns[] = {
    /* The user and the computer */
    {"HOME", RT_VARIABLE_SYSTEM},       {"PATH", RT_VARIABLE_SYSTEM},
    {"PWD", RT_VARIABLE_SYSTEM},        {"OLDPWD", RT_VARIABLE_SYSTEM},
    {"USER", RT_VARIABLE_SYSTEM},       {"USERNAME", RT_VARIABLE_SYSTEM},
    {"LOGNAME", RT_VARIABLE_SYSTEM},    {"SHELL", RT_VARIABLE_SYSTEM},
    {"SHLVL", RT_VARIABLE_SYSTEM},      {"_", RT_VARIABLE_SYSTEM},
    {"TMPDIR", RT_VARIABLE_SYSTEM},     {"TMP", RT_VARIABLE_SYSTEM},
    {"TEMP", RT_VARIABLE_SYSTEM},       {"HOSTNAME", RT_VARIABLE_SYSTEM},
    {"MAIL", RT_VARIABLE_SYSTEM},       {"TERM*", RT_VARIABLE_SYSTEM},
    {"COLORTERM", RT_VARIABLE_SYSTEM},  {"COLORFGBG", RT_VARIABLE_SYSTEM},
    {"COLUMNS", RT_VARIABLE_SYSTEM},    {"LINES", RT_VARIABLE_SYSTEM},
    {"DISPLAY", RT_VARIABLE_SYSTEM},    {"WAYLAND_*", RT_VARIABLE_SYSTEM},
    {"XDG_*", RT_VARIABLE_SYSTEM},      {"DBUS_*", RT_VARIABLE_SYSTEM},
    {"SSH_*", RT_VARIABLE_SYSTEM},      {"TMUX*", RT_VARIABLE_SYSTEM},
    {"STY", RT_VARIABLE_SYSTEM},        {"WT_SESSION", RT_VARIABLE_SYSTEM},
    {"MSYSTEM", RT_VARIABLE_SYSTEM},    {"ITERM_*", RT_VARIABLE_SYSTEM},
    /* Libraries of the system */
    {"LANG", RT_VARIABLE_SYSTEM},       {"LANGUAGE", RT_VARIABLE_SYSTEM},
    {"LC_*", RT_VARIABLE_SYSTEM},       {"TZ", RT_VARIABLE_SYSTEM},
    {"TZDIR", RT_VARIABLE_SYSTEM},      {"LD_*", RT_VARIABLE_SYSTEM},
    {"DYLD_*", RT_VARIABLE_SYSTEM},     {"MALLOC*", RT_VARIABLE_SYSTEM},
    {"Malloc*", RT_VARIABLE_SYSTEM},    {"GLIBC_*", RT_VARIABLE_SYSTEM},
    {"GCONV_PATH", RT_VARIABLE_SYSTEM}, {"NLSPATH", RT_VARIABLE_SYSTEM},
    {"LOCPATH", RT_VARIABLE_SYSTEM},    {"LOCALDOMAIN", RT_VARIABLE_SYSTEM},
    {"RES_*", RT_VARIABLE_SYSTEM},      {"RESOLV_*", RT_VARIABLE_SYSTEM},
    {"HOSTALIASES", RT_VARIABLE_SYSTEM}, {"POSIXLY_CORRECT", RT_VARIABLE_SYSTEM},
    {"CMD_ENV", RT_VARIABLE_SYSTEM},    {"COMMAND_MODE", RT_VARIABLE_SYSTEM},
    {"__*", RT_VARIABLE_SYSTEM},        {"XPC_*", RT_VARIABLE_SYSTEM},
    {"OS_ACTIVITY*", RT_VARIABLE_SYSTEM}, {"OBJC_*", RT_VARIABLE_SYSTEM},
    {"CFNETWORK_*", RT_VARIABLE_SYSTEM}, {"CF*", RT_VARIABLE_SYSTEM},
    {"NS*", RT_VARIABLE_SYSTEM},        {"LIBDISPATCH_*", RT_VARIABLE_SYSTEM},
    {"LIBXPC_*", RT_VARIABLE_SYSTEM},   {"PTHREAD_*", RT_VARIABLE_SYSTEM},
    {"ASL_*", RT_VARIABLE_SYSTEM},      {"COREFOUNDATION_*", RT_VARIABLE_SYSTEM},
    {"SECURITYSESSIONID", RT_VARIABLE_SYSTEM},
    /* Libraries of macOS */
    {"TZFILE", RT_VARIABLE_SYSTEM}, {"NEXT_ROOT", RT_VARIABLE_SYSTEM},
    {"APPLE_FRAMEWORKS_ROOT", RT_VARIABLE_SYSTEM}, {"IPHONE_SIMULATOR_ROOT", RT_VARIABLE_SYSTEM},
    {"SYSINFO_CONF_ENABLE", RT_VARIABLE_SYSTEM}, {"XBS_DISABLE_LIBINFO", RT_VARIABLE_SYSTEM},
    {"FEATUREFLAGS_*", RT_VARIABLE_SYSTEM}, {"OSLogRateLimit", RT_VARIABLE_SYSTEM},
    {"OS_LOG_*", RT_VARIABLE_SYSTEM}, {"ACTIVITY_LOG_STDERR", RT_VARIABLE_SYSTEM},
    {"LIBTRACE_*", RT_VARIABLE_SYSTEM}, {"OAKeepAllocationStatistics", RT_VARIABLE_SYSTEM},
    {"CLASSIC_SUFFIX", RT_VARIABLE_SYSTEM}, {"SCD_SERVER", RT_VARIABLE_SYSTEM},
    {"SCDontUseServer", RT_VARIABLE_SYSTEM}, {"LSD_SERVICE_BASE", RT_VARIABLE_SYSTEM},
    {"LS_IN_PROCESS_*", RT_VARIABLE_SYSTEM}, {"LS_NO_*", RT_VARIABLE_SYSTEM},
    {"LS_PROCESS_WILL_BE_SANDBOXED", RT_VARIABLE_SYSTEM}, {"ICU_*", RT_VARIABLE_SYSTEM},
    {"CHARSETALIASDIR", RT_VARIABLE_SYSTEM}, {"PATH_I18NMODULE", RT_VARIABLE_SYSTEM},
    {"ICONV_*", RT_VARIABLE_SYSTEM},
    /* Windows */
    {"ALLUSERSPROFILE", RT_VARIABLE_SYSTEM}, {"APPDATA", RT_VARIABLE_SYSTEM},
    {"LOCALAPPDATA", RT_VARIABLE_SYSTEM}, {"COMMONPROGRAM*", RT_VARIABLE_SYSTEM},
    {"COMPUTERNAME", RT_VARIABLE_SYSTEM}, {"COMSPEC", RT_VARIABLE_SYSTEM},
    {"DRIVERDATA", RT_VARIABLE_SYSTEM}, {"HOMEDRIVE", RT_VARIABLE_SYSTEM},
    {"HOMEPATH", RT_VARIABLE_SYSTEM},   {"LOGONSERVER", RT_VARIABLE_SYSTEM},
    {"NUMBER_OF_PROCESSORS", RT_VARIABLE_SYSTEM}, {"OS", RT_VARIABLE_SYSTEM},
    {"PATHEXT", RT_VARIABLE_SYSTEM},    {"PROCESSOR_*", RT_VARIABLE_SYSTEM},
    {"PROGRAMDATA", RT_VARIABLE_SYSTEM}, {"PROGRAMFILES*", RT_VARIABLE_SYSTEM},
    {"PROGRAMW6432", RT_VARIABLE_SYSTEM}, {"PROMPT", RT_VARIABLE_SYSTEM},
    {"PSMODULEPATH", RT_VARIABLE_SYSTEM}, {"PUBLIC", RT_VARIABLE_SYSTEM},
    {"SESSIONNAME", RT_VARIABLE_SYSTEM}, {"SYSTEMDRIVE", RT_VARIABLE_SYSTEM},
    {"SYSTEMROOT", RT_VARIABLE_SYSTEM}, {"USERDOMAIN*", RT_VARIABLE_SYSTEM},
    {"USERPROFILE", RT_VARIABLE_SYSTEM}, {"WINDIR", RT_VARIABLE_SYSTEM},
    /* Tools */
    {"NODE_ENV", RT_VARIABLE_OWN},      {"NODE*", RT_VARIABLE_TOOL},
    {"npm_*", RT_VARIABLE_TOOL},        {"NPM_*", RT_VARIABLE_TOOL},
    {"UV_*", RT_VARIABLE_TOOL},         {"SSL_CERT_*", RT_VARIABLE_TOOL},
    {"OPENSSL_*", RT_VARIABLE_TOOL},    {"GIT_*", RT_VARIABLE_TOOL},
    {"PYTHON*", RT_VARIABLE_TOOL},      {"PIP_*", RT_VARIABLE_TOOL},
    {"VIRTUAL_ENV", RT_VARIABLE_TOOL},  {"RUBY*", RT_VARIABLE_TOOL},
    {"GEM_*", RT_VARIABLE_TOOL},        {"BUNDLE_*", RT_VARIABLE_TOOL},
    {"PERL*", RT_VARIABLE_TOOL},        {"JAVA_*", RT_VARIABLE_TOOL},
    {"JDK_*", RT_VARIABLE_TOOL},        {"CLASSPATH", RT_VARIABLE_TOOL},
    {"GO*", RT_VARIABLE_TOOL},          {"CGO_*", RT_VARIABLE_TOOL},
    {"CARGO*", RT_VARIABLE_TOOL},       {"RUST*", RT_VARIABLE_TOOL},
    {"CC", RT_VARIABLE_TOOL},           {"CXX", RT_VARIABLE_TOOL},
    {"CFLAGS", RT_VARIABLE_TOOL},       {"CXXFLAGS", RT_VARIABLE_TOOL},
    {"CPPFLAGS", RT_VARIABLE_TOOL},     {"LDFLAGS", RT_VARIABLE_TOOL},
    {"CPATH", RT_VARIABLE_TOOL},        {"LIBRARY_PATH", RT_VARIABLE_TOOL},
    {"MAKE*", RT_VARIABLE_TOOL},        {"MFLAGS", RT_VARIABLE_TOOL},
    {"CMAKE_*", RT_VARIABLE_TOOL},      {"SDKROOT", RT_VARIABLE_TOOL},
    {"DEVELOPER_DIR", RT_VARIABLE_TOOL}, {"MACOSX_DEPLOYMENT_TARGET", RT_VARIABLE_TOOL},
    {"XCODE_*", RT_VARIABLE_TOOL},      {"HOMEBREW_*", RT_VARIABLE_TOOL},
    {"CURL_*", RT_VARIABLE_TOOL},       {"NETRC", RT_VARIABLE_TOOL},
    {"HTTP_PROXY", RT_VARIABLE_TOOL},   {"HTTPS_PROXY", RT_VARIABLE_TOOL},
    {"ALL_PROXY", RT_VARIABLE_TOOL},    {"NO_PROXY", RT_VARIABLE_TOOL},
    {"http_proxy", RT_VARIABLE_TOOL},   {"https_proxy", RT_VARIABLE_TOOL},
    {"all_proxy", RT_VARIABLE_TOOL},    {"no_proxy", RT_VARIABLE_TOOL},
    {"EDITOR", RT_VARIABLE_TOOL},       {"VISUAL", RT_VARIABLE_TOOL},
    {"PAGER", RT_VARIABLE_TOOL},        {"LESS*", RT_VARIABLE_TOOL},
    {"MORE", RT_VARIABLE_TOOL},         {"LV", RT_VARIABLE_TOOL},
    {"BROWSER", RT_VARIABLE_TOOL},      {"NO_COLOR", RT_VARIABLE_TOOL},
    {"FORCE_COLOR", RT_VARIABLE_TOOL},  {"CLICOLOR*", RT_VARIABLE_TOOL},
    {"LS_COLORS", RT_VARIABLE_TOOL},    {"LSCOLORS", RT_VARIABLE_TOOL},
    {"BLOCKSIZE", RT_VARIABLE_TOOL},    {"BLOCK_SIZE", RT_VARIABLE_TOOL},
    {"GREP_*", RT_VARIABLE_TOOL},       {"BASH*", RT_VARIABLE_TOOL},
    {"ZDOTDIR", RT_VARIABLE_TOOL},      {"HIST*", RT_VARIABLE_TOOL},
    {"ENV", RT_VARIABLE_TOOL},          {"IFS", RT_VARIABLE_TOOL},
    {"CDPATH", RT_VARIABLE_TOOL},       {"GCM_*", RT_VARIABLE_TOOL},
    {"DOCKER_*", RT_VARIABLE_TOOL},     {"GNUPGHOME", RT_VARIABLE_TOOL},
    {"DOTNET_*", RT_VARIABLE_TOOL},     {"COMPLUS_*", RT_VARIABLE_TOOL},
    {"COREHOST_*", RT_VARIABLE_TOOL},   {"ELECTRON_*", RT_VARIABLE_TOOL},
    {"DEBUG_FD", RT_VARIABLE_TOOL},     {"SOURCE_DATE_EPOCH", RT_VARIABLE_TOOL},
    {"ASAN_*", RT_VARIABLE_TOOL},       {"UBSAN_*", RT_VARIABLE_TOOL},
};

static bool matches(const char *wanted, const char *name, size_t length) {
    size_t n = strlen(wanted);
    if (wanted[n - 1] == '*') return length >= n - 1 && strncmp(name, wanted, n - 1) == 0;
    return length == n && strncmp(name, wanted, n) == 0;
}

/* The first pattern that fits decides. */
rt_variable_class rt_classify_variable(const char *name, size_t length) {
    for (size_t i = 0; i < sizeof patterns / sizeof *patterns; i++) {
        if (matches(patterns[i].name, name, length)) return patterns[i].class;
    }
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

static void collect(variables *v, const rt_record *record) {
    for (size_t i = 0; i < record->count && !v->failed; i++) {
        const rt_event *e = &record->events[i];
        if (e->type != RT_EVENT_ENV) continue;
        add_variable(v, e->u.env.name, strlen(e->u.env.name), e->u.env.value, e->u.env.is_set);
    }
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

/* A tool that asks for its own settings is no news, but if there is one, it matters. */
static bool is_worth_showing(const variable *v, bool set) {
    if (v->value && set) return !(v->length == 4 && strncmp(v->name, "LANG", 4) == 0);
    rt_variable_class class = rt_classify_variable(v->name, v->length);
    return class == RT_VARIABLE_OWN || (class == RT_VARIABLE_TOOL && set);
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

static void show_lookups(const variables *v, bool all, bool set, rt_text *out, size_t *left_out) {
    name_list names = {out, set ? "set" : "not set", all ? RT_NO_LIMIT : LINES, 0, 0, 0};
    for (size_t i = 0; i < v->count; i++) {
        const variable *one = &v->list[i];
        if (set ? !one->set : !one->missing) continue;
        if (all || is_worth_showing(one, set)) {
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
    collect(&v, record);
    if (!all) add_values(&v, record);
    show_lookups(&v, all, true, out, left_out);
    show_lookups(&v, all, false, out, left_out);
    if (all) show_starts(record, out);
    if (v.failed) out->failed = true;
    free(v.list);
    rt_map_free(&v.by_name);
}
