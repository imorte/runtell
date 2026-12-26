#include "activity.h"

#include <string.h>

#define EXISTED RT_CHANGE_EXISTED

static void mark(rt_activity *a, const char *path, unsigned flags) {
    rt_node *node = rt_tree_add(&a->used, path);
    if (node) node->flags |= flags;
}

/* ---- Changes ---- */

/*
 * Where the file was at the start of the run: inside a directory that has been renamed
 * since, it had another path. Returns NULL if the path did not change.
 */
static const char *original_path(rt_activity *a, const rt_node *node, const char *path) {
    size_t rest = 0; /* length of the part of the path below `up` */
    for (const rt_node *up = node; up->parent; up = up->parent) {
        if (up->state == RT_CHANGE_RENAMED) {
            rt_text t = {0};
            rt_text_put(&t, up->origin);
            rt_text_put(&t, path + strlen(path) - rest);
            const char *kept = rt_tree_keep(&a->changes, rt_text_string(&t));
            if (t.failed) a->changes.failed = true;
            rt_text_free(&t);
            return kept;
        }
        rest += up->name_length + 1;
    }
    return NULL;
}

/* Nothing in a directory that was made during the run was there before. */
static bool is_in_new_directory(const rt_node *node) {
    for (const rt_node *up = node->parent; up; up = up->parent) {
        if (up->state == RT_CHANGE_MADE) return true;
        if (up->state == RT_CHANGE_RENAMED) return false;
    }
    return false;
}

static void on_create(rt_activity *a, const char *path, rt_change change, rt_existed existed) {
    rt_node *node = rt_tree_add(&a->changes, path);
    const rt_node *used = rt_tree_find(&a->used, path);
    unsigned before = used ? used->flags : 0; /* what is known from before this event */
    if (!node || node->state == RT_CHANGE_RENAMED) return; /* still the renamed file */
    /* Nobody writes to a directory: its rights or times were set. */
    if (node->state == RT_CHANGE_MADE && change != RT_CHANGE_MADE) return;
    bool known = node->state != RT_CHANGE_NONE || before & RT_USED_WRITTEN;
    if (existed == RT_EXISTED_UNKNOWN && before & RT_USED_OK) existed = RT_EXISTED_YES;
    if (node->state == RT_CHANGE_DELETED || (!known && existed == RT_EXISTED_YES)) {
        node->flags |= EXISTED;
    }
    if (change == RT_CHANGE_OPENED) {
        /* If it was not there before, opening has made it. */
        bool made = node->state == RT_CHANGE_DELETED || existed == RT_EXISTED_NO ||
                    (existed == RT_EXISTED_UNKNOWN &&
                     (before & RT_USED_MISSING || is_in_new_directory(node)));
        if (made) change = RT_CHANGE_WRITTEN;
        else if (node->state != RT_CHANGE_NONE) return;
    }
    node->state = change;
}

/* A file that was there before the run is gone, unless something new took its place. */
static void old_file_is_gone(rt_activity *a, const char *path) {
    rt_node *node = rt_tree_add(&a->changes, path);
    if (node && node->state == RT_CHANGE_NONE) node->state = RT_CHANGE_DELETED;
}

static void on_delete(rt_activity *a, const char *path) {
    rt_node *node = rt_tree_add(&a->changes, path);
    if (!node) return;
    const char *before = original_path(a, node, path);
    unsigned state = node->state;
    if (state == RT_CHANGE_NONE && is_in_new_directory(node)) return;
    switch (state) {
    case RT_CHANGE_OPENED:
    case RT_CHANGE_WRITTEN:
    case RT_CHANGE_MADE:
        node->state = node->flags & EXISTED ? RT_CHANGE_DELETED : RT_CHANGE_NONE;
        if (node->state == RT_CHANGE_NONE) {
            mark(a, path, state == RT_CHANGE_MADE ? RT_USED_TEMPORARY_DIRECTORY
                                                  : RT_USED_TEMPORARY);
        }
        break;
    case RT_CHANGE_NONE:
    case RT_CHANGE_RENAMED:
        /* What was renamed is gone, and so is the file it had replaced. */
        node->state = state == RT_CHANGE_RENAMED && node->flags & EXISTED ? RT_CHANGE_DELETED
                                                                         : RT_CHANGE_NONE;
        old_file_is_gone(a, before ? before : path);
        break;
    default:
        break;
    }
}

static void on_rename(rt_activity *a, const char *path, const char *to, rt_existed existed) {
    rt_node *from = rt_tree_add(&a->changes, path);
    rt_node *target = rt_tree_add(&a->changes, to);
    if (!from || !target || from == target) return;
    if (target->state == RT_CHANGE_RENAMED) on_delete(a, to);
    unsigned replaced = target->state == RT_CHANGE_DELETED ? EXISTED : target->flags & EXISTED;
    const rt_node *used = rt_tree_find(&a->used, to);
    bool known = target->state != RT_CHANGE_NONE || (used && used->flags & RT_USED_WRITTEN);
    if (existed == RT_EXISTED_UNKNOWN && used && used->flags & RT_USED_OK) existed = RT_EXISTED_YES;
    if (!known && existed == RT_EXISTED_YES) replaced = EXISTED;
    if (from->state == RT_CHANGE_NONE && is_in_new_directory(from)) from->state = RT_CHANGE_WRITTEN;
    /* Usually a new file under a temporary name, as mkstemp makes it. */
    if (from->state == RT_CHANGE_OPENED) {
        from->state = from->flags & EXISTED ? RT_CHANGE_NONE : RT_CHANGE_WRITTEN;
    }
    bool is_new = from->state == RT_CHANGE_WRITTEN || from->state == RT_CHANGE_MADE;
    bool was_there = from->flags & EXISTED;
    const char *before = NULL;
    if (!is_new) {
        before = original_path(a, from, path);
        if (!before) before = rt_tree_keep(&a->changes, path);
        if (!before) return;
    }
    rt_node *moved = from;
    if (!rt_tree_move(&a->changes, from, target)) {
        moved = target;
        moved->state = from->state;
        from->state = RT_CHANGE_NONE;
    }
    moved->flags = replaced;
    if (is_new) {
        if (was_there) old_file_is_gone(a, path);
        return;
    }
    moved->state = strcmp(before, to) == 0 ? RT_CHANGE_NONE : RT_CHANGE_RENAMED;
    moved->origin = moved->state == RT_CHANGE_RENAMED ? before : NULL;
}

/* ---- Events ---- */

static bool changes_disk(rt_file_op op) {
    return op == RT_FILE_WRITE || op == RT_FILE_MKDIR || op == RT_FILE_DELETE ||
           op == RT_FILE_RENAME;
}

static unsigned flags_of(rt_file_op op, rt_result result) {
    bool change = changes_disk(op);
    switch (result) {
    case RT_RESULT_OK:
        if (change) return RT_USED_WRITTEN;
        return op == RT_FILE_READ   ? RT_USED_READ
               : op == RT_FILE_LOAD ? RT_USED_LOADED
               : op == RT_FILE_LIST ? RT_USED_LISTED
                                    : RT_USED_CHECKED;
    case RT_RESULT_MISSING:
        if (op == RT_FILE_LOAD) return RT_USED_NOT_LOADED;
        return op == RT_FILE_READ || op == RT_FILE_WRITE ? RT_USED_NOT_OPENED : RT_USED_NOT_THERE;
    case RT_RESULT_DENIED:
        if (op == RT_FILE_DELETE || op == RT_FILE_RENAME) return RT_USED_DELETE_DENIED;
        if (op == RT_FILE_PROBE) return RT_USED_CHECK_DENIED;
        return change ? RT_USED_WRITE_DENIED : RT_USED_READ_DENIED;
    default:
        /* Something is there: a directory to be made, or not a link when asked for one. */
        if (op == RT_FILE_MKDIR || op == RT_FILE_PROBE) return RT_USED_CHECKED;
        return change ? RT_USED_WRITE_FAILED : RT_USED_READ_FAILED;
    }
}

/*
 * The refusals that do not matter any more once this has worked. Programs delete a directory
 * by trying to delete a file first, or ask for less when they do not get everything.
 */
static unsigned settled_by(rt_file_op op) {
    switch (op) {
    case RT_FILE_READ:
    case RT_FILE_LOAD:
    case RT_FILE_LIST: return RT_USED_READ_DENIED | RT_USED_CHECK_DENIED;
    case RT_FILE_WRITE:
    case RT_FILE_MKDIR: return RT_USED_WRITE_DENIED | RT_USED_CHECK_DENIED;
    case RT_FILE_DELETE:
    case RT_FILE_RENAME: return RT_USED_DELETE_DENIED;
    case RT_FILE_PROBE: break; /* being able to see it is not much */
    }
    return 0;
}

static void settle(rt_activity *a, const char *path, unsigned refusals) {
    rt_node *node = rt_tree_add(&a->used, path);
    if (node) node->flags &= ~refusals;
}

/*
 * Opening a file for reading and writing is reported as two events with the same time.
 * That is all there is to see: later writes to an open file are not reported.
 */
static bool is_open_for_both(const rt_record *record, size_t i) {
    const rt_event *e = &record->events[i];
    if (e->u.file.op != RT_FILE_WRITE) return false;
    for (size_t j = i + 1; j < record->count && j - i <= 16; j++) {
        const rt_event *other = &record->events[j];
        if (other->time_us != e->time_us) return false;
        if (other->proc != e->proc || other->type != RT_EVENT_FILE) continue;
        return other->u.file.op == RT_FILE_READ && other->u.file.result == RT_RESULT_OK &&
               strcmp(other->u.file.path, e->u.file.path) == 0;
    }
    return false;
}

/*
 * No system has longer paths. One rename in a made up record could give one to thousands of files,
 * and then everything that looks at a path takes for ever.
 */
#define LONGEST_PATH 100000

static bool is_possible(const char *path) {
    return !path || strlen(path) <= LONGEST_PATH;
}

static void on_file(rt_activity *a, const rt_record *record, size_t i) {
    const rt_event *e = &record->events[i];
    const char *path = e->u.file.path;
    if (!is_possible(path) || !is_possible(e->u.file.to)) return;
    rt_file_op op = e->u.file.op;
    unsigned flags = flags_of(op, e->u.file.result);
    if (flags == RT_USED_READ) {
        const rt_node *change = rt_tree_find(&a->changes, path);
        if (change && (change->state == RT_CHANGE_WRITTEN || change->state == RT_CHANGE_OPENED)) {
            flags = RT_USED_READ_OWN;
        }
    }
    if (flags == RT_USED_WRITTEN && op == RT_FILE_WRITE) {
        on_create(a, path, is_open_for_both(record, i) ? RT_CHANGE_OPENED : RT_CHANGE_WRITTEN,
                  e->u.file.existed);
    } else if (flags == RT_USED_WRITTEN && op == RT_FILE_MKDIR) {
        on_create(a, path, RT_CHANGE_MADE, RT_EXISTED_UNKNOWN);
    }
    mark(a, path, flags);
    if (e->u.file.result != RT_RESULT_OK) return;
    settle(a, path, settled_by(op));
    if (op == RT_FILE_DELETE) on_delete(a, path);
    else if (op == RT_FILE_RENAME) {
        on_rename(a, path, e->u.file.to, e->u.file.existed);
        mark(a, e->u.file.to, RT_USED_WRITTEN);
        settle(a, e->u.file.to, settled_by(RT_FILE_WRITE));
    }
}

rt_status rt_activity_collect(rt_activity *a, const rt_record *record, rt_error *err) {
    rt_tree_init(&a->used);
    rt_tree_init(&a->changes);
    for (size_t i = 0; i < record->count && !a->used.failed && !a->changes.failed; i++) {
        if (record->events[i].type == RT_EVENT_FILE) on_file(a, record, i);
    }
    if (a->used.failed || a->changes.failed) return rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
    return RT_OK;
}

void rt_activity_free(rt_activity *a) {
    rt_tree_free(&a->used);
    rt_tree_free(&a->changes);
}
