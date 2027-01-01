/*
 * Compares a record with what a probe is known to do.
 *
 * usage: check [options] <record> <expectation>
 *
 *   --work DIR   directory the command ran in
 *   --home DIR   home directory of the command
 *   --tmp DIR    temporary directory of the command
 *   --bin DIR    directory of the probes
 *   --forbid DIR directory that must not appear at all, may be repeated
 *   --clean OS   the record was written by the runtell program on this system, so
 *                paths, process numbers and the header must be as in docs/format.md.
 *                Without it, the record holds raw events from tests/tools/observe.c.
 *
 * Exit codes: 0 the record is as expected, 1 it is not, 2 the check itself failed.
 *
 * An expectation has one statement per line:
 *
 *   main runs read-file              the command itself; the first statement
 *   main read ok a.txt               any operation and result from docs/format.md
 *   main rename ok a.txt -> b.txt
 *   main starts child write-file     introduces the name "child" for a process
 *   main starts child x argv 1 "a b" arguments, compared if the record has them
 *   main starts child x needs-argv 1 the same, but the record must have them
 *   main becomes other               replaces itself with another program (exec)
 *   main exits 3                     every named process must exit; 0 if not stated
 *   main exits signal SIGKILL
 *   main connect ok tcp 127.0.0.1 80 any operation, result and protocol; * is any port
 *   main listen ok unix a.sock
 *   main resolve ok localhost        and perhaps an address that must be among the results
 *   main looks-up NAME set           an environment variable, or "unset"
 *   main has NAME                    it was started with this variable, or lacks it. With
 *   main lacks NAME=value            a value if the record has it
 *   any read ok a.txt                "any" is some process, no matter which
 *   any runs x                       some process runs this program
 *
 * and before a statement
 *
 *   then    it happened after everything the previous statement describes
 *   may     it may happen any number of times, or not at all
 *   never   it must not happen
 *   @linux, @macos, @windows, @unix: only on this system
 *
 * Paths are relative to the working directory or start with ~/, $TMP/ or $BIN/.
 * In arguments, $PROJECT, ~/ and $TMP stand for these directories as well.
 * Programs are names of probes, or ? for any program. ? also stands for any
 * operation or result, a * at the end of a path for any rest, and {0-9} repeats the
 * statement for every number, the same one if the same range is there twice. Names in
 * "quotes" are taken literally and may use \" \\ \n \t and \x41.
 *
 * Whatever happens in the working, home and temporary directory, every started
 * program, every use of the network and every gap must be expected. That a variable was
 * looked up need not be: libraries do that all the time. Two lines relax this:
 *
 *   others allowed    more events and programs than those described are fine
 *   gaps allowed      an expected event may be missing if a gap admits it
 *
 * Neither line allows Runtell's own paths or private environment variables.
 * Lines that start with "given" or "needs" are for run.cmake and ignored here.
 */
#include "runtell/record.h"

#include "arena.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NONE ((size_t)-1)
#define ANY (-1)
#define MAX_SHOWN 25

#ifdef _WIN32
#define SYSTEM "windows"
#define ON_WINDOWS true
#else
#define ON_WINDOWS false
#ifdef __APPLE__
#define SYSTEM "macos"
#else
#define SYSTEM "linux"
#endif
#endif

/* ---- Things that end the program ---- */

static void die(const char *format, ...) {
    va_list args;
    va_start(args, format);
    fputs("check: ", stderr);
    vfprintf(stderr, format, args);
    fputc('\n', stderr);
    va_end(args);
    exit(2);
}

/* Never freed: the program checks one record and ends. */
static rt_arena memory;

static void *allocate(size_t count, size_t size) {
    void *p = rt_arena_alloc(&memory, count * size);
    if (!p) die("out of memory");
    return memset(p, 0, count * size);
}

static char *copy_text(const char *text, size_t length) {
    char *copy = allocate(length + 1, 1);
    memcpy(copy, text, length);
    return copy;
}

/* ---- Paths ---- */

typedef enum root { ROOT_WORK, ROOT_HOME, ROOT_TMP, ROOT_BIN, ROOT_OTHER } root;

/* In every root but ROOT_OTHER, `rest` is relative and "" is the root itself. */
typedef struct place {
    root root;
    const char *rest;
} place;

static const char *const root_prefix[] = {"", "~", "$TMP", "$BIN", ""};
static const char *root_directory[ROOT_OTHER]; /* cleaned, or NULL if not given */
static const char *forbidden[8];
static size_t forbidden_count;
static const char *clean_os; /* NULL for raw events */
static bool windows_paths = ON_WINDOWS; /* raw events come from this host */

static bool same_char(char a, char b) {
    if (windows_paths) return tolower((unsigned char)a) == tolower((unsigned char)b);
    return a == b;
}

/* If `path` is `directory` or inside it, returns the part after it, else NULL. */
static const char *inside(const char *path, const char *directory) {
    while (*directory) {
        if (!same_char(*path, *directory)) return NULL;
        path++;
        directory++;
    }
    if (*path == '/') return path + 1;
    return *path ? NULL : path;
}

/* Either can be NULL. */
static bool is_same(const char *a, const char *b) {
    return a && b ? strcmp(a, b) == 0 : a == b;
}

static bool is_absolute(const char *path) {
    if (path[0] == '/') return true;
    return isalpha((unsigned char)path[0]) && path[1] == ':' && path[2] == '/';
}

/* Removes "//", "/./", "/../" and a slash at the end of an absolute path. */
static char *resolve(const char *path) {
    char *out = allocate(strlen(path) + 2, 1);
    size_t n = 0, root_length = path[0] == '/' ? 0 : 2; /* "/" or "C:/" */
    memcpy(out, path, root_length);
    n = root_length;
    path += root_length;
    while (*path) {
        size_t length = strcspn(path, "/");
        if (length == 2 && path[0] == '.' && path[1] == '.') {
            while (n > root_length && out[n - 1] != '/') n--;
            if (n > root_length) n--;
        } else if (length > 0 && !(length == 1 && path[0] == '.')) {
            out[n++] = '/';
            memcpy(out + n, path, length);
            n += length;
        }
        path += length;
        if (*path == '/') path++;
    }
    if (n == root_length) out[n++] = '/';
    out[n] = '\0';
    return out;
}

/* Windows programs may name a file as \\?\C:\a.txt; the observer may pass that on. */
static const char *with_slashes(const char *path) {
    if (!ON_WINDOWS) return path;
    char *copy = copy_text(path, strlen(path));
    for (char *p = copy; *p; p++) {
        if (*p == '\\') *p = '/';
    }
    if (strncmp(copy, "//?/", 4) == 0 || strncmp(copy, "/?\?/", 4) == 0) return copy + 4;
    return copy;
}

static place find_root(const char *absolute) {
    place p = {ROOT_OTHER, absolute};
    size_t longest = 0;
    for (int r = 0; r < ROOT_OTHER; r++) {
        const char *rest = root_directory[r] ? inside(absolute, root_directory[r]) : NULL;
        if (rest && strlen(root_directory[r]) > longest) {
            longest = strlen(root_directory[r]);
            p.root = (root)r;
            p.rest = rest;
        }
    }
    return p;
}

/* Raw events and cleaned records can spell the same Mac directory differently. */
static const char *without_private(const char *path) {
    if (strcmp(clean_os ? clean_os : SYSTEM, "macos") == 0 &&
        (inside(path, "/private/var") || inside(path, "/private/tmp"))) {
        return path + strlen("/private");
    }
    return path;
}

/* For a shortened path, compare relative to its root without rebuilding the full path. */
static bool is_forbidden(const char *path, const char *base) {
    if (base) base = without_private(base);
    else path = without_private(path);
    for (size_t i = 0; i < forbidden_count; i++) {
        const char *dir = without_private(forbidden[i]);
        if (base) {
            if (inside(base, dir)) return true;
            dir = inside(dir, base);
        }
        if (dir && inside(path, dir)) return true;
    }
    return false;
}

/* Unlike observe, the CLI chooses a fresh name in $TMP and removes it before we run. */
static bool is_session(const char *rest) {
    const char *name = rest;
    for (const char *p = "runtell-"; *p; p++, name++) {
        if (!same_char(*name, *p)) return false;
    }
    size_t n = strcspn(name, "/");
    if (windows_paths) {
        const char *hex = "0123456789abcdefABCDEF";
        size_t pid = strspn(name, hex);
        if (!pid || pid > 8 || name[pid] != '-') return false;
        size_t ticks = strspn(name + pid + 1, hex);
        return ticks && ticks <= 16 && pid + 1 + ticks == n;
    }
    if (n != 6) return false;
    for (size_t i = 0; i < n; i++) {
        if (!isalnum((unsigned char)name[i])) return false;
    }
    return true;
}

/* ---- Printing ---- */

static size_t utf8_length(const unsigned char *s) {
    size_t length = s[0] < 0x80 ? 1 : s[0] >= 0xf0 ? 4 : s[0] >= 0xe0 ? 3 : 2;
    if (s[0] >= 0x80 && (s[0] < 0xc2 || s[0] > 0xf4)) return 0;
    for (size_t i = 1; i < length; i++) {
        if ((s[i] & 0xc0) != 0x80) return 0;
    }
    return length;
}

/* Prints a name the way an expectation would have it. */
static void put_name(const char *prefix, const char *name) {
    const unsigned char *s = (const unsigned char *)name;
    bool plain = *prefix || *name;
    for (const unsigned char *p = s; *p; p++) {
        if (!isalnum(*p) && !strchr("_-./+:@~$", *p)) plain = false;
    }
    if (plain) {
        printf("%s%s", prefix, name);
        return;
    }
    printf("\"%s", prefix);
    while (*s) {
        size_t length = utf8_length(s);
        if (*s == '"' || *s == '\\') printf("\\%c", *s);
        else if (*s == '\n') printf("\\n");
        else if (*s == '\t') printf("\\t");
        else if (*s < 0x20 || *s == 0x7f || length == 0) printf("\\x%02x", *s);
        else printf("%.*s", (int)length, (const char *)s);
        s += length ? length : 1;
    }
    putchar('"');
}

static void put_place(place p) {
    char prefix[8];
    if (p.root == ROOT_WORK) {
        put_name("", *p.rest ? p.rest : ".");
        return;
    }
    snprintf(prefix, sizeof prefix, "%s%s", root_prefix[p.root],
             p.root != ROOT_OTHER && *p.rest ? "/" : "");
    put_name(prefix, p.rest);
}

/* ---- The record ---- */

typedef struct seen_event {
    const rt_event *event;
    size_t process;
    place path, to;
    bool own;       /* in a directory that belongs to the test */
    bool used;      /* described by a statement */
    size_t next;    /* the next event with the same hash */
} seen_event;

/* One process of the system. A process id that is used again is another process. */
typedef struct seen_process {
    uint64_t proc;
    size_t parent; /* NONE for the command itself or if unknown */
    size_t start;  /* first PROCESS event, NONE if there was none */
    size_t exit;   /* EXIT event, NONE if there was none */
    const char *label;
} seen_process;

static const char *record_name, *expectation_name;
static rt_record record;
static seen_event *events;
static seen_process *processes;
static size_t process_count;
static size_t *hash_heads;
static size_t hash_size;

static size_t problems;

/* Starts a line about a problem. The caller prints the rest and the newline. */
static void problem(const char *kind) {
    if (problems++ == 0) {
        printf("%s is not as described in %s\n", record_name, expectation_name);
    }
    printf("  %-20s ", kind);
}

static void put_process(size_t p) {
    if (p == NONE) printf("?");
    else if (processes[p].label) printf("%s", processes[p].label);
    else printf("#%llu", (unsigned long long)processes[p].proc);
}

static void put_arguments(const char *const *argv) {
    if (!argv) return;
    printf(" argv");
    for (size_t i = 1; argv[0] && argv[i]; i++) {
        putchar(' ');
        put_name("", argv[i]);
    }
}

static void put_event(size_t index) {
    const seen_event *s = &events[index];
    const rt_event *e = s->event;
    if (e->type == RT_EVENT_PROCESS && processes[s->process].start == index) {
        size_t parent = processes[s->process].parent;
        if (e->u.process.parent == 0) {
            put_process(s->process);
            printf(" runs ");
        } else {
            if (parent == NONE) printf("#%llu", (unsigned long long)e->u.process.parent);
            else put_process(parent);
            printf(" starts ");
            put_process(s->process);
            putchar(' ');
        }
        put_place(s->path);
        put_arguments(e->u.process.argv);
        return;
    }
    put_process(s->process);
    putchar(' ');
    switch (e->type) {
    case RT_EVENT_PROCESS:
        printf("becomes ");
        put_place(s->path);
        put_arguments(e->u.process.argv);
        break;
    case RT_EVENT_EXIT:
        if (e->u.exit.signal) printf("exits signal %s", e->u.exit.signal);
        else printf("exits %lld", (long long)e->u.exit.code);
        break;
    case RT_EVENT_FILE:
        printf("%s %s ", rt_file_op_name(e->u.file.op), rt_result_name(e->u.file.result));
        put_place(s->path);
        if (e->u.file.to) {
            printf(" -> ");
            put_place(s->to);
        }
        break;
    case RT_EVENT_GAP:
        printf("has a gap: %s, lost", rt_gap_reason_name(e->u.gap.reason));
        for (unsigned bit = 1; bit <= RT_LOST_ARGUMENTS; bit <<= 1) {
            if (e->u.gap.lost & bit) printf(" %s", rt_lost_name((rt_lost)bit));
        }
        if (e->u.gap.what) {
            printf(" of ");
            put_name("", e->u.gap.what);
        }
        break;
    case RT_EVENT_NET:
        printf("%s %s ", rt_net_op_name(e->u.net.op), rt_result_name(e->u.net.result));
        if (e->u.net.op == RT_NET_RESOLVE) {
            put_name("", e->u.net.host);
            for (size_t i = 0; e->u.net.addrs && e->u.net.addrs[i]; i++) {
                putchar(' ');
                put_name("", e->u.net.addrs[i]);
            }
        } else {
            printf("%s ", rt_net_proto_name(e->u.net.proto));
            if (e->u.net.proto == RT_PROTO_UNIX && e->u.net.addr) put_place(s->path);
            else put_name("", e->u.net.addr ? e->u.net.addr : "?");
            if (e->u.net.port) printf(" %d", e->u.net.port);
        }
        break;
    default:
        printf("looks-up ");
        put_name("", e->u.env.name);
        printf(e->u.env.is_set ? " set" : " unset");
    }
}

static void event_problem(const char *kind, size_t index) {
    problem(kind);
    put_event(index);
    printf("   (line %zu)\n", index + 2);
}

static size_t labelled(const char *label) {
    for (size_t i = 0; i < process_count; i++) {
        if (processes[i].label && strcmp(processes[i].label, label) == 0) return i;
    }
    return NONE;
}

static void check_arguments_are_clean(const char *const *argv) {
    for (size_t i = 0; argv && argv[i]; i++) {
        for (int r = 0; r < ROOT_BIN; r++) {
            if (!root_directory[r] || !strstr(argv[i], root_directory[r])) continue;
            problem("path not shortened:");
            printf("%s in the arguments\n", argv[i]);
        }
    }
}

static void check_header(void) {
    const rt_header *h = &record.header;
    if (strcmp(h->os, clean_os) != 0) {
        problem("wrong header:");
        printf("os is %s, not %s\n", h->os, clean_os);
    }
    if (strcmp(h->arch, "arm64") != 0 && strcmp(h->arch, "x86_64") != 0) {
        problem("wrong header:");
        printf("arch is %s\n", h->arch);
    }
    check_arguments_are_clean(h->argv);
    if (strcmp(h->cwd, "$PROJECT") != 0) {
        problem("wrong header:");
        printf("cwd is %s, not $PROJECT\n", h->cwd);
    }
    static const char pattern[] = "0000-00-00T00:00:00Z";
    bool good = strlen(h->started) == sizeof pattern - 1;
    for (size_t i = 0; good && pattern[i]; i++) {
        good = pattern[i] == '0' ? isdigit((unsigned char)h->started[i]) != 0
                                 : pattern[i] == h->started[i];
    }
    if (!good) {
        problem("wrong header:");
        printf("started is %s, not like 2026-12-25T09:00:00Z\n", h->started);
    }
}

/* On macOS records have /tmp and /var, but the build has its real path in /private. */
static place find_clean_root(const char *path) {
    place p = find_root(path);
    if (p.root != ROOT_OTHER || strcmp(clean_os, "macos") != 0) return p;
    size_t size = strlen("/private") + strlen(path) + 1;
    char *real = allocate(size, 1);
    snprintf(real, size, "/private%s", path);
    place q = find_root(real);
    return q.root == ROOT_BIN ? q : p;
}

static void report_own(const char *name, size_t line) {
    if (problems >= MAX_SHOWN) {
        problems++;
        return;
    }
    problem("Runtell's own:");
    put_name("", name);
    printf("   (line %zu)\n", line);
}

/* LD_PRELOAD and DYLD_INSERT_LIBRARIES also belong to ordinary programs. */
static void check_variable(const char *entry, size_t line) {
    static const char *const names[] = {"DYLD_RUNTELL", "DYLD_RUNTELL_PROGRAM",
                                       "DYLD_RUNTELL_SCRIPT"};
    size_t length = strcspn(entry, "=");
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
        if (strlen(names[i]) == length && strncmp(entry, names[i], length) == 0) {
            report_own(names[i], line);
        }
    }
}

/* Turns a path of the record into a place and complains if its form is wrong. */
static place read_path(const char *path, size_t line) {
    if (clean_os) {
        static const struct {
            const char *name;
            root root;
        } names[] = {{"$PROJECT", ROOT_WORK}, {"~", ROOT_HOME}, {"$TMP", ROOT_TMP}};
        for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
            size_t length = strlen(names[i].name);
            if (strncmp(path, names[i].name, length) == 0 &&
                (path[length] == '/' || !path[length])) {
                char *resolved = resolve(path[length] ? path + length : "/");
                if (path[length] && strcmp(resolved, path + length) != 0) {
                    problem("unclean path:");
                    printf("%s\n", path);
                }
                place p = {names[i].root, resolved + 1};
                const char *base = root_directory[p.root];
                if ((p.root == ROOT_TMP && is_session(p.rest)) ||
                    (base && is_forbidden(p.rest, base))) {
                    report_own(path, line);
                }
                return p;
            }
        }
    } else {
        path = with_slashes(path);
    }
    if (!is_absolute(path)) {
        problem("not absolute:");
        printf("%s\n", path);
        place p = {ROOT_OTHER, path};
        return p;
    }
    const char *resolved = resolve(path);
    place p = clean_os ? find_clean_root(resolved) : find_root(resolved);
    if (is_forbidden(resolved, NULL)) report_own(path, line);
    if (clean_os && p.root < ROOT_BIN) {
        problem("path not shortened:");
        printf("%s\n", path);
    } else if (clean_os && (strcmp(resolved, path) != 0 ||
                            (path[1] == ':' && !isupper((unsigned char)path[0])))) {
        problem("unclean path:");
        printf("%s\n", path);
    }
    return p;
}

static size_t hash_place(place p) {
    size_t hash = 5381 + (size_t)p.root;
    for (const char *c = p.rest; *c; c++) {
        unsigned char byte = (unsigned char)*c;
        hash = hash * 33 + (windows_paths ? (size_t)tolower(byte) : byte);
    }
    return hash & (hash_size - 1);
}

static size_t live_process(uint64_t proc) {
    for (size_t i = process_count; i-- > 0;) {
        if (processes[i].proc == proc) return i;
    }
    return NONE;
}

static size_t new_process(uint64_t proc) {
    seen_process p = {proc, NONE, NONE, NONE, NULL};
    uint64_t highest = 0;
    for (size_t i = 0; i < process_count; i++) {
        if (processes[i].proc > highest) highest = processes[i].proc;
    }
    if (clean_os && proc != highest + 1) {
        problem("wrong number:");
        printf("process %llu appears after %llu\n", (unsigned long long)proc,
               (unsigned long long)highest);
    }
    processes[process_count] = p;
    return process_count++;
}

/* Finds out which process every event belongs to and checks what holds for any record. */
static void read_events(void) {
    uint64_t time = 0;
    bool out_of_order = false;
    hash_size = 1024;
    while (hash_size < record.count * 2) hash_size *= 2;
    hash_heads = allocate(hash_size, sizeof *hash_heads);
    for (size_t i = 0; i < hash_size; i++) hash_heads[i] = NONE;
    events = allocate(record.count, sizeof *events);
    processes = allocate(record.count, sizeof *processes);

    for (size_t i = 0; i < record.count; i++) {
        const rt_event *e = &record.events[i];
        seen_event *s = &events[i];
        size_t p = live_process(e->proc);
        bool ended = p != NONE && processes[p].exit != NONE;
        s->event = e;
        s->next = NONE;
        if (e->type == RT_EVENT_PROCESS) {
            if (p == NONE || ended) {
                p = new_process(e->proc);
                processes[p].start = i;
                if (e->u.process.parent) {
                    processes[p].parent = live_process(e->u.process.parent);
                    if (processes[p].parent == p) processes[p].parent = NONE;
                }
            }
            s->path = read_path(e->u.process.path, i + 2);
            if (e->u.process.script) read_path(e->u.process.script, i + 2);
            const char *const *env = e->u.process.env;
            for (size_t j = 0; env && env[j]; j++) check_variable(env[j], i + 2);
            if (clean_os) check_arguments_are_clean(e->u.process.argv);
            s->process = p;
            if (processes[p].start == i && e->u.process.parent == 0) {
                if (labelled("main") == NONE) processes[p].label = "main";
                else event_problem("second command:", i);
            }
        } else if (p == NONE) {
            p = new_process(e->proc);
            problem("unknown process:");
            printf("%llu has events but was never reported as started   (line %zu)\n",
                   (unsigned long long)e->proc, i + 2);
        }
        s->process = p;
        if (e->type == RT_EVENT_FILE) {
            s->path = read_path(e->u.file.path, i + 2);
            s->own = s->path.root < ROOT_BIN;
            if (e->u.file.to) {
                s->to = read_path(e->u.file.to, i + 2);
                s->own = s->own || s->to.root < ROOT_BIN;
            }
        }
        if (e->type == RT_EVENT_NET && e->u.net.proto == RT_PROTO_UNIX && e->u.net.addr &&
            e->u.net.addr[0] != '@') {
            s->path = read_path(e->u.net.addr, i + 2);
        }
        if (e->type == RT_EVENT_ENV) check_variable(e->u.env.name, i + 2);
        if (e->type == RT_EVENT_GAP && e->u.gap.what) {
            const char *what = e->u.gap.what;
            if (is_absolute(with_slashes(what)) || (clean_os && (*what == '$' || *what == '~'))) {
                read_path(what, i + 2);
            }
        }
        if (e->type != RT_EVENT_PROCESS && ended) event_problem("after its exit:", i);
        if (e->type == RT_EVENT_EXIT && !ended) processes[p].exit = i;
        if (e->time_us < time && !out_of_order) {
            event_problem("not in time order:", i);
            out_of_order = true;
        }
        time = e->time_us;
    }
    /* Backwards, so that each list starts with the earliest event. */
    for (size_t i = record.count; i-- > 0;) {
        if (events[i].event->type != RT_EVENT_FILE) continue;
        size_t *head = &hash_heads[hash_place(events[i].path)];
        events[i].next = *head;
        *head = i;
    }
}

/* ---- Statements ---- */

typedef enum mood { MUST, MAY, NEVER } mood;
typedef enum verb {
    VERB_FILE,
    VERB_RUNS,
    VERB_STARTS,
    VERB_BECOMES,
    VERB_EXITS,
    VERB_NET,
    VERB_LOOKS_UP,
    VERB_HAS /* not an event, but true from the start of the process */
} verb;

typedef struct statement {
    int line;
    const char *text;
    mood mood;
    bool then;
    const char *who; /* NULL for any */
    verb verb;

    int op, result; /* ANY for ? */
    place path, to;
    bool is_prefix; /* the path ended in * */

    const char *label;       /* VERB_STARTS */
    const char *program;     /* NULL for any */
    const char *const *argv; /* without the program, or NULL */
    bool needs_argv;

    int64_t code;
    const char *signal;

    rt_net_proto proto;
    const char *host, *addr; /* the address may be NULL for VERB_NET with a host */
    int port;                /* ANY for *, 0 for none */

    const char *variable;
    bool is_set; /* VERB_LOOKS_UP: it was there; VERB_HAS: false for "lacks" */
} statement;

static statement *statements;
static size_t statement_count, statement_capacity;
static bool others_allowed, gaps_allowed;

typedef struct word {
    char *text;
    bool quoted;
} word;

static void bad(int line, const char *why) {
    die("%s:%d: %s", expectation_name, line, why);
}

/* Splits a line into words. The last one has no text. */
static word *split(const char *text, int line) {
    word *words = allocate(strlen(text) + 2, sizeof *words);
    size_t count = 0;
    for (;;) {
        while (*text == ' ' || *text == '\t' || *text == '\r') text++;
        if (!*text) return words;
        char *out = allocate(strlen(text) + 1, 1);
        words[count].text = out;
        words[count].quoted = *text == '"';
        if (*text != '"') {
            while (*text && !strchr(" \t\r", *text)) *out++ = *text++;
        } else {
            for (text++; *text != '"'; text++) {
                if (!*text) bad(line, "a quote is not closed");
                if (*text != '\\') {
                    *out++ = *text;
                    continue;
                }
                text++;
                unsigned byte;
                if (*text == 'n') *out++ = '\n';
                else if (*text == 't') *out++ = '\t';
                else if (*text == '"' || *text == '\\') *out++ = *text;
                else if (*text == 'x' && isxdigit((unsigned char)text[1]) &&
                         isxdigit((unsigned char)text[2]) && sscanf(text + 1, "%2x", &byte) == 1) {
                    *out++ = (char)byte;
                    text += 2;
                } else bad(line, "unknown escape");
            }
            text++;
        }
        count++;
    }
}

static bool is_word(word w, const char *text) {
    return w.text && !w.quoted && strcmp(w.text, text) == 0;
}

static place read_place(word w, int line) {
    place p = {ROOT_WORK, w.text};
    if (!w.text) bad(line, "a path is missing");
    if (w.quoted) return p;
    if (strcmp(w.text, ".") == 0) p.rest = "";
    for (int r = ROOT_HOME; r <= ROOT_BIN; r++) {
        size_t length = strlen(root_prefix[r]);
        if (strncmp(w.text, root_prefix[r], length) != 0) continue;
        if (w.text[length] != '/' && w.text[length]) continue;
        p.root = (root)r;
        p.rest = w.text + length + (w.text[length] == '/');
    }
    return p;
}

static int64_t read_number(word w, int line) {
    char *end = NULL;
    long long n = w.text ? strtoll(w.text, &end, 10) : 0;
    if (!w.text || !*w.text || *end) bad(line, "a number is missing");
    return n;
}

/*
 * An argument as the record must have it. Raw events hold the real directories; in a
 * record of runtell they are replaced, inside arguments too.
 */
static const char *read_argument(word w) {
    static const struct {
        const char *name;
        root root;
    } names[] = {{"$PROJECT", ROOT_WORK}, {"$TMP", ROOT_TMP}, {"~", ROOT_HOME}};
    if (w.quoted || clean_os) return w.text;
    size_t size = strlen(w.text) + 1;
    for (int r = 0; r < ROOT_OTHER; r++) {
        if (root_directory[r]) size += 2 * strlen(root_directory[r]);
    }
    char *out = allocate(size, 1);
    size_t n = 0;
    for (const char *p = w.text; *p;) {
        const char *directory = NULL;
        for (size_t i = 0; i < sizeof names / sizeof *names && !directory; i++) {
            size_t length = strlen(names[i].name);
            if (strncmp(p, names[i].name, length) != 0 || p[length] != '/') continue;
            directory = root_directory[names[i].root];
            if (directory) p += length;
        }
        if (!directory) {
            out[n++] = *p++;
            continue;
        }
        if (n + strlen(directory) + strlen(p) >= size) die("too many directories in %s", w.text);
        memcpy(out + n, directory, strlen(directory));
        n += strlen(directory);
    }
    return out;
}

/* Reads "<program> [argv|needs-argv <arguments>]". */
static word *read_program(word *w, statement *s) {
    if (!w->text) bad(s->line, "a program is missing");
    s->program = is_word(*w, "?") ? NULL : w->text;
    w++;
    if (is_word(*w, "argv") || is_word(*w, "needs-argv")) {
        size_t count = 0;
        s->needs_argv = is_word(*w, "needs-argv");
        w++;
        while (w[count].text) count++;
        const char **argv = allocate(count + 1, sizeof *argv);
        for (size_t i = 0; i < count; i++) argv[i] = read_argument(w[i]);
        s->argv = argv;
        w += count;
    }
    return w;
}

/* Reads "<result> <protocol> <address> [port]" or "<result> <host> [address]". */
static word *read_net(word *w, statement *s) {
    rt_result result = RT_RESULT_OK;
    if (!w->text) bad(s->line, "a result is missing");
    if (!is_word(*w, "?") && !rt_result_from_name(w->text, &result)) bad(s->line, "unknown result");
    s->result = is_word(*w, "?") ? ANY : (int)result;
    w++;
    if (s->op == RT_NET_RESOLVE) {
        s->host = w->text;
        if (!s->host) bad(s->line, "a host is missing");
        w++;
        s->addr = w->text;
        return s->addr ? w + 1 : w;
    }
    if (!w->text || !rt_net_proto_from_name(w->text, &s->proto)) bad(s->line, "unknown protocol");
    w++;
    if (s->proto == RT_PROTO_UNIX) {
        s->path = read_place(*w, s->line);
        return w + 1;
    }
    s->addr = w->text;
    if (!s->addr) bad(s->line, "an address is missing");
    w++;
    if (is_word(*w, "*")) s->port = ANY;
    else if (w->text) s->port = (int)read_number(*w, s->line);
    return w->text ? w + 1 : w;
}

static bool introduced(const char *label) {
    if (strcmp(label, "main") == 0) return true;
    for (size_t i = 0; i < statement_count; i++) {
        if (statements[i].label && strcmp(statements[i].label, label) == 0) return true;
    }
    return false;
}

static bool on_this_system(word **w, int line) {
    bool here = true;
    while ((*w)->text && !(*w)->quoted && (*w)->text[0] == '@') {
        const char *name = (*w)->text + 1;
        if (strcmp(name, "unix") == 0) here = here && !ON_WINDOWS;
        else if (strcmp(name, "linux") == 0 || strcmp(name, "macos") == 0 ||
                 strcmp(name, "windows") == 0) here = here && strcmp(name, SYSTEM) == 0;
        else bad(line, "unknown system");
        (*w)++;
    }
    return here;
}

static void read_statement(const char *text, int line) {
    word *w = split(text, line);
    bool here = on_this_system(&w, line);
    if (!w->text) bad(line, "nothing after the system");
    if (is_word(*w, "given") || is_word(*w, "needs")) return;
    if (is_word(w[0], "others") && is_word(w[1], "allowed") && !w[2].text) {
        others_allowed = others_allowed || here;
        return;
    }
    if (is_word(w[0], "gaps") && is_word(w[1], "allowed") && !w[2].text) {
        gaps_allowed = gaps_allowed || here;
        return;
    }

    statement s;
    rt_net_op net_op;
    memset(&s, 0, sizeof s);
    s.line = line;
    s.text = text;
    if (is_word(*w, "then")) s.then = true;
    else if (is_word(*w, "may")) s.mood = MAY;
    else if (is_word(*w, "never")) s.mood = NEVER;
    if (s.then || s.mood != MUST) w++;

    if (!w->text) bad(line, "a process is missing");
    s.who = is_word(*w, "any") ? NULL : w->text;
    if (s.who && !introduced(s.who)) bad(line, "this process was not introduced");
    w++;
    if (!w->text) bad(line, "a verb is missing");
    if (is_word(*w, "runs")) {
        s.verb = VERB_RUNS;
        w = read_program(w + 1, &s);
    } else if (is_word(*w, "becomes")) {
        s.verb = VERB_BECOMES;
        w = read_program(w + 1, &s);
    } else if (is_word(*w, "starts")) {
        s.verb = VERB_STARTS;
        s.label = w[1].text;
        if (!s.label || introduced(s.label)) bad(line, "a new name is missing");
        if (s.mood != MUST) bad(line, "only a program that must start can have a name");
        w = read_program(w + 2, &s);
    } else if (is_word(*w, "exits")) {
        s.verb = VERB_EXITS;
        if (is_word(w[1], "signal")) s.signal = (w += 2)->text;
        else s.code = read_number(*++w, line);
        w++;
    } else if (is_word(*w, "looks-up")) {
        s.verb = VERB_LOOKS_UP;
        s.variable = w[1].text;
        s.is_set = s.variable && is_word(w[2], "set");
        if (!s.variable || (!s.is_set && !is_word(w[2], "unset"))) bad(line, "set or unset?");
        w += 3;
    } else if (is_word(*w, "has") || is_word(*w, "lacks")) {
        s.verb = VERB_HAS;
        s.is_set = is_word(*w, "has");
        s.variable = w[1].text;
        if (!s.variable || !s.who || s.then || s.mood != MUST) bad(line, "that makes no sense");
        w += 2;
    } else if (w->text && !w->quoted && rt_net_op_from_name(w->text, &net_op)) {
        s.verb = VERB_NET;
        s.op = (int)net_op;
        w = read_net(w + 1, &s);
    } else {
        rt_file_op op = RT_FILE_READ;
        rt_result result = RT_RESULT_OK;
        s.verb = VERB_FILE;
        if (!is_word(*w, "?") && !rt_file_op_from_name(w->text, &op)) bad(line, "unknown verb");
        s.op = is_word(*w, "?") ? ANY : (int)op;
        w++;
        if (!w->text) bad(line, "a result is missing");
        if (!is_word(*w, "?") && !rt_result_from_name(w->text, &result)) {
            bad(line, "unknown result");
        }
        s.result = is_word(*w, "?") ? ANY : (int)result;
        w++;
        s.path = read_place(*w, line);
        size_t length = strlen(s.path.rest);
        if (!w->quoted && length > 0 && s.path.rest[length - 1] == '*') {
            s.is_prefix = true;
            s.path.rest = copy_text(s.path.rest, length - 1);
        }
        w++;
        if (s.op == RT_FILE_RENAME) {
            if (!is_word(*w, "->")) bad(line, "a rename needs -> and the new path");
            s.to = read_place(w[1], line);
            w += 2;
        }
    }
    if (w->text) bad(line, "there is something after the statement");
    if (!here) {
        /* Later statements may still name the process: they are for the same system. */
        if (s.label) bad(line, "a named process must be there on every system");
        return;
    }
    if (statement_count == statement_capacity) {
        statement_capacity = statement_capacity ? statement_capacity * 2 : 64;
        statement *bigger = realloc(statements, statement_capacity * sizeof *bigger);
        if (!bigger) die("out of memory");
        statements = bigger;
    }
    statements[statement_count++] = s;
}

/* Replaces the first range outside quotes, wherever it is repeated, and then the next. */
static void read_repeated(const char *text, int line) {
    bool quoted = false;
    for (const char *p = text; *p; p++) {
        int first, last, length = 0;
        if (*p == '"') quoted = !quoted;
        else if (quoted && *p == '\\' && p[1]) p++;
        if (quoted || *p != '{') continue;
        if (sscanf(p, "{%d-%d}%n", &first, &last, &length) != 2 || length == 0) {
            bad(line, "{ must start a range like {0-9}, or be in quotes");
        }
        for (int i = first; i <= last; i++) {
            size_t size = strlen(text) * 4 + 16; /* a number has at most 11 characters */
            char *one = allocate(size, 1);
            size_t n = 0;
            for (const char *from = text; *from;) {
                if (strncmp(from, p, (size_t)length) == 0) {
                    n += (size_t)snprintf(one + n, size - n, "%d", i);
                    from += length;
                } else {
                    one[n++] = *from++;
                }
            }
            read_repeated(one, line);
        }
        return;
    }
    read_statement(text, line);
}

static void read_expectation(const char *path) {
    char text[4096];
    int line = 0;
    FILE *f = fopen(path, "rb");
    if (!f) die("cannot read %s", path);
    while (fgets(text, sizeof text, f)) {
        size_t length = strlen(text);
        line++;
        if (length + 1 == sizeof text) bad(line, "the line is too long");
        while (length > 0 && strchr(" \r\n", text[length - 1])) text[--length] = '\0';
        if (length == 0 || text[0] == '#') continue;
        read_repeated(copy_text(text, length), line);
    }
    fclose(f);
    if (statement_count == 0) die("%s describes nothing", path);
}

/* ---- Comparing ---- */

static bool same_text(const char *a, const char *b) {
    while (*a && same_char(*a, *b)) {
        a++;
        b++;
    }
    return *a == *b;
}

static bool same_place(place wanted, place got, bool is_prefix) {
    if (wanted.root != got.root) return false;
    if (!is_prefix) return same_text(wanted.rest, got.rest);
    for (const char *w = wanted.rest, *g = got.rest; *w; w++, g++) {
        if (!same_char(*w, *g)) return false;
    }
    return true;
}

static bool same_program(const char *wanted, place got) {
    if (!wanted) return true;
    size_t length = strlen(got.rest);
    if (windows_paths && length > 4 && same_text(got.rest + length - 4, ".exe")) length -= 4;
    return got.root == ROOT_BIN && same_text(wanted, copy_text(got.rest, length));
}

static bool same_arguments(const char *const *wanted, const char *const *got) {
    size_t i = 0;
    if (!got || !got[0]) return false;
    for (got++; wanted[i] && got[i]; i++) {
        if (strcmp(wanted[i], got[i]) == 0) continue;
        /* Only a path may differ, in the kind of slashes and the case of letters. */
        if (clean_os || !ON_WINDOWS || !strchr(wanted[i], '/')) return false;
        if (!same_text(wanted[i], with_slashes(got[i]))) return false;
    }
    return !wanted[i] && !got[i];
}

static bool matches_net(const statement *s, const seen_event *seen) {
    const rt_event *e = seen->event;
    if (e->type != RT_EVENT_NET || s->op != (int)e->u.net.op) return false;
    if (s->result != ANY && s->result != (int)e->u.net.result) return false;
    if (s->op == RT_NET_RESOLVE) {
        if (strcmp(s->host, e->u.net.host) != 0) return false;
        for (size_t i = 0; s->addr && e->u.net.addrs && e->u.net.addrs[i]; i++) {
            if (strcmp(s->addr, e->u.net.addrs[i]) == 0) return true;
        }
        return !s->addr;
    }
    if (s->proto != e->u.net.proto || !e->u.net.addr) return false;
    if (s->proto == RT_PROTO_UNIX) {
        return e->u.net.addr[0] != '@' && same_place(s->path, seen->path, false);
    }
    return strcmp(s->addr, e->u.net.addr) == 0 &&
           (s->port == ANY ? e->u.net.port != 0 : s->port == e->u.net.port);
}

static bool matches(const statement *s, size_t index) {
    const seen_event *seen = &events[index];
    const rt_event *e = seen->event;
    const seen_process *process = &processes[seen->process];
    if (s->who) {
        size_t who = s->verb == VERB_STARTS ? process->parent : seen->process;
        if (who == NONE || who != labelled(s->who)) return false;
    }
    switch (s->verb) {
    case VERB_FILE:
        return e->type == RT_EVENT_FILE && (s->op == ANY || s->op == (int)e->u.file.op) &&
               (s->result == ANY || s->result == (int)e->u.file.result) &&
               same_place(s->path, seen->path, s->is_prefix) &&
               (s->op != RT_FILE_RENAME || same_place(s->to, seen->to, false));
    case VERB_NET:
        return matches_net(s, seen);
    case VERB_LOOKS_UP:
        return e->type == RT_EVENT_ENV && s->is_set == e->u.env.is_set &&
               strcmp(s->variable, e->u.env.name) == 0;
    case VERB_HAS:
        return false;
    case VERB_EXITS:
        return e->type == RT_EVENT_EXIT && is_same(s->signal, e->u.exit.signal) &&
               (s->signal || s->code == e->u.exit.code);
    default:
        if (e->type != RT_EVENT_PROCESS || !same_program(s->program, seen->path)) return false;
        /* A missing argv is allowed; needs_argv is checked later, with a better message. */
        if (s->argv && !s->needs_argv && e->u.process.argv &&
            !same_arguments(s->argv, e->u.process.argv)) {
            return false;
        }
        if (s->verb == VERB_RUNS && !s->who) return true;
        return (process->start == index) == (s->verb != VERB_BECOMES);
    }
}

/* The first event from `start` on that no other statement has used. */
static size_t find(const statement *s, size_t start) {
    if (s->verb == VERB_FILE && !s->is_prefix) {
        for (size_t i = hash_heads[hash_place(s->path)]; i != NONE; i = events[i].next) {
            if (i >= start && !events[i].used && matches(s, i)) return i;
        }
        return NONE;
    }
    for (size_t i = start; i < record.count; i++) {
        if (!events[i].used && matches(s, i)) return i;
    }
    return NONE;
}

/* Did an observer say that it could not see what this statement is about? */
static bool admitted(const statement *s) {
    size_t who = s->who ? labelled(s->who) : NONE;
    if (!gaps_allowed) return false;
    for (size_t i = 0; i < record.count; i++) {
        const rt_event *e = events[i].event;
        if (e->type != RT_EVENT_GAP) continue;
        if (who != NONE) {
            /* A process we know: the gap must be its own. */
            unsigned needed = RT_LOST_FILES | RT_LOST_CHILDREN;
            if (s->verb == VERB_FILE) needed = RT_LOST_FILES;
            else if (s->verb == VERB_NET) needed = RT_LOST_NET;
            else if (s->verb == VERB_HAS) needed = RT_LOST_ENV;
            else if (s->verb == VERB_LOOKS_UP) needed = RT_LOST_FILES | RT_LOST_ENV;
            else if (s->verb != VERB_EXITS) needed = RT_LOST_CHILDREN;
            if (events[i].process == who && (e->u.gap.lost & needed)) return true;
        } else {
            /* Some process, or one whose start was not seen. */
            unsigned enough = RT_LOST_CHILDREN;
            if (!s->who && s->verb == VERB_FILE) enough |= RT_LOST_FILES;
            if (!s->who && s->verb == VERB_NET) enough |= RT_LOST_NET;
            if (e->u.gap.lost & enough) return true;
        }
    }
    return false;
}

static size_t missing_count, admitted_count;

static void report_missing(const statement *s) {
    if (admitted(s)) {
        if (admitted_count++ < MAX_SHOWN) printf("not seen, but admitted: %s\n", s->text);
        return;
    }
    if (missing_count++ < MAX_SHOWN) {
        problem("expected, not seen:");
        printf("%s   (line %d)\n", s->text, s->line);
    } else {
        problems++;
    }
}

static void check_arguments(const statement *s, size_t index) {
    const char *const *got = events[index].event->u.process.argv;
    if (!s->needs_argv || same_arguments(s->argv, got)) return;
    event_problem(got ? "wrong arguments:" : "no arguments:", index);
}

/* The variables that the program of this event was started with, or NULL if unknown. */
static const char *const *environment_of(size_t index) {
    while (events[index].event->u.process.same_env) {
        size_t process = events[index].process, parent = processes[process].parent;
        size_t before = NONE, of_parent = NONE;
        for (size_t i = 0; i < index; i++) {
            if (events[i].event->type != RT_EVENT_PROCESS) continue;
            if (events[i].process == process) before = i;
            else if (events[i].process == parent) of_parent = i;
        }
        index = before != NONE ? before : of_parent;
        if (index == NONE) return NULL;
    }
    return events[index].event->u.process.env;
}

/* A name alone fits with and without a value. */
static bool has_variable(const char *const *env, const char *wanted) {
    size_t length = strlen(wanted);
    for (size_t i = 0; env[i]; i++) {
        if (strncmp(env[i], wanted, length) != 0) continue;
        if (!env[i][length] || (env[i][length] == '=' && !strchr(wanted, '='))) return true;
    }
    return false;
}

static void compare_environments(void) {
    for (size_t i = 0; i < statement_count; i++) {
        const statement *s = &statements[i];
        if (s->verb != VERB_HAS) continue;
        size_t process = labelled(s->who);
        if (process == NONE) continue; /* somebody has complained already */
        const char *const *env = environment_of(processes[process].start);
        if (!env || has_variable(env, s->variable) != s->is_set) report_missing(s);
    }
}

static void compare_must(void) {
    size_t start = 0; /* where the search for a statement begins */
    size_t after = 0; /* right after everything the current line describes */
    for (size_t i = 0; i < statement_count; i++) {
        const statement *s = &statements[i];
        if (s->mood != MUST || s->verb == VERB_HAS) continue;
        /* A line with a range is several statements in no particular order. */
        if (i == 0 || statements[i - 1].line != s->line) {
            start = s->then ? after : 0;
            after = start;
        }
        size_t index = find(s, start);
        if (index == NONE && s->then && (index = find(s, 0)) != NONE) {
            event_problem("too early:", index);
        }
        if (index == NONE) {
            report_missing(s);
            continue;
        }
        events[index].used = true;
        if (index + 1 > after) after = index + 1;
        if (s->label) processes[events[index].process].label = s->label;
        if (s->argv) check_arguments(s, index);
    }
}

/* Every process the expectation names must end, with 0 unless something else is stated. */
static void compare_exits(void) {
    for (size_t p = 0; p < process_count; p++) {
        bool stated = false;
        if (!processes[p].label) continue;
        for (size_t i = 0; i < statement_count; i++) {
            const statement *s = &statements[i];
            if (s->verb == VERB_EXITS && s->who && strcmp(s->who, processes[p].label) == 0) {
                stated = true;
            }
        }
        if (stated) continue;
        statement s;
        char text[256];
        memset(&s, 0, sizeof s);
        snprintf(text, sizeof text, "%s exits 0", processes[p].label);
        s.text = text;
        s.who = processes[p].label;
        s.verb = VERB_EXITS;
        size_t index = find(&s, 0);
        if (index == NONE) report_missing(&s);
        else events[index].used = true;
    }
}

static void compare_end(void) {
    int64_t code = 0;
    const char *signal = NULL;
    for (size_t i = 0; i < statement_count; i++) {
        const statement *s = &statements[i];
        if (s->verb != VERB_EXITS || !s->who || strcmp(s->who, "main") != 0) continue;
        code = s->code;
        signal = s->signal;
    }
    if (!record.complete) {
        problem("cut short:");
        printf("the last line is missing or counts other events\n");
    } else if (!is_same(record.signal, signal) || (!signal && record.code != code)) {
        problem("wrong last line:");
        printf("code %lld, %s instead of code %lld, %s\n", (long long)record.code,
               record.signal ? record.signal : "no signal", (long long)code,
               signal ? signal : "no signal");
    }
    if (record.skipped) {
        problem("unknown events:");
        printf("%zu\n", record.skipped);
    }
}

static bool described(size_t index, mood wanted, const statement **out) {
    for (size_t i = 0; i < statement_count; i++) {
        if (statements[i].mood != wanted || !matches(&statements[i], index)) continue;
        *out = &statements[i];
        return true;
    }
    return false;
}

static void compare_rest(void) {
    size_t shown = 0;
    for (size_t i = 0; i < record.count; i++) {
        const seen_event *s = &events[i];
        const rt_event *e = s->event;
        const statement *found;
        const char *kind = NULL;
        if (described(i, NEVER, &found)) {
            kind = "must not happen:";
        } else if (s->used || described(i, MAY, &found)) {
            continue;
        } else if (e->type == RT_EVENT_FILE && s->own && !others_allowed) {
            /* Start-up code of a program may look at where it is. */
            if (s->path.root == ROOT_WORK && !*s->path.rest && e->u.file.op == RT_FILE_PROBE) {
                continue;
            }
            kind = described(i, MUST, &found) ? "seen too often:" : "seen, not expected:";
        } else if ((e->type == RT_EVENT_NET || e->type == RT_EVENT_ENV) &&
                   described(i, MUST, &found)) {
            kind = "seen too often:";
        } else if ((e->type == RT_EVENT_PROCESS || e->type == RT_EVENT_NET) && !others_allowed) {
            kind = "seen, not expected:";
        } else if (e->type == RT_EVENT_EXIT && processes[s->process].label) {
            kind = "seen, not expected:";
        } else if (e->type == RT_EVENT_GAP && !gaps_allowed &&
                   (e->u.gap.lost & record.header.watched)) {
            kind = "seen, not expected:";
        }
        if (!kind) continue;
        if (shown++ < MAX_SHOWN) event_problem(kind, i);
        else problems++;
    }
}

static void show_seen(void) {
    size_t count = 0;
    printf("  What was seen in the directories and processes of the test:\n");
    for (size_t i = 0; i < record.count; i++) {
        const rt_event *e = events[i].event;
        if (e->type == RT_EVENT_ENV && !events[i].used) continue;
        if (e->type == RT_EVENT_FILE && !events[i].own && !events[i].used) continue;
        if (count++ >= 2 * MAX_SHOWN) continue;
        printf("    %4zu  ", i + 2);
        put_event(i);
        putchar('\n');
    }
    if (count == 0) printf("    nothing\n");
    if (count > 2 * MAX_SHOWN) printf("    and %zu more\n", count - 2 * MAX_SHOWN);
}

/* ---- Main ---- */

int main(int argc, char **argv) {
    static const char *const root_options[] = {"--work", "--home", "--tmp", "--bin"};
    int i = 1;
    for (; i + 1 < argc && strncmp(argv[i], "--", 2) == 0; i += 2) {
        bool known = false;
        const char *value = argv[i + 1];
        for (int r = 0; r < ROOT_OTHER; r++) {
            if (strcmp(argv[i], root_options[r]) != 0) continue;
            root_directory[r] = resolve(with_slashes(value));
            known = true;
        }
        if (strcmp(argv[i], "--clean") == 0) {
            clean_os = value;
            windows_paths = strcmp(value, "windows") == 0;
        } else if (strcmp(argv[i], "--forbid") == 0) {
            if (forbidden_count == sizeof forbidden / sizeof *forbidden) die("too many --forbid");
            forbidden[forbidden_count++] = resolve(with_slashes(value));
        } else if (!known) {
            die("unknown option %s", argv[i]);
        }
    }
    if (argc - i != 2) die("usage: check [options] <record> <expectation>");
    record_name = argv[i];
    expectation_name = argv[i + 1];
    read_expectation(expectation_name);

    FILE *f = fopen(record_name, "rb");
    rt_error err = {RT_OK, 0, ""};
    if (!f) die("cannot read %s", record_name);
    rt_status status = rt_record_read(f, &record, &err);
    fclose(f);
    if (status == RT_ERR_FORMAT || status == RT_ERR_VERSION) {
        problem("not a valid record:");
        printf("line %zu: %s\n", err.line, err.message);
        return 1;
    }
    if (status != RT_OK) die("%s: %s", record_name, err.message);

    if (clean_os) check_header();
    read_events();
    for (size_t j = 0; j < record.content_count; j++) {
        read_path(record.contents[j].path, record.count + j + 2);
    }
    if (labelled("main") == NONE) {
        problem("no command:");
        printf("no process has parent 0\n");
    }
    compare_must();
    compare_environments();
    compare_exits();
    compare_end();
    compare_rest();
    if (problems == 0) return 0;
    show_seen();
    return 1;
}
