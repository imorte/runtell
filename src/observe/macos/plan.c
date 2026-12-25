#include "plan.h"
#include "channel.h"
#include "shell.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define LOST_HERE ((unsigned)(RT_LOST_FILES | RT_LOST_NET | RT_LOST_ENV))
#define LOST_ALL (LOST_HERE | RT_LOST_CHILDREN)
#define MAX_SCRIPT ((off_t)1024 * 1024)
#define MAX_INTERPRETERS 4

typedef struct planner {
    const rt_session *session;
    rt_scratch *memory;
    const char *directory;
    char *const *envp;
    rt_plan *out;
} planner;

/* ---- Lists of strings ---- */

typedef struct list {
    char **items;
    size_t count;
} list;

static size_t length_of(char *const *items) {
    size_t n = 0;
    while (items && items[n]) n++;
    return n;
}

/* `room` is the most that will ever be added. */
static bool list_open(planner *p, list *l, size_t room) {
    l->items = rt_scratch_alloc(p->memory, (room + 1) * sizeof *l->items);
    l->count = 0;
    if (l->items) l->items[0] = NULL;
    return l->items != NULL;
}

static void add(list *l, const char *item) {
    l->items[l->count++] = (char *)(uintptr_t)item; /* exec wants char *, but only reads */
    l->items[l->count] = NULL;
}

static void add_all(list *l, char *const *items) {
    while (items && *items) add(l, *items++);
}

static char *join(planner *p, const char *a, const char *b, const char *c, const char *d) {
    const char *parts[] = {a, b, c, d};
    return rt_scratch_join(p->memory, parts, 4);
}

/* ---- Our variables ---- */

/* The value of RT_ENV_SESSION, starting with the process id. */
static char *session_value(planner *p) {
    char pid[24];
    snprintf(pid, sizeof pid, "%llu", (unsigned long long)p->session->self);
    return join(p, pid, ":", p->session->directory, "");
}

static bool is_variable(const char *entry, const char *name) {
    size_t n = strlen(name);
    return strncmp(entry, name, n) == 0 && entry[n] == '=';
}

/* The caller's environment plus our variables, or NULL. */
static char *const *with_variables(planner *p) {
    const char *theirs = rt_env_get(p->envp, RT_ENV_INSERT);
    const char *value = session_value(p);
    list env;
    if (!value || !list_open(p, &env, length_of(p->envp) + 2)) return NULL;
    char *insert = join(p, RT_ENV_INSERT "=", p->session->library, theirs && *theirs ? ":" : "",
                        theirs ? theirs : "");
    char *session = join(p, RT_ENV_SESSION "=", value, "", "");
    if (!insert || !session) return NULL;
    add(&env, insert);
    add(&env, session);
    for (char *const *e = p->envp; e && *e; e++) {
        if (!is_variable(*e, RT_ENV_INSERT)) add(&env, *e);
    }
    return env.items;
}

/* ---- What a command name leads to ---- */

typedef enum outcome {
    OUTCOME_FAILS, /* there is no such program */
    OUTCOME_LOADS, /* our library loads as soon as it starts */
    OUTCOME_BLIND
} outcome;

static outcome foresee(planner *p, const char *path) {
    char full[RT_PATH_SIZE];
    for (int i = 0; i < MAX_INTERPRETERS; i++) {
        rt_program program;
        if (!rt_absolute(p->directory, path, full)) return OUTCOME_FAILS;
        rt_program_inspect(full, p->memory, &program);
        if (program.kind == RT_PROGRAM_NONE) return OUTCOME_FAILS;
        if (program.kind == RT_PROGRAM_LOADS) return OUTCOME_LOADS;
        if (program.kind == RT_PROGRAM_BLIND) return OUTCOME_BLIND;
        path = program.interpreter[0];
    }
    return OUTCOME_BLIND;
}

/* ---- env ---- */

static bool plain(const char *s) {
    for (; *s; s++) {
        if (!strchr("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
                    "-_./=+:,@% ", *s)) {
            return false;
        }
    }
    return true;
}

/* Splits the argument of env -S. */
static bool add_split(planner *p, list *l, const char *text) {
    char *copy = join(p, text, "", "", "");
    if (!copy) return false;
    while (*(copy += strspn(copy, " "))) {
        add(l, copy);
        copy += strcspn(copy, " ");
        if (*copy) *copy++ = '\0';
    }
    return true;
}

/* Expands -S, so that the rest of the arguments can be read one by one. */
static bool split_env_arguments(planner *p, char *const *argv, list *l) {
    size_t room = 0, i;
    for (i = 0; argv[i]; i++) room += 1 + strlen(argv[i]) / 2;
    if (!list_open(p, l, room)) return false;
    add(l, argv[0]);
    for (i = 1; argv[i] && argv[i][0] == '-'; i++) {
        if (strncmp(argv[i], "-S", 2) != 0) {
            add(l, argv[i]);
            if (strcmp(argv[i], "-u") == 0 && argv[i + 1]) add(l, argv[++i]);
            continue;
        }
        const char *text = argv[i][2] ? argv[i] + 2 : argv[++i];
        if (!text || !plain(text) || !add_split(p, l, text)) return false;
        i++;
        break;
    }
    add_all(l, argv + i);
    return true;
}

/* Returns the new arguments, or NULL to leave the call alone. */
static char *const *rewrite_env(planner *p, char *const *argv, unsigned *lost) {
    list in, out;
    const char *path = rt_env_get(p->envp, "PATH");
    size_t i = 1;
    if (!split_env_arguments(p, argv, &in)) return NULL;
    for (; in.items[i] && in.items[i][0] == '-'; i++) {
        const char *option = in.items[i];
        if (strcmp(option, "-i") == 0 || strcmp(option, "-") == 0) {
            path = NULL;
        } else if (strcmp(option, "-u") == 0 && in.items[i + 1]) {
            if (strcmp(in.items[++i], "PATH") == 0) path = NULL;
        } else if (strcmp(option, "--") == 0) {
            i++;
            break;
        } else {
            return NULL;
        }
    }
    for (; in.items[i] && strchr(in.items[i], '='); i++) {
        if (strncmp(in.items[i], "DYLD_", 5) == 0) return NULL;
        if (is_variable(in.items[i], "PATH")) path = in.items[i] + 5;
    }

    char found[RT_PATH_SIZE];
    const char *target = in.items[i];
    outcome next = OUTCOME_FAILS;
    if (target && rt_find_program(p->directory, path, target, found)) next = foresee(p, found);
    if (next == OUTCOME_FAILS) { /* env only prints something */
        *lost = LOST_HERE;
        return NULL;
    }
    const char *value = session_value(p);
    char *insert = join(p, RT_ENV_INSERT "=", p->session->library, "", "");
    char *session = value ? join(p, RT_ENV_SESSION "=", value, "", "") : NULL;
    if (!insert || !session || strchr(p->session->starter, '=')) return NULL;
    if (!list_open(p, &out, in.count + 3)) return NULL;
    for (size_t k = 0; k < i; k++) add(&out, in.items[k]);
    add(&out, insert);
    add(&out, session);
    if (next == OUTCOME_BLIND) add(&out, p->session->starter);
    add_all(&out, in.items + i);
    *lost = LOST_HERE;
    return out.items;
}

/* ---- Shells ---- */

typedef struct shell_call {
    size_t options; /* arguments to keep before -c or the script */
    size_t rest;    /* the text after -c, or the script */
    bool has_text;
} shell_call;

/* Only options that mean the same after our change. */
static bool read_shell_options(char *const *argv, shell_call *out) {
    size_t i = 1;
    out->has_text = false;
    if (argv[0][0] == '-') return false; /* a login shell */
    for (; argv[i] && argv[i][0] == '-'; i++) {
        const char *option = argv[i];
        if (strcmp(option, "--noprofile") == 0 || strcmp(option, "--norc") == 0) continue;
        if (option[1] == '\0' || option[strspn(option + 1, "ceufo") + 1] != '\0') return false;
        const char *o = strchr(option, 'o');
        if (o) {
            static const char *const names[] = {"errexit", "nounset", "pipefail", "noglob"};
            bool known = false;
            if (o[1] || !argv[i + 1]) return false; /* -o takes the next argument */
            for (size_t k = 0; k < 4; k++) known |= strcmp(argv[i + 1], names[k]) == 0;
            if (!known) return false;
        }
        if (strchr(option, 'c')) out->has_text = true;
        if (o) i++;
    }
    out->options = i;
    out->rest = i;
    return argv[i] != NULL && argv[i][0] != '+';
}

/*
 * $$ is the shell itself even in a subshell, so programs started there still name
 * a process that Runtell knows.
 */
static char *export_text(planner *p) {
    char *library = rt_shell_quote(p->memory, p->session->library);
    char *directory = rt_shell_quote(p->memory, p->session->directory);
    if (!library || !directory) return NULL;
    char *insert = join(p, "export " RT_ENV_INSERT "=", library, " ", RT_ENV_SESSION "=\"$$" RT_FROM_SHELL "\":");
    return insert ? join(p, insert, directory, "; ", "") : NULL;
}

/* Functions from the environment or a start file could replace any command. */
static bool names_can_change(planner *p, const char *shell) {
    if (strcmp(shell, "zsh") == 0 || strcmp(shell, "ksh") == 0) return true;
    for (char *const *e = p->envp; e && *e; e++) {
        if (strncmp(*e, "BASH_FUNC_", 10) == 0 || strncmp(*e, "BASH_ENV=", 9) == 0) return true;
        if (strstr(*e, "=() {")) return true;
    }
    return false;
}

/* /bin/sh starts the shell that this link names. */
static bool is_bash(const char *shell) {
    char target[PATH_MAX];
    if (strcmp(shell, "sh") != 0) return strcmp(shell, "bash") == 0;
    ssize_t n = readlink("/private/var/select/sh", target, sizeof target - 1);
    if (n < 0) return true;
    target[n] = '\0';
    return strcmp(target, "/bin/bash") == 0;
}

/*
 * What to put in front of a command. bash runs a lone command without a process in
 * between, but not after our export; exec restores that, so that signals sent to the
 * shell still reach the command. With exec bash does not set `_`, which some programs
 * look at.
 */
static const char *command_prefix(planner *p, const char *shell, const char *found, bool alone,
                                  outcome next) {
    const char *start = "";
    if (next == OUTCOME_BLIND) {
        const char *starter = rt_shell_quote(p->memory, p->session->starter);
        if (!starter || !(start = join(p, starter, " ", "", ""))) return NULL;
    }
    if (!alone) return start;
    if (!is_bash(shell)) return join(p, "exec ", start, "", "");
    const char *path = rt_shell_quote(p->memory, found);
    return path ? join(p, "_=", path, " exec ", start) : NULL;
}

/* Puts runtell-start in front of commands that would be lost otherwise. */
static char *rewrite_text(planner *p, const char *shell, const char *text, unsigned *lost) {
    const char *before = export_text(p);
    rt_shell_text *parsed = rt_scratch_alloc(p->memory, sizeof *parsed);
    const char *path = rt_env_get(p->envp, "PATH");
    *lost = LOST_ALL;
    if (!before || !parsed) return NULL;
    if (!rt_shell_parse(text, p->memory, parsed)) return join(p, before, text, "", "");
    if (names_can_change(p, shell)) parsed->count = 0;
    else if (path || parsed->count == 0) *lost = LOST_HERE;

    size_t room = (2 * parsed->count + 2) * sizeof(char *), done = 0, count = 0;
    const char **parts = rt_scratch_alloc(p->memory, room);
    if (!parts) return NULL;
    parts[count++] = before;
    for (size_t i = 0; path && i < parsed->count; i++) {
        const rt_shell_command *c = &parsed->commands[i];
        char found[RT_PATH_SIZE];
        outcome next = OUTCOME_FAILS;
        if (rt_find_program(p->directory, path, c->name, found) &&
            (found[0] == '/' || !c->moved)) {
            next = foresee(p, found);
        }
        if (next == OUTCOME_FAILS) { /* perhaps an earlier command creates it */
            *lost = LOST_ALL;
            continue;
        }
        char *piece = rt_scratch_alloc(p->memory, c->at - done + 1);
        if (!piece) return NULL;
        memcpy(piece, text + done, c->at - done);
        piece[c->at - done] = '\0';
        done = c->at;
        parts[count++] = piece;
        const char *insert = command_prefix(p, shell, found, parsed->single, next);
        if (!insert) return NULL;
        parts[count++] = insert;
    }
    parts[count++] = text + done;
    return rt_scratch_join(p->memory, parts, count);
}

static char *read_script(planner *p, const char *script, size_t *size) {
    char full[RT_PATH_SIZE], *text = NULL;
    struct stat st;
    if (!rt_absolute(p->directory, script, full)) return NULL;
    int fd = open(full, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return NULL;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size <= MAX_SCRIPT) {
        *size = (size_t)st.st_size;
        text = rt_scratch_alloc(p->memory, *size + 1);
        if (text && pread(fd, text, *size, 0) != (ssize_t)*size) text = NULL;
        if (text) text[*size] = '\0';
    }
    close(fd);
    return text;
}

/* A script stays as it is, so programs that do not load our library are lost. */
static bool loses_children(planner *p, const char *shell, const char *script) {
    rt_shell_text *parsed = rt_scratch_alloc(p->memory, sizeof *parsed);
    const char *path = rt_env_get(p->envp, "PATH");
    if (!parsed || !path || names_can_change(p, shell)) return true;
    if (!rt_shell_parse(script, p->memory, parsed)) return true;
    for (size_t i = 0; i < parsed->count; i++) {
        const rt_shell_command *c = &parsed->commands[i];
        char found[RT_PATH_SIZE];
        if (!rt_find_program(p->directory, path, c->name, found) ||
            (found[0] != '/' && c->moved) || foresee(p, found) != OUTCOME_LOADS) {
            return true;
        }
    }
    return false;
}

/* dash is left out for scripts: its error messages change when it reads with `.`. */
static char *source_text(planner *p, const char *shell, const char *script, unsigned *lost) {
    bool slash = strchr(script, '/') != NULL;
    size_t size;
    if (strcmp(shell, "sh") != 0 && strcmp(shell, "bash") != 0) {
        if (strcmp(shell, "zsh") != 0 || !slash) return NULL;
    }
    const char *text = script[0] == '-' ? NULL : read_script(p, script, &size);
    if (!text || rt_shell_minds_sourcing(text, size)) return NULL;
    if (!slash && strstr(text, "BASH_SOURCE")) return NULL;
    if (!loses_children(p, shell, text)) *lost = LOST_HERE;
    const char *before = export_text(p);
    /* Without a slash `.` would look the name up in PATH. */
    return before ? join(p, before, slash ? ". \"$0\"" : ". \"./$0\"", "", "") : NULL;
}

static char *const *rewrite_shell(planner *p, const char *shell, char *const *argv,
                                  unsigned *lost) {
    shell_call call;
    list out;
    if (!read_shell_options(argv, &call)) return NULL;
    char *text = call.has_text ? rewrite_text(p, shell, argv[call.rest], lost)
                               : source_text(p, shell, argv[call.rest], lost);
    if (!text || !list_open(p, &out, length_of(argv) + 2)) {
        *lost = LOST_ALL;
        return NULL;
    }
    for (size_t i = 0; i < call.options; i++) add(&out, argv[i]);
    if (!call.has_text) add(&out, "-c");
    add(&out, text);
    add_all(&out, argv + call.rest + (call.has_text ? 1 : 0));
    return out.items;
}

/* ---- The plan ---- */

static const char *shell_name(const char *path) {
    static const char *const shells[] = {"sh", "bash", "dash", "zsh", "ksh"};
    if (strncmp(path, "/bin/", 5) != 0) return NULL;
    for (size_t i = 0; i < sizeof shells / sizeof *shells; i++) {
        if (strcmp(path + 5, shells[i]) == 0) return shells[i];
    }
    return NULL;
}

static void plan_blind(planner *p, const char *path, char *const *argv, const rt_program *program) {
    const char *shell = shell_name(path);
    char *const *changed = NULL;
    p->out->starts = true;
    p->out->blind = path;
    p->out->reason = program->reason;
    p->out->lost = LOST_ALL;
    if (argv[0] && access(p->session->starter, X_OK) == 0) {
        if (strcmp(path, "/usr/bin/env") == 0) {
            changed = rewrite_env(p, argv, &p->out->lost);
        } else if (shell) {
            changed = rewrite_shell(p, shell, argv, &p->out->lost);
        }
    }
    if (changed) {
        p->out->path = path;
        p->out->argv = changed;
        p->out->changed = true;
    } else if (program->keeps_env) {
        char *const *env = with_variables(p);
        if (env) {
            p->out->envp = env;
            p->out->changed = true;
        }
    }
}

static void plan_program(planner *p, const char *path, char *const *argv) {
    char full[RT_PATH_SIZE];
    rt_program program;
    for (int i = 0; i < MAX_INTERPRETERS; i++) {
        if (!rt_absolute(p->directory, path, full)) return;
        rt_program_inspect(full, p->memory, &program);
        if (program.kind != RT_PROGRAM_SCRIPT) break;

        /* What the kernel does: the words after #!, the script, its arguments. */
        list l;
        if (!list_open(p, &l, program.interpreter_words + length_of(argv) + 1)) return;
        add_all(&l, program.interpreter);
        add(&l, path);
        if (argv && argv[0]) add_all(&l, argv + 1);
        path = program.interpreter[0];
        argv = l.items;
    }
    if (program.kind == RT_PROGRAM_BLIND) {
        const char *kept = join(p, full, "", "", "");
        if (kept) plan_blind(p, kept, argv, &program);
    } else if (program.kind == RT_PROGRAM_LOADS) {
        char *const *env = with_variables(p);
        p->out->starts = true;
        if (env) {
            p->out->envp = env;
            p->out->changed = true;
            p->out->loads = true;
        }
    }
}

void rt_plan_start(const rt_session *session, rt_scratch *memory, const char *directory,
                   const char *path, char *const *argv, char *const *envp, rt_plan *out) {
    static char *const nothing[] = {NULL};
    planner p = {session, memory, directory, envp, out};
    char full[RT_PATH_SIZE];
    memset(out, 0, sizeof *out);
    out->path = path;
    out->argv = argv;
    out->envp = envp;
    out->program = rt_absolute(directory, path, full) ? join(&p, full, "", "", "") : NULL;
    if (!out->program) out->program = path;

    /* The command is another Runtell: programs can only answer to one of them. */
    bool nested = rt_env_get(envp, RT_ENV_SESSION) != NULL;
    if (nested) {
        out->starts = true;
    } else {
        plan_program(&p, path, argv ? argv : nothing);
    }
    if (out->starts && !out->loads && !out->blind) {
        out->blind = out->program;
        out->reason = RT_GAP_INJECT;
        out->lost = LOST_ALL;
    }
}
