/*
 * Which process of one run is which one of the other: the numbers are different every time, and
 * with several at once the order is, too. What counts is who started it, its name and its
 * arguments.
 */
#include "compare.h"

#include "classify.h"
#include "display.h"
#include "secrets.h"

#include <stdlib.h>
#include <string.h>

#define COLUMNS 60 /* of a command */

/* A process can have run other programs before: `sh`, or a script that chooses a version. */
#define LONGEST_WAY 8

static const rt_process *process_at(const rt_comparison *c, int side, size_t index) {
    return &c->sides[side].programs.list[index];
}

/* ---- Finding pairs ---- */

/*
 * Exactly: paths made up by the run and ports become patterns. Loosely: everything that looks as
 * if it was different every time does. The name itself comes from elsewhere.
 */
typedef enum likeness {
    LIKE_LOOSELY, LIKE_EXACTLY, LIKE_LITERALLY, LIKE_CHILDREN, LIKE_NAME
} likeness;

static bool has_process_numbers(const rt_event *e) {
    const char *name = rt_base_name(rt_program_path(e));
    const char *const *argv = rt_program_arguments(e);
    if (strcmp(name, "kill") == 0 || strcmp(name, "taskkill.exe") == 0) return true;
    /* sh -c "kill 812" */
    return argv && argv[0] && argv[1] && argv[2] && strcmp(argv[1], "-c") == 0 &&
           strncmp(argv[2], "kill ", 5) == 0;
}

static uint64_t hash_arguments(rt_comparison *c, int side, const rt_event *e, likeness how) {
    const char *const *argv = rt_program_arguments(e);
    const bool numbers = how == LIKE_LOOSELY && has_process_numbers(e);
    uint64_t key = 0;
    rt_text text = {0}, loose = {0};
    for (size_t i = 1; argv && argv[0] && argv[i]; i++) {
        if (how == LIKE_LITERALLY) {
            key = rt_hash(key, argv[i], strlen(argv[i]) + 1);
            continue;
        }
        rt_text_clear(&text);
        rt_made_argument(&c->sides[side].made, argv[i], &text);
        if (how == LIKE_LOOSELY) {
            rt_text_clear(&loose);
            rt_made_loosely(&c->sides[side].made, rt_text_string(&text), numbers, &loose);
        }
        const rt_text *one = how == LIKE_LOOSELY ? &loose : &text;
        key = rt_hash(key, rt_text_string(one), one->length + 1);
    }
    if (text.failed || loose.failed) c->out.failed = true;
    rt_text_free(&text);
    rt_text_free(&loose);
    return key;
}

typedef struct kin {
    uint64_t name;
    uint64_t arguments[LIKE_LITERALLY + 1]; /* by likeness */
    uint64_t children; /* independent of the order in which the children started */
    size_t next; /* next candidate for the same key during one pass */
} kin;

typedef struct pairing {
    rt_comparison *c;
    kin *kin[2]; /* by index of a process */
    /*
     * How many parents a process has. One that a shell has started counts as if it had replaced
     * the shell if it did so in the other run: the lowest bit says that.
     */
    size_t *levels[2];
} pairing;

/* Parents come before their children. */
static void find_levels(pairing *p, int side) {
    const rt_programs *programs = &p->c->sides[side].programs;
    size_t *levels = p->levels[side];
    for (size_t i = 0; i < programs->count; i++) {
        const size_t parent = programs->list[i].parent;
        const bool raised = levels[i] & 1;
        const size_t level = parent == RT_NO_PROCESS ? 0 : (levels[parent] >> 1) + !raised;
        levels[i] = level << 1 | raised;
    }
}

static uint64_t hash_number(uint64_t start, uint64_t number) {
    return rt_hash(start, &number, sizeof number);
}

/* `python3.12`, `Python` and `python.exe` are the same program. */
static uint64_t hash_program(const rt_event *e) {
    const char *name = rt_base_name(rt_program_path(e));
    uint64_t key = 0;
    size_t length = strlen(name);
    if (length > 4 && strcmp(name + length - 4, ".exe") == 0) length -= 4;
    size_t end = length;
    while (end && strchr("0123456789.-", name[end - 1])) end--;
    if (!end) end = length;
    for (size_t i = 0; i < end; i++) {
        char c = name[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        key = rt_hash(key, &c, 1);
    }
    return key;
}

static bool is_free(const pairing *p, int side, size_t index, size_t depth) {
    const rt_process *process = process_at(p->c, side, index);
    return process->first && p->levels[side][index] >> 1 == depth &&
           p->c->sides[side].partner[index] == RT_NO_PROCESS;
}

/*
 * What two processes must have in common. The parent is that of the second run. Returns false if
 * the parent has no partner.
 */
static bool key_of(const pairing *p, int side, size_t index, likeness how, uint64_t *key) {
    const rt_process *process = process_at(p->c, side, index);
    size_t parent = process->parent;
    if (parent != RT_NO_PROCESS) {
        size_t partner = p->c->sides[side].partner[parent];
        if (partner == RT_NO_PROCESS) return false;
        if (!side) parent = partner;
    }
    const kin *k = &p->kin[side][index];
    *key = hash_number(hash_number(0, parent), k->name);
    if (how == LIKE_CHILDREN) {
        *key = hash_number(hash_number(*key, k->arguments[LIKE_LITERALLY]), k->children);
        /* A command started directly can also occur as the last command of a shell.
         * Leave the latter available for a shell that stayed in the other run. */
        if (process->first != process->last) {
            const rt_event *first = process->first->event;
            *key = hash_number(*key, hash_program(first));
            *key = hash_number(*key, hash_arguments(p->c, side, first, LIKE_LITERALLY));
        }
    } else if (how != LIKE_NAME) {
        *key = hash_number(*key, k->arguments[how]);
    }
    return true;
}

/* Add in reverse order so the first of several equal candidates is taken first. */
static bool add_candidate(rt_map *heads, uint64_t key, kin *list, size_t index) {
    size_t *head = rt_map_add(heads, key, RT_NO_PROCESS);
    if (!head) return false;
    list[index].next = *head;
    *head = index;
    return true;
}

static size_t take_candidate(rt_map *heads, uint64_t key, const kin *list) {
    size_t *head = rt_map_find(heads, key);
    if (!head || *head == RT_NO_PROCESS) return RT_NO_PROCESS;
    size_t index = *head;
    *head = list[index].next;
    return index;
}

static bool pair_equal(pairing *p, size_t depth, likeness how) {
    rt_map seen = {NULL, 0, 0};
    rt_side *sides = p->c->sides;
    bool ok = true;
    for (size_t i = sides[0].programs.count; i-- > 0 && ok;) {
        uint64_t key;
        if (!is_free(p, 0, i, depth) || !key_of(p, 0, i, how, &key)) continue;
        ok = add_candidate(&seen, key, p->kin[0], i);
    }
    for (size_t i = 0; i < sides[1].programs.count && ok && seen.count; i++) {
        uint64_t key;
        if (!is_free(p, 1, i, depth) || !key_of(p, 1, i, how, &key)) continue;
        size_t partner = take_candidate(&seen, key, p->kin[0]);
        if (partner == RT_NO_PROCESS) continue;
        sides[1].partner[i] = partner;
        sides[0].partner[partner] = i;
    }
    rt_map_free(&seen);
    return ok;
}

/*
 * With other arguments only if there is no doubt: one left with this name on both sides. Of
 * thirty compilers nobody can tell.
 */
static bool pair_similar(pairing *p, size_t depth) {
    rt_map only[2] = {{NULL, 0, 0}, {NULL, 0, 0}}; /* key -> index, or RT_NO_PROCESS if several */
    rt_side *sides = p->c->sides;
    bool ok = true;
    for (int side = 0; side < 2; side++) {
        for (size_t i = 0; i < sides[side].programs.count && ok; i++) {
            uint64_t key;
            if (!is_free(p, side, i, depth) || !key_of(p, side, i, LIKE_NAME, &key)) continue;
            size_t *index = rt_map_add(&only[side], key, i);
            if (index && *index != i) *index = RT_NO_PROCESS;
            ok = index != NULL;
        }
    }
    for (size_t i = 0; i < sides[1].programs.count && ok; i++) {
        uint64_t key;
        if (!is_free(p, 1, i, depth) || !key_of(p, 1, i, LIKE_NAME, &key)) continue;
        const size_t *a = rt_map_find(&only[0], key), *b = rt_map_find(&only[1], key);
        if (!a || !b || *a == RT_NO_PROCESS || *b == RT_NO_PROCESS) continue;
        sides[1].partner[i] = *a;
        sides[0].partner[*a] = i;
    }
    rt_map_free(&only[0]);
    rt_map_free(&only[1]);
    return ok;
}

static uint64_t with_child(uint64_t key, const kin *child) {
    return hash_number(hash_number(key, child->name), child->arguments[LIKE_EXACTLY]);
}

/*
 * After `sh -c "node test.js"` some shells replace themselves with node, others start it. So a
 * process that was a shell first can be two in the other run: one that has stayed the shell, and
 * its child.
 */
static bool pair_replaced(pairing *p, size_t depth, int side) {
    rt_side *own = &p->c->sides[side], *other = &p->c->sides[!side];
    /* Most builds have no unmatched exec at this depth. */
    size_t start = 0;
    for (; start < own->programs.count; start++) {
        const rt_process *process = &own->programs.list[start];
        if (process->first != process->last && is_free(p, side, start, depth)) break;
    }
    if (start == own->programs.count || !other->programs.count) return true;

    /* Several identical shells can run different commands. Index each shell together
     * with its child, keeping equal candidates in the order they started. */
    rt_map children = {NULL, 0, 0};
    kin *candidates = p->kin[!side];
    bool ok = true;
    for (size_t i = other->programs.count; i-- > 0 && ok;) {
        size_t shell = other->programs.list[i].parent;
        uint64_t key;
        if (shell == RT_NO_PROCESS || !is_free(p, !side, i, depth + 1) ||
            !is_free(p, !side, shell, depth) || !key_of(p, !side, shell, LIKE_EXACTLY, &key)) {
            continue;
        }
        ok = add_candidate(&children, with_child(key, &candidates[i]), candidates, i);
    }
    for (size_t i = start; i < own->programs.count && ok && children.count; i++) {
        const rt_process *process = &own->programs.list[i];
        if (process->first == process->last || !is_free(p, side, i, depth)) continue;
        const kin last = p->kin[side][i];
        const rt_program *q = process->first;
        for (int way = 0; q != process->last && way < LONGEST_WAY; q = q->next, way++) {
            uint64_t key;
            p->kin[side][i].name = hash_program(q->event);
            p->kin[side][i].arguments[LIKE_EXACTLY] =
                hash_arguments(p->c, side, q->event, LIKE_EXACTLY);
            if (!key_of(p, side, i, LIKE_EXACTLY, &key)) continue;
            key = with_child(key, &last);
            /* A shell can already be paired through another of its children. */
            size_t child = take_candidate(&children, key, candidates);
            while (child != RT_NO_PROCESS &&
                   other->partner[other->programs.list[child].parent] != RT_NO_PROCESS) {
                child = take_candidate(&children, key, candidates);
            }
            if (child == RT_NO_PROCESS) continue;
            size_t shell = other->programs.list[child].parent;
            own->partner[i] = child;
            other->partner[child] = i;
            other->partner[shell] = i;
            p->levels[!side][child] |= 1;
            break;
        }
        p->kin[side][i] = last;
    }
    rt_map_free(&children);
    return ok;
}

static bool find_pairs(pairing *p) {
    rt_side *sides = p->c->sides;
    size_t deepest = 0;
    for (int side = 0; side < 2; side++) {
        const rt_programs *programs = &sides[side].programs;
        p->kin[side] = calloc(programs->count + 1, sizeof(kin));
        p->levels[side] = calloc(programs->count + 1, sizeof(size_t));
        sides[side].partner = malloc((programs->count + 1) * sizeof(size_t));
        if (!p->kin[side] || !p->levels[side] || !sides[side].partner) return false;
        for (size_t i = 0; i < programs->count; i++) {
            const rt_process *process = &programs->list[i];
            sides[side].partner[i] = RT_NO_PROCESS;
            if (process->depth > deepest) deepest = process->depth;
            if (!process->last) continue;
            p->kin[side][i].name = hash_program(process->last->event);
            for (int how = LIKE_LOOSELY; how <= LIKE_LITERALLY; how++) {
                p->kin[side][i].arguments[how] =
                    hash_arguments(p->c, side, process->last->event, (likeness)how);
            }
            if (process->parent != RT_NO_PROCESS) {
                p->kin[side][process->parent].children += with_child(0, &p->kin[side][i]);
            }
        }
    }
    /* The commands themselves belong together, whatever they are. */
    if (sides[0].programs.count && sides[1].programs.count) {
        sides[0].partner[0] = sides[1].partner[0] = 0;
    }
    for (size_t depth = 0; depth <= deepest; depth++) {
        find_levels(p, 0);
        find_levels(p, 1);
        /* Prefer matching children, whether the shell stayed or was replaced. Only then
         * pair identical commands whose children differ. */
        if (!pair_equal(p, depth, LIKE_CHILDREN) || !pair_replaced(p, depth, 0) ||
            !pair_replaced(p, depth, 1) || !pair_equal(p, depth, LIKE_LITERALLY) ||
            !pair_equal(p, depth, LIKE_EXACTLY) || !pair_equal(p, depth, LIKE_LOOSELY) ||
            !pair_similar(p, depth)) {
            return false;
        }
    }
    return true;
}

/* ---- Comparing them ---- */

static void put_command(rt_text *out, const rt_event *e, bool arguments) {
    rt_show_program(out, e, arguments, COLUMNS);
}

static const char *file_of(const rt_event *e) {
    return e->u.process.script ? e->u.process.script : e->u.process.path;
}

/* Several rows can be the same. Then it is about the first ones. */
static void set_processes(rt_row *row, const size_t pair[2]) {
    if (row && row->times == 1) memcpy(row->process, pair, sizeof row->process);
}

/* `node` was another file. That the same path led to another one is found by compare_contents. */
static void compare_paths(rt_comparison *c, const size_t pair[2], const char *a, const char *b) {
    rt_text name = {0}, first = {0}, second = {0}, ignored = {0};
    if (!c->same_system || strcmp(a, b) == 0) return;
    if (rt_made_by_run(&c->sides[0].made, a) || rt_made_by_run(&c->sides[1].made, b)) return;
    const bool same = rt_find_content(&c->sides[0], a) && rt_find_content(&c->sides[1], b) &&
                      !rt_contents_differ(c, a, b, &ignored);
    rt_text_free(&ignored);
    if (same) return;
    rt_show_base_name(&name, b);
    rt_show_path(&first, a, false);
    rt_show_path(&second, b, false);
    set_processes(rt_rows_add_both(&c->programs, 0, &name, &first, &second), pair);
}

/* The program, or the script and the program that runs it. */
static void compare_programs(rt_comparison *c, const size_t pair[2], const rt_event *a,
                             const rt_event *b) {
    const bool scripts = a->u.process.script && b->u.process.script;
    compare_paths(c, pair, file_of(a), file_of(b));
    if (scripts) compare_paths(c, pair, a->u.process.path, b->u.process.path);
}

/* Programs and scripts that ran in either run, whether or not their processes have a partner. */
static void compare_contents(rt_comparison *c) {
    const rt_record *first = c->sides[0].record;
    for (size_t i = 0; i < first->content_count; i++) {
        const char *path = first->contents[i].path;
        rt_text name = {0}, what = {0};
        if (!rt_is_program(c, path)) continue;
        if (!c->same_system && rt_classify(path) != RT_CLASS_OTHER) continue;
        if (!rt_contents_differ(c, path, path, &what)) continue;
        rt_show_path(&name, path, false);
        /* What belongs to the user first: a new version of `ls` is hardly ever the reason. */
        rt_rows_add(&c->programs, rt_classify(path) == RT_CLASS_OTHER ? 0 : 1, &name, &what);
    }
}

static bool find_program_files(rt_side *s) {
    for (size_t i = 0; i < s->record->count; i++) {
        const rt_event *e = &s->record->events[i];
        if (e->type != RT_EVENT_PROCESS) continue;
        const char *paths[] = {e->u.process.path, e->u.process.script};
        for (int k = 0; k < 2; k++) {
            if (!paths[k]) continue;
            if (!rt_map_add(&s->program_files, rt_hash(0, paths[k], strlen(paths[k])), 1)) {
                return false;
            }
        }
    }
    return true;
}

bool rt_is_program(const rt_comparison *c, const char *path) {
    const uint64_t key = rt_hash(0, path, strlen(path));
    return rt_map_find(&c->sides[0].program_files, key) ||
           rt_map_find(&c->sides[1].program_files, key);
}

/* Whether it was the same program there. `sh` is dash on one computer and bash on the next. */
static bool came_through(const rt_process *process, const rt_event *program) {
    const char *path = file_of(program), *name = rt_base_name(rt_program_path(program));
    const bool of_system = rt_classify(path) == RT_CLASS_SYSTEM;
    int i = 0;
    for (const rt_program *q = process->first; q && i < LONGEST_WAY; q = q->next, i++) {
        const char *other = file_of(q->event);
        if (strcmp(other, path) == 0) return true;
        if (of_system && rt_classify(other) == RT_CLASS_SYSTEM &&
            strcmp(rt_base_name(rt_program_path(q->event)), name) == 0) {
            return true;
        }
    }
    return false;
}

/* On another system it is in another place, and nobody has put it there on purpose. */
static bool is_same_way(const rt_comparison *c, int side, const rt_process *other,
                        const rt_event *program) {
    const char *path = file_of(program);
    if (came_through(other, program) || rt_made_by_run(&c->sides[side].made, path)) return true;
    /* The other process can have been started by a shell that did not replace itself. */
    if (other->parent != RT_NO_PROCESS &&
        came_through(&c->sides[!side].programs.list[other->parent], program)) {
        return true;
    }
    return !c->same_system && rt_classify(path) != RT_CLASS_OTHER;
}

static void compare_ways(rt_comparison *c, const size_t numbers[2],
                         const rt_process *const pair[2]) {
    for (int side = 0; side < 2; side++) {
        const rt_program *q = pair[side]->first;
        for (int i = 0; q && q != pair[side]->last && i < LONGEST_WAY; q = q->next, i++) {
            rt_text name = {0}, what = {0};
            if (is_same_way(c, side, pair[!side], q->event)) continue;
            put_command(&name, pair[side]->last->event, false);
            rt_text_put(&what, "via ");
            rt_show_path(&what, file_of(q->event), false);
            if (what.failed) c->out.failed = true;
            set_processes(rt_rows_add_single(&c->programs, 2, &name, rt_text_string(&what), side),
                          numbers);
            rt_text_free(&what);
        }
    }
}

/* Whether two arguments are the same after the made up names have been replaced. */
static bool same_argument(rt_comparison *c, const rt_event *const pair[2], const char *a,
                          const char *b, likeness how) {
    const char *arguments[2] = {a, b};
    rt_text shown[2] = {{0}, {0}};
    if (strcmp(a, b) == 0) return true;
    for (int side = 0; side < 2; side++) {
        const rt_made *made = &c->sides[side].made;
        rt_text exact = {0};
        rt_made_argument(made, arguments[side], &exact);
        if (how == LIKE_LOOSELY) {
            rt_made_loosely(made, rt_text_string(&exact), has_process_numbers(pair[side]),
                            &shown[side]);
        } else {
            rt_text_put(&shown[side], rt_text_string(&exact));
        }
        if (exact.failed || shown[side].failed) c->out.failed = true;
        rt_text_free(&exact);
    }
    bool same = strcmp(rt_text_string(&shown[0]), rt_text_string(&shown[1])) == 0;
    rt_text_free(&shown[0]);
    rt_text_free(&shown[1]);
    return same;
}

/* A command that is one long argument, as after `sh -c`: from the first word that differs. */
static const char *skip_same_words(const char *a, const char *b) {
    size_t word = 0;
    for (size_t i = 0; a[i] && a[i] == b[i]; i++) {
        if (a[i] == ' ') word = i + 1;
    }
    return a + word;
}

/*
 * Shows only the arguments between the first and the last that differ. Returns false if there is
 * none.
 */
static bool show_arguments(rt_comparison *c, const size_t numbers[2],
                           const rt_event *const pair[2], likeness how, rt_rows *rows) {
    const char *const *lists[2] = {rt_program_arguments(pair[0]), rt_program_arguments(pair[1])};
    size_t start = 1, counts[2] = {0, 0};
    for (int side = 0; side < 2; side++) {
        if (!lists[side] || !lists[side][0]) return false;
        while (lists[side][counts[side]]) counts[side]++;
    }
    while (start < counts[0] && start < counts[1] &&
           same_argument(c, pair, lists[0][start], lists[1][start], how)) {
        start++;
    }
    while (counts[0] > start && counts[1] > start &&
           same_argument(c, pair, lists[0][counts[0] - 1], lists[1][counts[1] - 1], how)) {
        counts[0]--;
        counts[1]--;
    }
    if (counts[0] == start && counts[1] == start) return false;
    rt_text name = {0}, shown[2] = {{0}, {0}}, masked[2] = {{0}, {0}};
    const bool one_each = counts[0] == start + 1 && counts[1] == start + 1;
    for (int side = 0; side < 2; side++) {
        /* What an argument is can depend on the ones before: `--password x`. */
        rt_mask_state mask = {0};
        for (size_t i = 0; i < counts[side] && shown[side].length < COLUMNS; i++) {
            rt_text_clear(&masked[side]);
            rt_mask_argument(&mask, lists[side][i], &masked[side]);
            if (i < start || one_each) continue;
            if (i > start) rt_text_putc(&shown[side], ' ');
            rt_show_shortened(&shown[side], rt_text_string(&masked[side]),
                              COLUMNS - shown[side].length);
        }
    }
    for (int side = 0; side < 2; side++) {
        const char *own = rt_text_string(&masked[side]), *other = rt_text_string(&masked[!side]);
        if (one_each) rt_show_shortened(&shown[side], skip_same_words(own, other), COLUMNS);
        if (masked[side].failed) c->out.failed = true;
    }
    rt_text_free(&masked[0]);
    rt_text_free(&masked[1]);
    put_command(&name, pair[1], false);
    rt_row *row;
    if (counts[0] > start && counts[1] > start) {
        row = rt_rows_add_both(rows, 1, &name, &shown[0], &shown[1]);
    } else {
        const int side = counts[1] > start;
        rt_text what = {0};
        rt_text_put(&what, "with ");
        rt_text_put(&what, rt_text_string(&shown[side]));
        if (what.failed || shown[side].failed) c->out.failed = true;
        row = rt_rows_add_single(rows, 1, &name, rt_text_string(&what), side);
        rt_text_free(&what);
        rt_text_free(&shown[0]);
        rt_text_free(&shown[1]);
    }
    set_processes(row, numbers);
    return true;
}

/* What looks as if it was different every time is only counted. */
static void compare_arguments(rt_comparison *c, const size_t numbers[2],
                              const rt_event *const pair[2]) {
    if (show_arguments(c, numbers, pair, LIKE_LOOSELY, &c->processes)) return;
    show_arguments(c, numbers, pair, LIKE_EXACTLY, &c->left_arguments);
}

static bool same_exit(const rt_process *a, const rt_process *b) {
    if (!a->exit || !b->exit) return true; /* one of them still ran at the end */
    const char *x = a->exit->u.exit.signal, *y = b->exit->u.exit.signal;
    if (x || y) return x && y && strcmp(x, y) == 0;
    return a->exit->u.exit.code == b->exit->u.exit.code;
}

/*
 * A failure goes all the way up. Only the first program that failed is of interest, and the title
 * has the command itself.
 */
static void compare_exits(rt_comparison *c) {
    const rt_side *second = &c->sides[1];
    bool *told = calloc(second->programs.count + 1, sizeof *told);
    if (!told) {
        c->out.failed = true;
        return;
    }
    for (size_t i = second->programs.count; i-- > 1;) {
        const rt_process *process = &second->programs.list[i];
        bool below = told[i];
        if (second->partner[i] != RT_NO_PROCESS && process->first &&
            c->sides[0].partner[second->partner[i]] == i) {
            const rt_process *other = process_at(c, 0, second->partner[i]);
            if (!below && other->first && !same_exit(other, process)) {
                const size_t pair[2] = {second->partner[i], i};
                rt_text name = {0}, first = {0}, last = {0};
                put_command(&name, process->last->event, true);
                rt_show_exit(&first, other->exit->u.exit.code, other->exit->u.exit.signal);
                rt_show_exit(&last, process->exit->u.exit.code, process->exit->u.exit.signal);
                rt_row *row = rt_rows_add_both(&c->processes, 0, &name, &first, &last);
                set_processes(row, pair);
                if (row) row->is_exit = true;
                below = true;
            }
        }
        if (below && process->parent != RT_NO_PROCESS) told[process->parent] = true;
    }
    free(told);
}

static void add_singles(rt_comparison *c, int side) {
    const rt_side *own = &c->sides[side];
    for (size_t i = 0; i < own->programs.count; i++) {
        const rt_process *process = &own->programs.list[i];
        rt_text name = {0}, what = {0};
        if (own->partner[i] != RT_NO_PROCESS || !process->first) continue;
        /* It follows from the parent. */
        if (process->parent != RT_NO_PROCESS && own->partner[process->parent] == RT_NO_PROCESS) {
            continue;
        }
        put_command(&name, process->last->event, true);
        rt_text_format(&what, "ran%s", rt_only_in(side));
        if (process->exit && (process->exit->u.exit.code || process->exit->u.exit.signal)) {
            rt_text_put(&what, " -> ");
            rt_show_exit(&what, process->exit->u.exit.code, process->exit->u.exit.signal);
        }
        size_t pair[2] = {RT_NO_PROCESS, RT_NO_PROCESS};
        pair[side] = i;
        set_processes(rt_rows_add(&c->processes, 2, &name, &what), pair);
    }
}

void rt_compare_processes(rt_comparison *c) {
    pairing p = {c, {NULL, NULL}, {NULL, NULL}};
    const bool ready = find_program_files(&c->sides[0]) && find_program_files(&c->sides[1]);
    if (!ready || !find_pairs(&p)) {
        c->out.failed = true;
    } else {
        compare_contents(c);
        for (size_t i = 0; i < c->sides[1].programs.count; i++) {
            size_t partner = c->sides[1].partner[i];
            if (partner == RT_NO_PROCESS || c->sides[0].partner[partner] != i) continue;
            const size_t numbers[2] = {partner, i};
            const rt_process *pair[2] = {process_at(c, 0, partner), process_at(c, 1, i)};
            if (!pair[0]->first || !pair[1]->first) continue;
            const rt_event *last[2] = {pair[0]->last->event, pair[1]->last->event};
            const bool same_name = p.kin[0][partner].name == p.kin[1][i].name;
            if (same_name) compare_programs(c, numbers, last[0], last[1]);
            compare_ways(c, numbers, pair);
            if (same_name) compare_arguments(c, numbers, last);
        }
        compare_exits(c);
        add_singles(c, 0);
        add_singles(c, 1);
    }
    for (int side = 0; side < 2; side++) {
        free(p.kin[side]);
        free(p.levels[side]);
    }
}
