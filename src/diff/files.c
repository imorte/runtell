/* Settings, libraries and all other files. */
#include "compare.h"

#include "classify.h"
#include "display.h"

#include <stdlib.h>
#include <string.h>

/* What came of all attempts to use a file in one run. */
typedef enum state {
    STATE_NONE, /* nobody asked for it */
    STATE_MISSING,
    STATE_DENIED,
    STATE_FAILED,
    STATE_THERE, /* only checked, or listed */
    STATE_USED
} state;

static state state_of(unsigned flags) {
    if (flags & (RT_USED_READ_DENIED | RT_USED_WRITE_DENIED | RT_USED_DELETE_DENIED)) {
        return STATE_DENIED;
    }
    if (flags & (RT_USED_READ | RT_USED_READ_OWN | RT_USED_LOADED | RT_USED_WRITTEN)) {
        return STATE_USED;
    }
    if (flags & (RT_USED_LISTED | RT_USED_CHECKED)) return STATE_THERE;
    if (flags & (RT_USED_READ_FAILED | RT_USED_WRITE_FAILED)) return STATE_FAILED;
    if (flags & RT_USED_MISSING) return STATE_MISSING;
    if (flags & RT_USED_CHECK_DENIED) return STATE_THERE;
    return STATE_NONE;
}

static const char *name_of_state(unsigned flags) {
    switch (state_of(flags)) {
    case STATE_NONE: return "not used";
    case STATE_MISSING: return "not found";
    case STATE_DENIED: return "not allowed";
    case STATE_FAILED: return "failed";
    case STATE_THERE: return "there";
    case STATE_USED: break;
    }
    return flags & RT_USED_LOADED ? "loaded" : flags & RT_USED_READ ? "read" : "written";
}

static bool in_project(const char *path) {
    return strncmp(path, "$PROJECT/", 9) == 0;
}

/* What the user looks after comes first. */
static int rank_of(const char *path) {
    if (rt_is_env_file(path)) return 0;
    if (in_project(path)) return rt_classify(path) == RT_CLASS_MANAGED ? 3 : 1;
    return strncmp(path, "~/", 2) == 0 ? 2 : 4;
}

static void add_file_row(rt_rows *rows, int rank, const char *path, bool directory,
                         rt_text *what) {
    rt_text name = {0};
    rt_show_path(&name, path, directory);
    rt_rows_add(rows, rank, &name, what);
}

/* ---- What was read ---- */

/*
 * Every path of both runs in one tree: `flags` of a node is what the first one did with it,
 * `state` is the same for the second one, and `origin` is set if only one of them found it.
 */
typedef struct joint {
    rt_comparison *c;
    rt_tree tree;
    rt_map programs[2]; /* hashes of the paths of programs and scripts that ran */
    rt_map loaded[2]; /* hashes of libraries that a program has loaded which ran in both */
    int side;
} joint;

static void add_used(void *context, rt_node *node, const char *path) {
    joint *j = context;
    /* What became of files that the run has made is told by the changes. */
    if (!node->flags) return;
    if (state_of(node->flags) != STATE_DENIED && state_of(node->flags) != STATE_FAILED &&
        rt_made_by_run(&j->c->sides[j->side].made, path)) {
        return;
    }
    rt_node *both = rt_tree_add(&j->tree, path);
    if (!both) return;
    if (j->side) both->state |= node->flags;
    else both->flags |= node->flags;
}

static uint64_t hash_path(const char *path) {
    return rt_hash(0, path, strlen(path));
}

/*
 * Which programs ran, and which libraries were loaded by those that ran in both runs. A program
 * that ran only once brings its libraries with it, and they are not the news.
 */
static void find_programs(joint *j, int side) {
    const rt_side *s = &j->c->sides[side];
    for (size_t i = 0; i < s->record->count; i++) {
        const rt_event *e = &s->record->events[i];
        if (e->type == RT_EVENT_PROCESS) {
            const char *paths[] = {e->u.process.path, e->u.process.script};
            for (int k = 0; k < 2; k++) {
                if (!paths[k]) continue;
                if (!rt_map_add(&j->programs[side], hash_path(paths[k]), 1)) {
                    j->c->out.failed = true;
                }
            }
        }
        if (e->type != RT_EVENT_FILE || e->u.file.op != RT_FILE_LOAD) continue;
        const size_t *process = rt_map_find(&s->programs.by_number, e->proc);
        if (process && s->partner[*process] == RT_NO_PROCESS) continue;
        if (!rt_map_add(&j->loaded[side], hash_path(e->u.file.path), 1)) j->c->out.failed = true;
    }
}

static bool is_below_difference(const rt_node *node) {
    for (const rt_node *up = node->parent; up; up = up->parent) {
        if (up->origin) return true;
    }
    return false;
}

static void leave_out(rt_comparison *c, int side, const char *path, size_t *counter) {
    rt_node *node = rt_tree_add(&c->tools[side], path);
    if (node) node->flags = RT_SHOW_FILE;
    ++*counter;
}

/* Found by one, but not by the other: hardly ever by chance. */
static void judge_conflict(joint *j, rt_node *node, const char *path, rt_class class) {
    rt_comparison *c = j->c;
    rt_text what = {0};
    if (class == RT_CLASS_CACHE || class == RT_CLASS_DEVICE) {
        c->left_caches++;
        return;
    }
    bool project = in_project(path) || strcmp(path, "$PROJECT") == 0;
    if (!project && !c->same_system && class != RT_CLASS_CONFIG && class != RT_CLASS_OTHER) {
        c->left_tools++;
        return;
    }
    if (is_below_difference(node)) {
        c->left_tools++;
        return;
    }
    node->origin = "";
    rt_put_both(&what, name_of_state(node->flags), name_of_state(node->state));
    bool library = (node->flags | node->state) & (RT_USED_LOADED | RT_USED_NOT_LOADED);
    rt_rows *rows = library ? &c->libraries : class == RT_CLASS_CONFIG ? &c->settings : &c->files;
    add_file_row(rows, rank_of(path), path, node->first_child != NULL, &what);
}

/* One was not allowed to, or could not, and the other did not try or has made this file. */
static void judge_failure(joint *j, const char *path, rt_class class, int side, unsigned flags) {
    rt_comparison *c = j->c;
    rt_text what = {0}, pattern = {0};
    const bool random = rt_made_path(&c->sides[side].made, path, &pattern);
    const bool written = rt_made_by_run(&c->sides[!side].made, path);
    rt_text_free(&pattern);
    if (random || (class != RT_CLASS_CONFIG && class != RT_CLASS_OTHER && !in_project(path))) {
        c->left_missing++;
        return;
    }
    if (written) {
        rt_put_both(&what, side ? "written" : name_of_state(flags),
                    side ? name_of_state(flags) : "written");
    } else {
        rt_text_format(&what, "%s%s", name_of_state(flags), rt_only_in(side));
    }
    add_file_row(class == RT_CLASS_CONFIG ? &c->settings : &c->files,
                 rank_of(path) + (written ? 0 : 5), path, false, &what);
}

/* Only one of them asked for it. */
static void judge_single(joint *j, const rt_node *node, const char *path, rt_class class) {
    rt_comparison *c = j->c;
    int side = state_of(node->flags) <= STATE_THERE && state_of(node->state) > STATE_THERE;
    unsigned flags = side ? node->state : node->flags;
    if (!flags) {
        side = !side;
        flags = side ? node->state : node->flags;
    }
    const state found = state_of(flags);
    if (found == STATE_DENIED || found == STATE_FAILED) {
        judge_failure(j, path, class, side, flags);
        return;
    }
    if (rt_made_by_run(&c->sides[!side].made, path)) return;
    if ((flags & RT_USED_OK) == RT_USED_WRITTEN) return; /* see compare_changes */
    if (rt_map_find(&j->programs[side], hash_path(path))) return; /* see rt_compare_processes */
    if (class == RT_CLASS_CACHE || class == RT_CLASS_DEVICE) {
        c->left_caches++;
    } else if (found == STATE_MISSING || found == STATE_THERE) {
        /* Of `.env.production` it is good to know that it could be there. */
        if (found == STATE_MISSING && rt_is_env_file(path)) {
            rt_text what = {0};
            rt_text_format(&what, "looked for%s, not found", rt_only_in(side));
            add_file_row(&c->settings, 5, path, false, &what);
        } else {
            c->left_missing++;
        }
    } else if (flags & RT_USED_LOADED) {
        return; /* see compare_libraries */
    } else if (class == RT_CLASS_CONFIG) {
        rt_text what = {0};
        rt_text_format(&what, "%s%s", name_of_state(flags), rt_only_in(side));
        add_file_row(&c->settings, 5 + rank_of(path), path, false, &what);
    } else if (class == RT_CLASS_OTHER && flags & RT_USED_READ) {
        rt_node *shown = rt_tree_add(&c->read[side], path);
        if (shown) shown->flags = RT_SHOW_FILE;
    } else {
        leave_out(c, side, path, &c->left_tools);
    }
}

static void judge(void *context, rt_node *node, const char *path) {
    joint *j = context;
    rt_comparison *c = j->c;
    const state a = state_of(node->flags), b = state_of(node->state);
    if (a == STATE_NONE && b == STATE_NONE) return;
    const rt_class class = rt_classify(path);
    if (a == STATE_NONE || b == STATE_NONE) {
        judge_single(j, node, path, class);
        return;
    }
    if (a == b || (a >= STATE_THERE && b >= STATE_THERE)) {
        rt_text what = {0};
        if (a != b) {
            judge_single(j, node, path, class);
        } else if (a == STATE_USED && !rt_map_find(&j->programs[1], hash_path(path)) &&
                   rt_contents_differ(c, path, path, &what)) {
            bool library = (node->flags | node->state) & RT_USED_LOADED;
            add_file_row(library                     ? &c->libraries
                         : class == RT_CLASS_CONFIG ? &c->settings
                                                     : &c->files,
                         rank_of(path), path, false, &what);
        }
        rt_text_free(&what);
        return;
    }
    judge_conflict(j, node, path, class);
}

/* ---- Libraries ---- */

/* "libssl" of "/usr/lib/libssl.so.3", "python" of "python312.dll" */
static size_t stem_of(const char *path, const char **stem) {
    *stem = rt_base_name(path);
    size_t n = strcspn(*stem, ".");
    size_t end = n;
    while (end && strchr("0123456789-_", (*stem)[end - 1])) end--;
    return end ? end : n;
}

typedef struct library_list {
    joint *j;
    rt_map stems; /* hash of a stem -> index + 1 of a library only the first run has loaded */
    const char **paths;
    size_t count;
    size_t capacity;
    rt_text *memory;
} library_list;

static bool is_single_library(const joint *j, const rt_node *node, const char *path, int side) {
    unsigned own = side ? node->state : node->flags, other = side ? node->flags : node->state;
    if (!(own & RT_USED_LOADED) || state_of(other) != STATE_NONE) return false;
    if (rt_made_by_run(&j->c->sides[!side].made, path)) return false;
    return rt_map_find(&j->loaded[side], hash_path(path)) != NULL;
}

static void add_first_library(void *context, rt_node *node, const char *path) {
    library_list *l = context;
    const char *stem;
    if (!is_single_library(l->j, node, path, 0)) return;
    if (l->count == l->capacity) {
        size_t bigger = l->capacity ? l->capacity * 2 : 64;
        const char **paths = realloc((void *)l->paths, bigger * sizeof *paths);
        if (!paths) {
            l->j->c->out.failed = true;
            return;
        }
        l->paths = paths;
        l->capacity = bigger;
    }
    const char *kept = rt_tree_keep(&l->j->tree, path);
    if (!kept) return;
    l->paths[l->count++] = kept;
    size_t length = stem_of(kept, &stem);
    if (!rt_map_add(&l->stems, rt_hash(0, stem, length), l->count)) l->j->c->out.failed = true;
}

static void add_library_row(rt_comparison *c, const char *a, const char *b) {
    rt_text name = {0}, what = {0}, first = {0}, second = {0}, ignored = {0};
    const char *stem, *any = a ? a : b;
    size_t length = stem_of(any, &stem);
    if (!c->same_system) {
        c->left_tools++;
        return;
    }
    /* The same file in another place. */
    if (a && b && c->has_contents && rt_find_content(&c->sides[0], a) &&
        rt_find_content(&c->sides[1], b) && !rt_contents_differ(c, a, b, &ignored)) {
        c->left_tools++;
        return;
    }
    rt_text_free(&ignored);
    if (a && b) {
        rt_text raw = {0};
        rt_text_add(&raw, stem, length);
        rt_show_string(&name, rt_text_string(&raw));
        if (raw.failed) name.failed = true;
        rt_text_free(&raw);
        rt_show_path(&first, a, false);
        rt_show_path(&second, b, false);
        rt_put_both(&what, rt_text_string(&first), rt_text_string(&second));
    } else {
        rt_show_path(&name, any, false);
        rt_text_format(&what, "loaded%s", rt_only_in(a == NULL));
    }
    if (first.failed || second.failed) what.failed = true;
    rt_text_free(&first);
    rt_text_free(&second);
    rt_rows_add(&c->libraries, a && b ? 1 : 4, &name, &what);
}

static void add_second_library(void *context, rt_node *node, const char *path) {
    library_list *l = context;
    const char *stem, *first = NULL;
    if (!is_single_library(l->j, node, path, 1)) return;
    size_t length = stem_of(path, &stem);
    size_t *index = rt_map_find(&l->stems, rt_hash(0, stem, length));
    if (index && *index) {
        first = l->paths[*index - 1];
        l->paths[*index - 1] = NULL;
        *index = 0;
    }
    add_library_row(l->j->c, first, path);
}

static void compare_libraries(joint *j) {
    library_list l;
    memset(&l, 0, sizeof l);
    l.j = j;
    rt_tree_walk(&j->tree, add_first_library, &l);
    rt_tree_walk(&j->tree, add_second_library, &l);
    for (size_t i = 0; i < l.count; i++) {
        if (l.paths[i]) add_library_row(j->c, l.paths[i], NULL);
    }
    free((void *)l.paths);
    rt_map_free(&l.stems);
}

/* ---- What was changed ---- */

typedef struct changes {
    rt_comparison *c;
    rt_map known[2]; /* hash of a path with patterns -> 1: written, 2: deleted */
    int side;
    bool collects;
} changes;

static void on_change(void *context, rt_node *node, const char *path) {
    changes *s = context;
    rt_comparison *c = s->c;
    /* Whether an open file was written to is unknown, and a directory says nothing. */
    if (node->state == RT_CHANGE_NONE || node->state == RT_CHANGE_OPENED ||
        node->state == RT_CHANGE_MADE) {
        return;
    }
    rt_text pattern = {0};
    size_t kind = node->state == RT_CHANGE_DELETED ? 2 : 1;
    rt_made_path(&c->sides[s->side].made, path, &pattern);
    uint64_t key = rt_hash(0, rt_text_string(&pattern), pattern.length);
    if (pattern.failed) c->out.failed = true;
    rt_text_free(&pattern);
    if (s->collects) {
        size_t *known = rt_map_add(&s->known[s->side], key, kind);
        if (known) *known |= kind;
        else c->out.failed = true;
        return;
    }
    const size_t *other = rt_map_find(&s->known[!s->side], key);
    if (other && *other & kind) return;
    rt_class class = rt_classify(path);
    if (class == RT_CLASS_DEVICE && !rt_is_lasting_device(path)) return;
    if (class == RT_CLASS_CACHE || rt_is_temporary_place(path)) {
        c->left_caches++;
    } else if (class == RT_CLASS_MANAGED) {
        leave_out(c, s->side, path, &c->left_tools);
    } else {
        rt_tree *trees = kind == 2 ? c->deleted : c->written;
        rt_node *shown = rt_tree_add(&trees[s->side], path);
        if (shown) shown->flags = RT_SHOW_FILE;
    }
}

static void compare_changes(rt_comparison *c) {
    changes s;
    memset(&s, 0, sizeof s);
    s.c = c;
    for (int pass = 0; pass < 2; pass++) {
        s.collects = pass == 0;
        for (s.side = 0; s.side < 2; s.side++) {
            rt_tree_walk(&c->sides[s.side].activity.changes, on_change, &s);
        }
    }
    rt_map_free(&s.known[0]);
    rt_map_free(&s.known[1]);
}

void rt_compare_files(rt_comparison *c) {
    joint j;
    memset(&j, 0, sizeof j);
    j.c = c;
    rt_tree_init(&j.tree);
    for (j.side = 0; j.side < 2; j.side++) {
        rt_tree_walk(&c->sides[j.side].activity.used, add_used, &j);
        find_programs(&j, j.side);
    }
    rt_tree_walk(&j.tree, judge, &j);
    compare_libraries(&j);
    compare_changes(c);
    if (j.tree.failed) c->out.failed = true;
    rt_tree_free(&j.tree);
    for (int side = 0; side < 2; side++) {
        rt_map_free(&j.loaded[side]);
        rt_map_free(&j.programs[side]);
    }
}
