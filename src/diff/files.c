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

static uint64_t hash_path(const char *path) {
    return rt_hash(0, path, strlen(path));
}

static void add_file_row(rt_rows *rows, int rank, const char *path, rt_text *what) {
    rt_text name = {0};
    rt_show_path(&name, path, false);
    rt_rows_add(rows, rank, &name, what);
}

static void add_file_in_both(rt_rows *rows, int rank, const char *path, bool directory,
                             const char *a, const char *b) {
    rt_text name = {0}, first = {0}, second = {0};
    rt_show_path(&name, path, directory);
    rt_text_put(&first, a);
    rt_text_put(&second, b);
    rt_rows_add_both(rows, rank, &name, &first, &second);
}

static void add_file_in_one(rt_rows *rows, int rank, const char *path, bool directory,
                            const char *what, int side) {
    rt_text name = {0};
    rt_show_path(&name, path, directory);
    rt_rows_add_single(rows, rank, &name, what, side);
}

/* ---- What was read ---- */

/*
 * Every path of both runs in one tree: `flags` of a node is what the first one did with it,
 * `state` is the same for the second one, and `origin` is set if only one of them found it.
 */
typedef struct joint {
    rt_comparison *c;
    rt_tree tree;
    rt_map loaded[2]; /* hashes of libraries that a program has loaded which ran in both */
    rt_map packages[2]; /* hash of a name -> index in `versions` */
    struct package_version *versions;
    size_t version_count;
    size_t version_capacity;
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

/* A program that ran only once brings its libraries with it, and they are not the news. */
static void find_loaded(joint *j, int side) {
    const rt_side *s = &j->c->sides[side];
    for (size_t i = 0; i < s->record->count; i++) {
        const rt_event *e = &s->record->events[i];
        if (e->type != RT_EVENT_FILE || e->u.file.op != RT_FILE_LOAD) continue;
        const size_t *process = rt_map_find(&s->programs.by_number, e->proc);
        if (process && s->partner[*process] == RT_NO_PROCESS) continue;
        if (!rt_map_add(&j->loaded[side], hash_path(e->u.file.path), 1)) j->c->out.failed = true;
    }
}

/* ---- Versions of packages ---- */

/* node_modules/.pnpm/lodash@4.17.20, gems/rack-2.2.3, Cellar/openssl/3.1.0 */
typedef struct package_version {
    const char *name;
    size_t name_length;
    const char *version;
    size_t version_length;
} package_version;

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

/* The length of a version such as 1.2.3, with at least one dot in it, or 0. */
static size_t length_of_version(const char *s, size_t length) {
    size_t n = 0, dots = 0;
    while (n < length && (is_digit(s[n]) || (s[n] == '.' && n && is_digit(s[n - 1])))) {
        dots += s[n++] == '.';
    }
    while (n && s[n - 1] == '.') {
        n--;
        dots--;
    }
    return dots ? n : 0;
}

/* The version of the innermost package that a path belongs to. */
static bool find_version(const char *path, package_version *found) {
    const char *before = NULL;
    size_t before_length = 0;
    bool ok = false;
    while (*path) {
        size_t length = strcspn(path, "/");
        size_t whole = length_of_version(path, length);
        if (whole && before_length) {
            package_version v = {before, before_length, path, whole};
            *found = v;
            ok = true;
        }
        for (size_t i = length; !whole && i-- > 1;) {
            if (path[i] != '@' && path[i] != '-') continue;
            size_t n = length_of_version(path + i + 1, length - i - 1);
            if (!n) continue;
            package_version v = {path, i, path + i + 1, n};
            *found = v;
            ok = true;
            break;
        }
        before = path;
        before_length = length;
        path += length + (path[length] == '/');
    }
    return ok;
}

/* For a file of a package that only one of them has used. The first of its versions counts. */
static void add_version(joint *j, int side, const char *path) {
    package_version v;
    if (!find_version(path, &v)) return;
    size_t *index = rt_map_add(&j->packages[side], rt_hash(0, v.name, v.name_length),
                               j->version_count);
    if (!index) j->c->out.failed = true;
    if (!index || *index < j->version_count) return;
    if (j->version_count == j->version_capacity) {
        size_t bigger = j->version_capacity ? j->version_capacity * 2 : 64;
        package_version *list = realloc(j->versions, bigger * sizeof *list);
        if (!list) {
            j->c->out.failed = true;
            return;
        }
        j->versions = list;
        j->version_capacity = bigger;
    }
    const char *kept = rt_tree_keep(&j->tree, path);
    if (!kept) return;
    v.name = kept + (v.name - path);
    v.version = kept + (v.version - path);
    j->versions[j->version_count++] = v;
}

static void put_part(rt_text *out, const char *s, size_t length) {
    rt_text raw = {0};
    rt_text_add(&raw, s, length);
    rt_show_string(out, rt_text_string(&raw));
    if (raw.failed) out->failed = true;
    rt_text_free(&raw);
}

static void compare_versions(joint *j) {
    for (size_t i = 0; i < j->version_count; i++) {
        const package_version *a = &j->versions[i];
        const uint64_t key = rt_hash(0, a->name, a->name_length);
        const size_t *own = rt_map_find(&j->packages[0], key);
        const size_t *other = rt_map_find(&j->packages[1], key);
        if (!own || *own != i || !other) continue;
        const package_version *b = &j->versions[*other];
        if (a->version_length == b->version_length &&
            memcmp(a->version, b->version, a->version_length) == 0) {
            continue;
        }
        rt_text name = {0}, first = {0}, second = {0};
        put_part(&name, a->name, a->name_length);
        put_part(&first, a->version, a->version_length);
        put_part(&second, b->version, b->version_length);
        rt_rows_add_both(&j->c->libraries, 2, &name, &first, &second);
    }
}

/* ---- Judging one file ---- */

static bool is_below_difference(const rt_node *node) {
    for (const rt_node *up = node->parent; up; up = up->parent) {
        if (up->origin) return true;
    }
    return false;
}

static void leave_out(rt_comparison *c, rt_left kind, int side, const char *path) {
    rt_node *node = rt_tree_add(&c->left[kind][side], path);
    if (node) node->flags = RT_SHOW_FILE;
    c->left_files[kind]++;
}

static rt_rows *rows_of(rt_comparison *c, rt_class class) {
    return class == RT_CLASS_CONFIG ? &c->settings : &c->files;
}

static bool is_refusal(state s) {
    return s == STATE_DENIED || s == STATE_FAILED;
}

/* One was not allowed to, or could not. That matters wherever the file is. */
static void judge_refusal(joint *j, rt_node *node, const char *path, rt_class class, int side) {
    rt_comparison *c = j->c;
    const unsigned flags = side ? node->state : node->flags;
    const unsigned other = side ? node->flags : node->state;
    const bool written = !other && rt_made_by_run(&c->sides[!side].made, path);
    rt_text pattern = {0};
    const bool random = rt_made_path(&c->sides[side].made, path, &pattern);
    rt_text_free(&pattern);
    if (rt_fails_everywhere(path) || is_below_difference(node) || (random && !written)) {
        leave_out(c, RT_LEFT_LOOKED, side, path);
        return;
    }
    /* Reading a directory as if it was a file fails, and nobody minds. */
    if (state_of(flags) == STATE_FAILED && !other && !written) {
        leave_out(c, RT_LEFT_LOOKED, side, path);
        return;
    }
    node->origin = "";
    const bool directory = node->first_child != NULL;
    if (other || written) {
        const char *names[2];
        names[side] = name_of_state(flags);
        names[!side] = written ? "written" : name_of_state(other);
        add_file_in_both(rows_of(c, class), rank_of(path), path, directory, names[0], names[1]);
    } else {
        add_file_in_one(rows_of(c, class), rank_of(path) + 5, path, directory,
                        name_of_state(flags), side);
    }
}

/* Found by one, but not by the other: hardly ever by chance. */
static void judge_conflict(joint *j, rt_node *node, const char *path, rt_class class) {
    rt_comparison *c = j->c;
    const int side = state_of(node->flags) == STATE_MISSING; /* which one has it */
    if (class == RT_CLASS_CACHE || class == RT_CLASS_DEVICE) {
        leave_out(c, RT_LEFT_CACHES, side, path);
        return;
    }
    const bool project = in_project(path) || strcmp(path, "$PROJECT") == 0;
    const bool of_system = class != RT_CLASS_CONFIG && class != RT_CLASS_OTHER;
    if ((!project && !c->same_system && of_system) || is_below_difference(node)) {
        leave_out(c, RT_LEFT_TOOLS, side, path);
        return;
    }
    node->origin = "";
    const bool library = (node->flags | node->state) & (RT_USED_LOADED | RT_USED_NOT_LOADED);
    add_file_in_both(library ? &c->libraries : rows_of(c, class), rank_of(path), path,
                     node->first_child != NULL, name_of_state(node->flags),
                     name_of_state(node->state));
}

/* Only one of them has used it. */
static void judge_single(joint *j, const char *path, rt_class class, int side, unsigned flags) {
    rt_comparison *c = j->c;
    const state found = state_of(flags);
    if (rt_made_by_run(&c->sides[!side].made, path)) return;
    if ((flags & RT_USED_OK) == RT_USED_WRITTEN) return; /* see compare_changes */
    if (rt_is_program(c, path)) return; /* see rt_compare_processes */
    if (class == RT_CLASS_CACHE || class == RT_CLASS_DEVICE) {
        if (class == RT_CLASS_CACHE && found == STATE_USED) add_version(j, side, path);
        leave_out(c, RT_LEFT_CACHES, side, path);
    } else if (found == STATE_MISSING || found == STATE_THERE) {
        /* Of `.env.production` it is good to know that it could be there. */
        if (found == STATE_MISSING && rt_is_env_file(path)) {
            rt_text what = {0};
            rt_text_format(&what, "looked for%s, not found", rt_only_in(side));
            add_file_row(&c->settings, 5, path, &what);
        } else {
            leave_out(c, RT_LEFT_LOOKED, side, path);
        }
    } else if (flags & RT_USED_LOADED) {
        return; /* see compare_libraries */
    } else if (class == RT_CLASS_CONFIG) {
        add_file_in_one(&c->settings, 5 + rank_of(path), path, false, name_of_state(flags), side);
    } else if (class == RT_CLASS_OTHER && flags & RT_USED_READ) {
        rt_node *shown = rt_tree_add(&c->read[side], path);
        if (shown) shown->flags = RT_SHOW_FILE;
    } else {
        if (class != RT_CLASS_SYSTEM || c->same_system) add_version(j, side, path);
        leave_out(c, RT_LEFT_TOOLS, side, path);
    }
}

static void judge(void *context, rt_node *node, const char *path) {
    joint *j = context;
    rt_comparison *c = j->c;
    const state a = state_of(node->flags), b = state_of(node->state);
    if (a == STATE_NONE && b == STATE_NONE) return;
    const rt_class class = rt_classify(path);
    if (a != b && (is_refusal(a) || is_refusal(b))) {
        judge_refusal(j, node, path, class, is_refusal(b));
    } else if (a == STATE_NONE || b == STATE_NONE) {
        const int side = a == STATE_NONE;
        judge_single(j, path, class, side, side ? node->state : node->flags);
    } else if (a == STATE_MISSING || b == STATE_MISSING) {
        if (a != b) judge_conflict(j, node, path, class);
    } else {
        rt_text what = {0};
        /* Python only checks a source if it has a compiled one, and so do other programs. */
        if (!rt_is_program(c, path) && (c->same_system || class != RT_CLASS_SYSTEM) &&
            rt_contents_differ(c, path, path, &what)) {
            const bool library = (node->flags | node->state) & RT_USED_LOADED;
            add_file_row(library ? &c->libraries : rows_of(c, class), rank_of(path), path, &what);
        } else if (a != b) {
            leave_out(c, RT_LEFT_LOOKED, b == STATE_USED, path);
        }
        rt_text_free(&what);
    }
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
    rt_text name = {0}, first = {0}, second = {0}, ignored = {0};
    const char *stem, *any = a ? a : b;
    size_t length = stem_of(any, &stem);
    if (!c->same_system) {
        leave_out(c, RT_LEFT_TOOLS, a == NULL, any);
        return;
    }
    /* The same file in another place. */
    if (a && b && c->has_contents && rt_find_content(&c->sides[0], a) &&
        rt_find_content(&c->sides[1], b) && !rt_contents_differ(c, a, b, &ignored)) {
        leave_out(c, RT_LEFT_TOOLS, 1, b);
        return;
    }
    rt_text_free(&ignored);
    if (a && b) {
        put_part(&name, stem, length);
        rt_show_path(&first, a, false);
        rt_show_path(&second, b, false);
        rt_rows_add_both(&c->libraries, 1, &name, &first, &second);
    } else {
        add_file_in_one(&c->libraries, 6, any, false, "loaded", a == NULL);
    }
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

typedef enum verb { VERB_WROTE, VERB_DELETED, VERB_COUNT } verb;

typedef struct changes {
    rt_comparison *c;
    /* Hash of a path with patterns -> how many files that are. */
    rt_map known[2][VERB_COUNT];
    rt_map told; /* those whose numbers were compared */
    int side;
    bool collects;
} changes;

/* What was there before was found in a list, so its name can also be from another run. */
static uint64_t hash_changed(const rt_comparison *c, int side, const char *path, verb v,
                             rt_text *pattern) {
    if (!rt_made_path(&c->sides[side].made, path, pattern) && v == VERB_DELETED) {
        const char *name = rt_base_name(path);
        rt_text_clear(pattern);
        rt_text_add(pattern, path, (size_t)(name - path));
        rt_made_pattern(name, strlen(name), false, pattern);
    }
    return rt_hash(0, rt_text_string(pattern), pattern->length);
}

/* Ten files `page-#.html` here and one there. */
static void compare_amounts(changes *s, uint64_t key, verb v, const rt_text *pattern) {
    static const char *const verbs[] = {"wrote", "deleted"};
    const size_t *a = rt_map_find(&s->known[0][v], key), *b = rt_map_find(&s->known[1][v], key);
    const size_t before = s->told.count;
    if (!a || !b || *a == *b) return;
    if (!rt_map_add(&s->told, rt_hash(key, &v, sizeof v), 1)) s->c->out.failed = true;
    if (s->told.count == before) return;
    rt_text name = {0}, what = {0};
    rt_show_path(&name, rt_text_string(pattern), false);
    rt_text_format(&what, "%s %zu in A, %zu in B", verbs[v], *a, *b);
    rt_rows_add(&s->c->amounts, 0, &name, &what);
}

static void on_change(void *context, rt_node *node, const char *path) {
    changes *s = context;
    rt_comparison *c = s->c;
    /* Whether an open file was written to is unknown, and a directory says nothing. */
    if (node->state == RT_CHANGE_NONE || node->state == RT_CHANGE_OPENED ||
        node->state == RT_CHANGE_MADE) {
        return;
    }
    const verb v = node->state == RT_CHANGE_DELETED ? VERB_DELETED : VERB_WROTE;
    const rt_class class = rt_classify(path);
    if (class == RT_CLASS_DEVICE && !rt_is_lasting_device(path)) return;
    const bool cached = class == RT_CLASS_CACHE || rt_is_temporary_place(path);
    rt_text pattern = {0};
    const uint64_t key = hash_changed(c, s->side, path, v, &pattern);
    if (s->collects) {
        size_t *known = rt_map_add(&s->known[s->side][v], key, 0);
        if (known) ++*known;
        else c->out.failed = true;
    } else if (rt_map_find(&s->known[!s->side][v], key)) {
        if (!cached && class != RT_CLASS_MANAGED) compare_amounts(s, key, v, &pattern);
    } else if (cached || class == RT_CLASS_MANAGED) {
        leave_out(c, cached ? RT_LEFT_CACHES : RT_LEFT_TOOLS, s->side, path);
    } else {
        const rt_node *other = rt_tree_find(&c->sides[!s->side].activity.used, path);
        /* Then there is a line that says so. */
        const bool refused = other && is_refusal(state_of(other->flags));
        rt_tree *trees = v == VERB_DELETED ? c->deleted : c->written;
        rt_node *shown = refused ? NULL : rt_tree_add(&trees[s->side], path);
        if (shown) shown->flags = RT_SHOW_FILE;
    }
    if (pattern.failed) c->out.failed = true;
    rt_text_free(&pattern);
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
    for (int i = 0; i < 2 * VERB_COUNT; i++) rt_map_free(&s.known[i / VERB_COUNT][i % VERB_COUNT]);
    rt_map_free(&s.told);
}

void rt_compare_files(rt_comparison *c) {
    joint j;
    memset(&j, 0, sizeof j);
    j.c = c;
    rt_tree_init(&j.tree);
    for (j.side = 0; j.side < 2; j.side++) {
        rt_tree_walk(&c->sides[j.side].activity.used, add_used, &j);
        find_loaded(&j, j.side);
    }
    rt_tree_walk(&j.tree, judge, &j);
    compare_versions(&j);
    compare_libraries(&j);
    compare_changes(c);
    if (j.tree.failed) c->out.failed = true;
    rt_tree_free(&j.tree);
    for (int side = 0; side < 2; side++) {
        rt_map_free(&j.loaded[side]);
        rt_map_free(&j.packages[side]);
    }
    free(j.versions);
}
