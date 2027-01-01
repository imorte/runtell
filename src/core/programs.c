#include "programs.h"

#include "classify.h"
#include "display.h"
#include "secrets.h"

#include <stdlib.h>
#include <string.h>

#define MAX_DEPTH 20 /* bounds the recursion, too */
#define MAX_COLUMNS 100

/* ---- Collecting ---- */

static rt_process *new_process(rt_programs *p) {
    if (p->count == p->capacity) {
        size_t bigger = p->capacity ? p->capacity * 2 : 64;
        rt_process *list = realloc(p->list, bigger * sizeof *list);
        if (!list) return NULL;
        p->list = list;
        p->capacity = bigger;
    }
    rt_process *process = &p->list[p->count++];
    memset(process, 0, sizeof *process);
    process->parent = process->starter = RT_NO_PROCESS;
    return process;
}

static rt_process *process_of(rt_programs *p, uint64_t number) {
    size_t *index = rt_map_add(&p->by_number, number, p->count);
    if (!index) return NULL;
    return *index < p->count ? &p->list[*index] : new_process(p);
}

static void set_parent(rt_programs *p, rt_process *process, size_t parent) {
    p->list[parent].has_children = true;
    process->starter = parent;
    if (p->list[parent].depth == MAX_DEPTH) parent = p->list[parent].parent;
    process->parent = parent;
    process->depth = p->list[parent].depth + 1;
}

/*
 * A parent must have appeared before its child. Real ones have, and in a broken record
 * this keeps processes from being their own ancestors.
 */
static void find_parent(rt_programs *p, rt_process *process, uint64_t number) {
    const size_t *parent = number ? rt_map_find(&p->by_number, number) : NULL;
    if (parent && *parent < (size_t)(process - p->list)) set_parent(p, process, *parent);
}

/* The new program of a process whose old one stays in the tree. */
static rt_process *take_over(rt_programs *p, uint64_t number) {
    size_t *index = rt_map_find(&p->by_number, number);
    rt_process *process = new_process(p);
    if (!index || !process) return NULL;
    set_parent(p, process, *index);
    process->took_over = true;
    p->took_over++;
    *index = p->count - 1;
    return process;
}

static bool same_arguments(const rt_event *a, const rt_event *b) {
    const char *const *x = a->u.process.argv;
    const char *const *y = b->u.process.argv;
    if (!x || !y) return x == y;
    for (; *x && *y; x++, y++) {
        if (strcmp(*x, *y) != 0) return false;
    }
    return *x == *y;
}

/*
 * A new process starts as a copy of its parent, and some observers report that. By then the
 * parent can have replaced itself, but not often: looking at all it ever was takes too long.
 */
static bool is_copy(const rt_programs *p, const rt_process *process) {
    if (process->parent == RT_NO_PROCESS || process->first != process->last) return false;
    const rt_event *own = process->first->event;
    const rt_program *q = p->list[process->parent].last;
    for (int i = 0; q && i < 8; q = q->previous, i++) {
        if (strcmp(q->event->u.process.path, own->u.process.path) != 0) continue;
        if (!own->u.process.argv || same_arguments(q->event, own)) return true;
    }
    return false;
}

static bool add_program(rt_programs *p, rt_process *process, const rt_event *e) {
    rt_program *program = rt_arena_alloc(&p->arena, sizeof *program);
    if (!program) return false;
    if (process->first && is_copy(p, process)) process->first = process->last = NULL;
    program->event = e;
    program->next = NULL;
    program->previous = process->last           ? process->last
                        : process->took_over ? p->list[process->parent].last
                                             : NULL;
    if (process->last) process->last->next = program;
    else process->first = program;
    process->last = program;
    return true;
}

rt_status rt_programs_collect(rt_programs *p, const rt_record *record, rt_error *err) {
    memset(p, 0, sizeof *p);
    for (size_t i = 0; i < record->count; i++) {
        const rt_event *e = &record->events[i];
        rt_process *process = process_of(p, e->proc);
        if (!process) return rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
        if (e->type == RT_EVENT_EXIT) process->exit = e;
        if (e->type != RT_EVENT_PROCESS) continue;
        if (!process->first) {
            find_parent(p, process, e->u.process.parent);
        } else if (process->has_children && process->depth < MAX_DEPTH) {
            process = take_over(p, e->proc);
        }
        if (!process || !add_program(p, process, e)) {
            return rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
        }
    }
    for (size_t i = p->count; i-- > 0;) {
        if (p->list[i].took_over) p->list[p->list[i].parent].exit = p->list[i].exit;
    }
    /* Children of a process nobody saw starting have no known parent. */
    for (size_t i = 0; i < p->count; i++) {
        rt_process *process = &p->list[i];
        if (process->parent != RT_NO_PROCESS && !p->list[process->parent].first) {
            process->parent = RT_NO_PROCESS;
        }
        if (process->starter != RT_NO_PROCESS && !p->list[process->starter].first) {
            process->starter = RT_NO_PROCESS;
        }
        process->depth = 0;
        if (process->parent != RT_NO_PROCESS) process->depth = p->list[process->parent].depth + 1;
        p->unseen += !process->first;
    }
    return RT_OK;
}

void rt_programs_free(rt_programs *p) {
    rt_arena_free(&p->arena);
    rt_map_free(&p->by_number);
    free(p->list);
    memset(p, 0, sizeof *p);
}

const char *rt_programs_path(const rt_programs *p, uint64_t process) {
    const size_t *index = rt_map_find(&p->by_number, process);
    if (!index || !p->list[*index].last) return NULL;
    return p->list[*index].last->event->u.process.path;
}

/* ---- What could not be seen ---- */

/* Looking further takes too long if a program has a million arguments. */
#define MOST_OPTIONS 32

const char *rt_gap_name(const rt_programs *p, const rt_event *e) {
    const char *what = e->u.gap.what;
    if (!what) what = rt_programs_path(p, e->proc);
    return what ? what : "an unknown program";
}

/*
 * `make` of macOS asks xcodebuild where the real `make` is and whether somebody has accepted the
 * licence, if it does not know that from before. The answer is all that comes of it.
 */
static bool is_question(const rt_programs *p, const rt_event *e) {
    size_t *index = rt_map_find(&p->by_number, e->proc);
    const rt_program *program = index ? p->list[*index].last : NULL;
    const char *const *argv = program ? program->event->u.process.argv : NULL;
    if (!argv || !argv[0] || strcmp(rt_base_name(program->event->u.process.path), "xcodebuild")) {
        return false;
    }
    for (size_t i = 1; i < MOST_OPTIONS && argv[i]; i++) {
        if (strcmp(argv[i], "-find") == 0 || strcmp(argv[i], "-version") == 0) return true;
        if (strcmp(argv[i], "-license") == 0) {
            return argv[i + 1] && (strcmp(argv[i + 1], "check") == 0 ||
                                   strcmp(argv[i + 1], "status") == 0);
        }
    }
    return false;
}

bool rt_gap_matters(const rt_programs *p, const rt_event *e) {
    static const char *const harmless[] = {
        "arch",   "basename", "clear",   "date",  "dirname", "echo",    "expr",     "false",
        "getconf", "groups",  "hostname", "id",   "locale",  "logname", "printenv", "printf",
        "pwd",    "seq",      "sleep",   "sw_vers", "sysctl", "tput",   "true",     "tty",
        "uname",  "uptime",   "vm_stat", "whoami", "yes",
    };
    const char *path = rt_gap_name(p, e);
    /* Even a program that does nothing can have arguments worth comparing. */
    if (e->u.gap.lost & RT_LOST_ARGUMENTS) return true;
    if (is_question(p, e)) return false;
    if (rt_classify(path) != RT_CLASS_SYSTEM) return true;
    const char *name = rt_base_name(path);
    if (strcmp(name, "env") == 0) return (e->u.gap.lost & RT_LOST_CHILDREN) != 0;
    for (size_t i = 0; i < sizeof harmless / sizeof *harmless; i++) {
        if (strcmp(name, harmless[i]) == 0) return false;
    }
    return true;
}

/* ---- Showing ---- */

/*
 * Where in the arguments of an interpreter the script begins, or NULL. Only a few options can be
 * in front of it.
 */
static const char *const *find_script(const char *script, const char *const *argv) {
    for (size_t i = 1; i < MOST_OPTIONS && script && argv && argv[0] && argv[i]; i++) {
        if (strcmp(rt_base_name(argv[i]), rt_base_name(script)) == 0) return argv + i;
    }
    return NULL;
}

const char *const *rt_program_arguments(const rt_event *e) {
    const char *const *argv = e->u.process.argv;
    const char *const *script = find_script(e->u.process.script, argv);
    return script ? script : argv;
}

const char *rt_program_path(const rt_event *e) {
    const char *const *argv = rt_program_arguments(e);
    if (e->u.process.script && argv == e->u.process.argv) return e->u.process.script;
    return argv && argv[0] && argv[0][0] ? argv[0] : e->u.process.path;
}

static const char *name_of(const rt_event *e) {
    return rt_base_name(rt_program_path(e));
}

/* Hides secrets in the whole path: without what is before it, `user:x` looks harmless. */
void rt_show_program(rt_text *out, const rt_event *e, bool arguments, size_t columns) {
    rt_text masked = {0};
    rt_mask_string(rt_program_path(e), &masked);
    rt_show_command(out, rt_base_name(rt_text_string(&masked)),
                    arguments ? rt_program_arguments(e) : NULL, columns);
    if (masked.failed) out->failed = true;
    rt_text_free(&masked);
}

static bool has_failed(const rt_process *process) {
    return process->exit && (process->exit->u.exit.signal || process->exit->u.exit.code);
}

/* With the full path. */
static void show_everything(rt_text *out, const rt_event *e) {
    rt_show_command(out, NULL, e->u.process.argv, RT_NO_LIMIT);
    if (!e->u.process.argv) rt_show_path(out, e->u.process.path, false);
    else {
        rt_text_put(out, "  [");
        rt_show_path(out, e->u.process.path, false);
        rt_text_putc(out, ']');
    }
}

static void show_process(rt_text *out, const rt_process *process, bool all) {
    if (all) {
        for (const rt_program *q = process->first; q; q = q->next) {
            if (q != process->first) rt_text_put(out, "  then  ");
            show_everything(out, q->event);
        }
        if (!process->first) rt_text_put(out, "(start not recorded)");
    } else {
        const rt_event *first = process->first->event, *last = process->last->event;
        rt_show_program(out, last, true, MAX_COLUMNS);
        /*
         * `#!/usr/bin/env node`: that the script came by way of `env` is no news, nor that `make`
         * of macOS looks for the real `make`.
         */
        if (first != last && !find_script(first->u.process.script, last->u.process.argv) &&
            strcmp(name_of(first), name_of(last)) != 0) {
            rt_text_put(out, "  (via ");
            rt_show_program(out, first, false, MAX_COLUMNS);
            rt_text_putc(out, ')');
        }
    }
    if (has_failed(process)) {
        rt_text_put(out, "  -> ");
        rt_show_exit(out, process->exit->u.exit.code, process->exit->u.exit.signal);
    }
}

/*
 * Processes with the same name that were started from the same place. Those that failed
 * are kept apart: one failure among a hundred successes is what matters.
 */
typedef struct group {
    const rt_process *process; /* the first one */
    const char *name;
    size_t count;
    size_t took_over; /* how many of them are not processes of their own */
    bool failed;
    bool identical; /* the arguments are the same, too */
    struct group *children;
    struct group *next;
    size_t depth;
    bool shown;
} group;

typedef struct grouping {
    rt_programs *programs;
    const size_t *first_child; /* by process index */
    const size_t *next_child;
    size_t per_depth[MAX_DEPTH + 1];
    bool failed;
} grouping;

typedef struct member {
    size_t index;
    const char *name;
    bool failed;
} member;

static int by_kind(const void *a, const void *b) {
    const member *x = a, *y = b;
    int order = strcmp(x->name, y->name);
    return order ? order : (int)x->failed - (int)y->failed;
}

static int by_kind_and_index(const void *a, const void *b) {
    const member *x = a, *y = b;
    int order = by_kind(a, b);
    return order ? order : x->index < y->index ? -1 : x->index > y->index;
}

static member make_member(const grouping *g, size_t index) {
    const rt_process *process = &g->programs->list[index];
    member m = {index, name_of(process->last->event), has_failed(process)};
    return m;
}

static int by_appearance(const void *a, const void *b) {
    const group *const *x = a;
    const group *const *y = b;
    return (*x)->process < (*y)->process ? -1 : (*x)->process > (*y)->process;
}

static void *allocate(grouping *g, size_t size) {
    void *p = g->failed ? NULL : rt_arena_alloc(&g->programs->arena, size);
    if (!p) g->failed = true;
    return p;
}

/* Turns `count` processes into groups, then does the same with all their children. */
static group *make_groups(grouping *g, member *members, size_t count, size_t depth) {
    group **groups = allocate(g, (count + 1) * sizeof *groups);
    size_t n = 0;
    if (!groups || count == 0) return NULL;
    qsort(members, count, sizeof *members, by_kind_and_index);
    for (size_t i = 0, end; i < count; i = end) {
        size_t children = 0;
        group *made = allocate(g, sizeof *made);
        if (!made) return NULL;
        memset(made, 0, sizeof *made);
        made->process = &g->programs->list[members[i].index];
        made->name = members[i].name;
        made->failed = members[i].failed;
        made->identical = true;
        made->depth = depth;
        for (end = i; end < count && by_kind(&members[i], &members[end]) == 0; end++) {
            size_t index = members[end].index;
            made->count++;
            made->took_over += g->programs->list[index].took_over;
            made->identical = made->identical &&
                              same_arguments(made->process->last->event,
                                             g->programs->list[index].last->event);
            size_t child = g->first_child[index];
            for (; child != RT_NO_PROCESS; child = g->next_child[child]) children++;
        }
        member *next = allocate(g, (children + 1) * sizeof *next);
        if (!next) return NULL;
        children = 0;
        for (size_t j = i; j < end; j++) {
            size_t child = g->first_child[members[j].index];
            for (; child != RT_NO_PROCESS; child = g->next_child[child]) {
                next[children++] = make_member(g, child);
            }
        }
        made->children = make_groups(g, next, children, depth + 1);
        g->per_depth[depth]++;
        groups[n++] = made;
    }
    qsort(groups, n, sizeof *groups, by_appearance);
    for (size_t i = 0; i + 1 < n; i++) groups[i]->next = groups[i + 1];
    return groups[0];
}

/* Marks the first `*left` groups that are `depth` levels deep. */
static void choose(group *first, size_t depth, size_t *left) {
    for (group *it = first; it && *left; it = it->next) {
        if (it->depth == depth) {
            it->shown = true;
            --*left;
        } else {
            choose(it->children, depth, left);
        }
    }
}

typedef struct leftover {
    size_t count;
    size_t failed;
} leftover;

static void show_groups(rt_text *out, const group *first, leftover *rest) {
    for (const group *it = first; it; it = it->next) {
        if (!it->shown) {
            rest->count += it->count - it->took_over;
            rest->failed += it->failed ? it->count : 0;
        } else {
            rt_text_format(out, "  %*s", (int)(2 * it->depth), "");
            if (it->count == 1) {
                show_process(out, it->process, false);
            } else {
                const rt_event *e = it->process->last->event;
                rt_show_program(out, e, it->identical, MAX_COLUMNS);
                rt_text_format(out, "  x%zu%s", it->count, it->failed ? "  -> failed" : "");
            }
            rt_text_putc(out, '\n');
        }
        show_groups(out, it->children, rest);
    }
}

static void show_grouped(rt_programs *p, rt_text *out, const size_t *first_child,
                         const size_t *next_child, size_t lines) {
    grouping g = {p, first_child, next_child, {0}, false};
    size_t count = 0;
    leftover rest = {0, 0};
    member *top = allocate(&g, (p->count + 1) * sizeof *top);
    size_t i = top ? first_child[p->count] : RT_NO_PROCESS;
    for (; i != RT_NO_PROCESS; i = next_child[i]) {
        top[count++] = make_member(&g, i);
    }
    group *groups = top ? make_groups(&g, top, count, 0) : NULL;
    if (g.failed) {
        out->failed = true;
        return;
    }
    size_t total = 0;
    for (size_t depth = 0; depth <= MAX_DEPTH; depth++) total += g.per_depth[depth];
    size_t left = total <= lines ? total : lines - 1; /* one line for "and more" */
    for (size_t depth = 0; depth <= MAX_DEPTH && left; depth++) choose(groups, depth, &left);
    show_groups(out, groups, &rest);
    if (rest.count) {
        rt_text_put(out, "  and ");
        rt_show_count(out, rest.count, "more process", "more processes");
        if (rest.failed) rt_text_format(out, ", %zu failed", rest.failed);
        rt_text_putc(out, '\n');
    }
}

static void show_each(const rt_programs *p, rt_text *out, const size_t *first_child,
                      const size_t *next_child, size_t index, bool all) {
    for (; index != RT_NO_PROCESS; index = next_child[index]) {
        const rt_process *process = &p->list[index];
        rt_text_format(out, "  %*s", (int)(2 * process->depth), "");
        show_process(out, process, all);
        rt_text_putc(out, '\n');
        show_each(p, out, first_child, next_child, first_child[index], all);
    }
}

void rt_programs_show(rt_programs *p, rt_text *out, size_t lines) {
    size_t seen = p->count - p->unseen;
    if (p->count == 0) return;
    /* Lists of children. The last element stands for "no parent". */
    size_t *first_child = malloc((p->count + 1) * sizeof *first_child);
    size_t *next_child = malloc((p->count + 1) * sizeof *next_child);
    if (first_child && next_child) {
        for (size_t i = 0; i <= p->count; i++) first_child[i] = RT_NO_PROCESS;
        for (size_t i = p->count; i-- > 0;) {
            size_t parent = p->list[i].parent;
            size_t *slot = &first_child[parent == RT_NO_PROCESS ? p->count : parent];
            /* A process nobody saw starting is shown only with everything else. */
            if (!p->list[i].first && lines != RT_NO_LIMIT) continue;
            next_child[i] = *slot;
            *slot = i;
        }
        if (seen <= lines) {
            show_each(p, out, first_child, next_child, first_child[p->count], lines == RT_NO_LIMIT);
        } else {
            show_grouped(p, out, first_child, next_child, lines);
        }
    } else {
        out->failed = true;
    }
    free(first_child);
    free(next_child);
}
