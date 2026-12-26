#include "plan.h"
#include "channel.h"
#include "copy.h"

#include <string.h>
#include <unistd.h>

#define LOST_HERE ((unsigned)(RT_LOST_FILES | RT_LOST_NET))
#define LOST_ALL (LOST_HERE | RT_LOST_CHILDREN)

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

/* Room for a path, or NULL. Not on the stack, see rt_buffer_take. */
static char *path_room(planner *p) {
    return rt_scratch_alloc(p->memory, RT_PATH_SIZE);
}

/* ---- Our variables ---- */

static bool is_variable(const char *entry, const char *name) {
    size_t n = strlen(name);
    return strncmp(entry, name, n) == 0 && entry[n] == '=';
}

/* See channel.h. NULL if there is no memory. */
static char *session_variable(planner *p) {
    char self[24], runtell[24];
    rt_number_text(p->session->self, self);
    rt_number_text(p->session->runtell, runtell);
    char *start = join(p, RT_ENV_SESSION "=", self, ":", runtell);
    return start ? join(p, start, ":", p->session->directory, "") : NULL;
}

/* The caller's environment plus our variables, or NULL. */
static char *const *with_variables(planner *p) {
    const char *theirs = rt_env_get(p->envp, RT_ENV_INSERT);
    char *insert = join(p, RT_ENV_INSERT "=", p->session->library, theirs && *theirs ? ":" : "",
                        theirs ? theirs : "");
    char *session = session_variable(p);
    list env;
    if (!insert || !session || !list_open(p, &env, length_of(p->envp) + 2)) return NULL;
    add(&env, session);
    if (!theirs) add(&env, insert);
    /* In the same place, because the program sees what is left when ours is gone again. */
    for (char *const *e = p->envp; e && *e; e++) {
        add(&env, is_variable(*e, RT_ENV_INSERT) ? insert : *e);
    }
    return env.items;
}

/*
 * The same for the copy of a system program. The original would not see any DYLD_
 * variable, and the copy must not either.
 */
static char *const *with_variables_for_copy(planner *p, const char *original) {
    char *insert = join(p, RT_ENV_INSERT "=", p->session->library, "", "");
    char *session = session_variable(p);
    char *program = join(p, RT_ENV_PROGRAM "=", original, "", "");
    list env;
    if (!insert || !session || !program) return NULL;
    if (!list_open(p, &env, length_of(p->envp) + 3)) return NULL;
    add(&env, insert);
    add(&env, session);
    add(&env, program);
    for (char *const *e = p->envp; e && *e; e++) {
        if (strncmp(*e, "DYLD_", 5) != 0) add(&env, *e);
    }
    return env.items;
}

/* ---- Looking ahead ---- */

/* Looks at a file as the new program would find it. */
static void inspect(planner *p, const char *path, rt_program *out) {
    if (p->directory && path[0] != '/') {
        char *full = path_room(p);
        if (full && rt_absolute(p->directory, path, full)) path = full;
    }
    rt_program_inspect(path, p->memory, out);
}

/* Whether our library loads as soon as this program, or its interpreter, starts. */
static bool will_load(planner *p, const char *path, bool *script) {
    rt_program program;
    inspect(p, path, &program);
    *script = program.kind == RT_PROGRAM_SCRIPT;
    if (*script) inspect(p, program.interpreter[0], &program);
    return program.kind == RT_PROGRAM_LOADS;
}

/* The path itself if there is no memory. */
static const char *absolute(planner *p, const char *path) {
    char *full = path[0] == '/' ? NULL : path_room(p);
    return full && rt_absolute(p->directory, path, full) ? full : path;
}

/*
 * Returns new arguments for env, or NULL if this is not one of the simple cases. env
 * itself does nothing but set variables and replace itself with the program, so some more
 * of them, which the program will not see, change nothing.
 */
static char *const *rewrite_env(planner *p, char *const *argv) {
    const char *path = rt_env_get(p->envp, "PATH");
    char *found = path_room(p);
    size_t i = 1;
    bool script;
    list out;
    if (!argv[0] || !found) return NULL;
    for (; argv[i] && argv[i][0] == '-'; i++) {
        if (strcmp(argv[i], "-i") == 0 || strcmp(argv[i], "-") == 0) path = NULL;
        else return NULL;
    }
    for (; argv[i] && strchr(argv[i], '='); i++) {
        if (strncmp(argv[i], "DYLD_", 5) == 0) return NULL;
        if (is_variable(argv[i], "PATH")) path = argv[i] + 5;
    }
    if (!argv[i] || !rt_find_program(p->directory, path, argv[i], found)) return NULL;
    if (!will_load(p, found, &script)) return NULL;
    char *insert = join(p, RT_ENV_INSERT "=", p->session->library, "", "");
    char *session = session_variable(p);
    char *about = script ? join(p, RT_ENV_SCRIPT "=", absolute(p, found), "", "") : NULL;
    if (!insert || !session || !list_open(p, &out, length_of(argv) + 3)) return NULL;
    for (size_t k = 0; k < i; k++) add(&out, argv[k]);
    add(&out, insert);
    add(&out, session);
    if (about) add(&out, about);
    add_all(&out, argv + i);
    return out.items;
}

/* ---- The plan ---- */

/* Starts the copy of a system tool in its place. */
static bool plan_copy(planner *p, const char *original, char *const *argv) {
    const char *source = rt_copy_source(original);
    char *copy = path_room(p);
    if (!source || !copy || !p->session->copy(p->session, source, copy)) return false;
    char *const *env = with_variables_for_copy(p, original);
    if (!env) return false;
    p->out->path = copy;
    p->out->argv = argv;
    p->out->envp = env;
    p->out->loads = p->out->changed = true;
    return true;
}

static void plan_blind(planner *p, const char *path, char *const *argv, const rt_program *program) {
    char *const *changed = NULL;
    p->out->starts = true;
    if (program->reason == RT_GAP_PROTECTED) {
        /* dyld takes these away from protected programs, before they can see them. */
        if (!program->keeps_env) p->out->names = rt_env_names(p->memory, p->envp, "DYLD_");
        if (strcmp(path, "/usr/bin/env") == 0) changed = rewrite_env(p, argv);
        if (!changed && plan_copy(p, path, argv)) return;
    }
    p->out->blind = path;
    p->out->reason = program->reason;
    p->out->lost = changed ? LOST_HERE : LOST_ALL;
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

/*
 * Finds out what will run and what to report about it. For a script the kernel starts the
 * interpreter with the words after #!, the script and its arguments.
 */
static void describe(planner *p, const char *path, char *const *argv, rt_program *program) {
    rt_plan *out = p->out;
    out->program = absolute(p, path);
    out->args = argv;
    out->names = rt_env_names(p->memory, p->envp, NULL);
    inspect(p, path, program);
    if (program->kind != RT_PROGRAM_SCRIPT) return;
    list l;
    if (!list_open(p, &l, program->interpreter_words + length_of(argv) + 1)) return;
    add_all(&l, program->interpreter);
    add(&l, path);
    if (argv && argv[0]) add_all(&l, argv + 1);
    const char *interpreter = program->interpreter[0];
    inspect(p, interpreter, program);
    /* The kernel does not accept a script as the interpreter of another one. */
    if (program->kind == RT_PROGRAM_SCRIPT || program->kind == RT_PROGRAM_NONE) return;
    out->script = out->program;
    out->program = absolute(p, interpreter);
    out->args = l.items;
}

static void plan_program(planner *p, const rt_program *program) {
    if (program->kind == RT_PROGRAM_BLIND) {
        plan_blind(p, p->out->program, p->out->args, program);
    } else if (program->kind == RT_PROGRAM_LOADS) {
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
    rt_program program;
    memset(out, 0, sizeof *out);
    out->path = path;
    out->argv = argv;
    out->envp = envp;
    describe(&p, path, argv ? argv : nothing, &program);

    /* Set if the caller is another Runtell: programs can only answer to one of them. */
    bool nested = rt_env_get(envp, RT_ENV_SESSION) != NULL;
    if (nested) out->names = rt_env_names(memory, envp, "DYLD_"); /* they are not the user's */
    if (nested || !session->reachable) out->starts = true;
    else plan_program(&p, &program);
    if (out->starts && !out->loads && !out->blind) {
        out->blind = out->program;
        out->reason = RT_GAP_INJECT;
        out->lost = LOST_ALL;
    }
    if (!out->names) out->lost |= RT_LOST_ENV;
}

void rt_plan_fall_back(rt_plan *plan, const char *path, char *const *argv, char *const *envp) {
    plan->path = path;
    plan->argv = argv;
    plan->envp = envp;
    plan->loads = plan->changed = false;
    plan->reason = RT_GAP_INJECT;
    plan->lost = LOST_ALL | (plan->names ? 0 : RT_LOST_ENV);
    if (!plan->blind) plan->blind = plan->program;
}
