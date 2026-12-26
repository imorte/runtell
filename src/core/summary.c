#include "summary.h"

#include "activity.h"
#include "classify.h"
#include "display.h"
#include "map.h"
#include "network.h"
#include "programs.h"
#include "secrets.h"
#include "text.h"
#include "variables.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

/* Files that are shown as one list. */
typedef enum list_id {
    LIST_CHANGED,
    LIST_WRITTEN,
    LIST_OPENED,
    LIST_MADE,
    LIST_DELETED,
    LIST_TEMPORARY,
    LIST_CONFIG,
    LIST_OTHER,
    LIST_MISSING,
    LIST_ASKED,
    LIST_READ_DENIED,
    LIST_WRITE_DENIED,
    LIST_CHECK_DENIED,
    LIST_READ_FAILED,
    LIST_WRITE_FAILED,
    LIST_LOADED,
    LIST_LISTED,
    LIST_CHECKED,
    LIST_COUNT
} list_id;

/* Lines each list may take on one screen. With 0 it is shown only with --all. */
static const size_t list_lines[LIST_COUNT] = {
    [LIST_CHANGED] = 5,      [LIST_WRITTEN] = 8,      [LIST_MADE] = 2,
    [LIST_DELETED] = 4,      [LIST_OPENED] = 4,       [LIST_CONFIG] = 7,
    [LIST_OTHER] = 5,        [LIST_MISSING] = 7,      [LIST_READ_DENIED] = 4,
    [LIST_WRITE_DENIED] = 4, [LIST_CHECK_DENIED] = 3, [LIST_READ_FAILED] = 3,
    [LIST_WRITE_FAILED] = 3, [LIST_ASKED] = 6,
};
#define CHANGE_LINES 8   /* for LIST_CHANGED and LIST_WRITTEN together */
#define MISSING_LINES 10 /* for LIST_MISSING if the command has failed: here is why */
#define PROGRAM_LINES 9
#define RENAME_LINES 4
#define PEER_LINES 7 /* for each kind: connected, failed, listened */
#define GAP_COLUMNS 100

typedef struct summary {
    const rt_record *record;
    const rt_summary_options *options;
    rt_text out;
    rt_activity activity;
    rt_programs programs;
    rt_network network;
    rt_tree lists[LIST_COUNT];
    rt_map known_names; /* hashes of file names, with FOUND and WANTED_HERE */
    rt_text renamed;
    size_t renames;
    bool blind;    /* something could be missing in the lists */
    bool failed;   /* the command, as far as we know */

    /* What was counted instead of shown. */
    size_t temporary;
    size_t system_files;
    size_t cache_read;
    size_t cache_changed;
    size_t cache_opened;
    size_t not_found;
    size_t asked;
    size_t listed;
    size_t checked;
    size_t harmless; /* programs that could not be watched, but do nothing with files */
    rt_variables_rest variables_rest;
    rt_network_rest network_rest;
} summary;

/* ---- Sorting files into lists ---- */

/* What people look for first has lines of its own. */
static unsigned importance(const char *path) {
    return rt_is_env_file(path) ? RT_SHOW_ALONE : rt_is_known_config(path) ? RT_SHOW_KNOWN : 0;
}

static void add_to(summary *s, list_id id, const char *path, bool whole) {
    rt_node *node = rt_tree_add(&s->lists[id], path);
    if (!node) return;
    node->flags |= whole ? RT_SHOW_WHOLE | RT_SHOW_FILE : RT_SHOW_FILE;
    node->flags |= importance(path);
}

static uint64_t hash_name(const char *path) {
    const char *slash = strrchr(path, '/');
    uint64_t h = 14695981039346656037u;
    for (const char *p = slash ? slash + 1 : path; *p; p++) {
        h = (h ^ (unsigned char)*p) * 1099511628211u;
    }
    return h;
}

/* Bits in `known_names`. */
enum { FOUND = 1, WANTED_HERE = 2 /* but not found in the project directory */ };

static void remember_name(void *context, rt_node *node, const char *path) {
    summary *s = context;
    size_t what = node->flags & RT_USED_OK ? FOUND : 0;
    if (node->flags & RT_USED_MISSING && strncmp(path, "$PROJECT/", 9) == 0) what |= WANTED_HERE;
    if (!what) return;
    size_t *known = rt_map_add(&s->known_names, hash_name(path), what);
    if (known) *known |= what;
    else s->out.failed = true;
}

static void sort_change(void *context, rt_node *node, const char *path) {
    summary *s = context;
    bool all = s->options->all;
    if (node->state == RT_CHANGE_NONE) return;
    rt_class class = rt_classify(path);
    if (class == RT_CLASS_DEVICE && !rt_is_lasting_device(path)) return;
    bool empty = true; /* no changes below it */
    for (const rt_node *child = node->first_child; child; child = child->next) {
        if (child->state != RT_CHANGE_NONE) empty = false;
    }
    if (class == RT_CLASS_CACHE && !all) {
        if (node->state == RT_CHANGE_OPENED) s->cache_opened++;
        else if (empty) s->cache_changed++;
        return;
    }
    switch (node->state) {
    case RT_CHANGE_OPENED:
        add_to(s, LIST_OPENED, path, false);
        break;
    case RT_CHANGE_WRITTEN:
        /* For an old file it may have been only its rights or its times. */
        add_to(s, node->flags & RT_CHANGE_EXISTED ? LIST_CHANGED : LIST_WRITTEN, path, false);
        break;
    case RT_CHANGE_MADE:
        /* The files in it say enough. */
        if (empty || all) add_to(s, LIST_MADE, path, true);
        break;
    case RT_CHANGE_DELETED: {
        rt_node *shown = rt_tree_add(&s->lists[LIST_DELETED], path);
        /* A directory stands for its files, but is not one of them. */
        if (shown) shown->flags |= node->first_child ? RT_SHOW_WHOLE : RT_SHOW_FILE;
        if (shown && all) shown->flags |= RT_SHOW_FILE;
        if (shown && node->parent->state != RT_CHANGE_DELETED) shown->flags |= importance(path);
        break;
    }
    case RT_CHANGE_RENAMED:
        if (s->renames++ < RENAME_LINES || all) {
            rt_text_put(&s->renamed, "  renamed  ");
            rt_show_path(&s->renamed, node->origin, false);
            rt_text_put(&s->renamed, " -> ");
            rt_show_path(&s->renamed, path, false);
            rt_text_put(&s->renamed, node->flags & RT_CHANGE_EXISTED
                                         ? "  (replaced the old one)\n" : "\n");
        }
        break;
    }
}

/* Shells try the terminal, `ps` everything in /proc, and Node.js looks for settings of AIX. */
static bool fails_all_the_time(const char *path) {
    return strcmp(path, "/dev/tty") == 0 || strncmp(path, "/proc/", 6) == 0 ||
           strcmp(path, "/etc/svc.conf") == 0 || strcmp(path, "/etc/netsvc.conf") == 0;
}

/*
 * Programs look for most files in many places. What a person wants to know about is
 * the setting that is not there and the file that was found nowhere.
 */
static bool matters_when_missing(const summary *s, const rt_node *node, const char *path,
                                 rt_class class) {
    const size_t *name = rt_map_find(&s->known_names, hash_name(path));
    size_t known = name ? *name : 0;
    if (rt_is_env_file(path)) return true;
    for (const rt_node *up = node->parent; up && !s->failed; up = up->parent) {
        if (up->flags & RT_USED_TEMPORARY_DIRECTORY) return false;
    }
    if (node->flags & RT_USED_NOT_LOADED) return !(known & FOUND);
    bool project = strncmp(path, "$PROJECT/", 9) == 0;
    if (class == RT_CLASS_CONFIG && (project || strncmp(path, "~/.", 3) == 0)) return true;
    if (!(node->flags & RT_USED_NOT_OPENED) || known & FOUND) return false;
    /* From the project directory many programs go up and look in each one. */
    if (!project && known & WANTED_HERE) return false;
    /* Programs try places such as /etc all the time, but this one has failed. */
    if (rt_is_shared_place(path)) {
        return s->failed && class != RT_CLASS_MANAGED && !fails_all_the_time(path);
    }
    return class == RT_CLASS_OTHER || class == RT_CLASS_CONFIG;
}

/* A program that only asks for a file can still fail without it, as Node.js does. */
static bool may_be_why(const summary *s, const rt_node *node, const char *path, rt_class class) {
    const size_t *name = rt_map_find(&s->known_names, hash_name(path));
    return s->failed && !s->options->all && class == RT_CLASS_OTHER &&
           node->flags & RT_USED_NOT_THERE && strncmp(path, "$PROJECT/", 9) == 0 &&
           !(name && *name & FOUND);
}

static void sort_read(summary *s, const char *path, rt_class class) {
    if (class == RT_CLASS_CONFIG) {
        add_to(s, LIST_CONFIG, path, false);
    } else if (s->options->all) {
        add_to(s, LIST_OTHER, path, false);
    } else if (class == RT_CLASS_CACHE) {
        s->cache_read++;
    } else if (class == RT_CLASS_SYSTEM) {
        s->system_files++;
    } else if (class != RT_CLASS_DEVICE) {
        add_to(s, LIST_OTHER, path, false);
    }
}

static void sort_failures(summary *s, const rt_node *node, const char *path) {
    unsigned flags = node->flags;
    bool all = s->options->all;
    if (fails_all_the_time(path) && !all) return;
    if (flags & RT_USED_READ_DENIED) add_to(s, LIST_READ_DENIED, path, false);
    if (flags & (RT_USED_WRITE_DENIED | RT_USED_DELETE_DENIED)) {
        add_to(s, LIST_WRITE_DENIED, path, false);
    }
    /* "Is this a program?" "No." is not a failure, but it can be the reason for one. */
    if (flags & RT_USED_CHECK_DENIED) {
        if (s->failed || all) add_to(s, LIST_CHECK_DENIED, path, false);
        else if (!(flags & RT_USED_OK)) s->checked++;
    }
    /* Reading a directory as if it were a file, or deleting one that is not empty, fails. */
    if ((flags & (RT_USED_READ_FAILED | RT_USED_WRITE_FAILED)) &&
        (all || (!node->first_child && !(flags & RT_USED_OK)))) {
        add_to(s, flags & RT_USED_WRITE_FAILED ? LIST_WRITE_FAILED : LIST_READ_FAILED, path, false);
    }
}

static void sort_used(void *context, rt_node *node, const char *path) {
    summary *s = context;
    unsigned flags = node->flags;
    bool all = s->options->all;
    if (!flags) return;
    rt_class class = rt_classify(path);
    if (flags & RT_USED_TEMPORARY) {
        const rt_node *change = rt_tree_find(&s->activity.changes, path);
        /* Something else may have taken its name later. */
        if (!change || change->state == RT_CHANGE_NONE) {
            s->temporary++;
            if (all) add_to(s, LIST_TEMPORARY, path, false);
        }
    }
    sort_failures(s, node, path);
    if (flags & RT_USED_READ) sort_read(s, path, class);
    if ((flags & RT_USED_READ_OWN) && all) add_to(s, LIST_OTHER, path, false);
    if (flags & RT_USED_LOADED) {
        if (all) add_to(s, LIST_LOADED, path, false);
        else if (class == RT_CLASS_SYSTEM) s->system_files += !(flags & RT_USED_READ);
        else if (!(flags & RT_USED_READ)) add_to(s, LIST_OTHER, path, false);
    }
    if (flags & RT_USED_LISTED) {
        s->listed++;
        if (all) add_to(s, LIST_LISTED, path, true);
    }
    if ((flags & RT_USED_OK) == RT_USED_CHECKED && class != RT_CLASS_DEVICE) {
        s->checked++;
        if (all) add_to(s, LIST_CHECKED, path, false);
    }
    if ((flags & RT_USED_MISSING) && !(flags & (RT_USED_OK | RT_USED_TEMPORARY))) {
        if (all || matters_when_missing(s, node, path, class)) {
            add_to(s, LIST_MISSING, path, false);
        } else {
            s->not_found++;
            if (may_be_why(s, node, path, class)) {
                s->asked++;
                add_to(s, LIST_ASKED, path, false);
            }
        }
    }
}

/* ---- Sections ---- */

static void heading(summary *s, const char *title) {
    rt_text_put(&s->out, s->options->color ? "\x1b[1m" : "");
    rt_text_put(&s->out, title);
    rt_text_put(&s->out, s->options->color ? "\x1b[0m\n" : "\n");
}

static bool is_empty(const summary *s, list_id id) {
    return s->lists[id].top.first_child == NULL;
}

static size_t show_lines(summary *s, list_id id, const char *prefix, size_t lines) {
    bool made = id == LIST_MADE;
    return rt_show_files(&s->out, &s->lists[id], prefix, made ? "directory" : "file",
                         made ? "directories" : NULL, s->options->all ? RT_NO_LIMIT : lines);
}

static size_t show_list(summary *s, list_id id, const char *prefix) {
    return show_lines(s, id, prefix, list_lines[id]);
}

static void show_section(summary *s, const char *title, list_id id) {
    if (is_empty(s, id)) return;
    heading(s, title);
    show_list(s, id, "  ");
}

static void show_title(summary *s) {
    const rt_record *r = s->record;
    const rt_event *first = NULL;
    uint64_t end = 0;
    size_t processes = s->programs.count - s->programs.unseen - s->programs.took_over;
    for (size_t i = 0; i < r->count; i++) {
        if (r->events[i].time_us > end) end = r->events[i].time_us;
    }
    /* What runs on in the background does not count as the command's time. */
    if (s->programs.count) first = s->programs.list[0].exit;
    if (first && r->complete) end = first->time_us;

    rt_text_put(&s->out, s->options->color ? "\x1b[1m" : "");
    rt_text_put(&s->out, "runtell: ");
    rt_show_command(&s->out, NULL, r->header.argv, s->options->all ? RT_NO_LIMIT : 200);
    rt_text_put(&s->out, s->options->color ? "\x1b[0m\n" : "\n");
    if (s->options->all) {
        rt_text_put(&s->out, "recorded ");
        rt_text_escape(&s->out, r->header.started, strlen(r->header.started));
        rt_text_put(&s->out, " on ");
        rt_text_escape(&s->out, r->header.os, strlen(r->header.os));
        rt_text_putc(&s->out, ' ');
        rt_text_escape(&s->out, r->header.arch, strlen(r->header.arch));
        rt_text_put(&s->out, " with Runtell ");
        rt_text_escape(&s->out, r->header.tool, strlen(r->header.tool));
        rt_text_putc(&s->out, '\n');
    }
    const rt_run_result *result = s->options->result;
    if (r->complete || result) {
        if (result) rt_show_exit(&s->out, result->code, rt_signal_name(result->signal));
        else rt_show_exit(&s->out, r->code, r->signal);
        rt_text_put(&s->out, " after ");
        rt_show_duration(&s->out, end);
        rt_text_put(&s->out, ", ");
        rt_show_count(&s->out, processes, "process", "processes");
        rt_text_putc(&s->out, '\n');
    }
    if (!r->complete) {
        rt_text_put(&s->out, "INCOMPLETE: the record was cut short after ");
        rt_show_duration(&s->out, end);
        rt_text_put(&s->out, result ? ".\n" : ". How the command ended is unknown.\n");
    }
    if (r->skipped) {
        rt_show_count(&s->out, r->skipped, "event was", "events were");
        rt_text_put(&s->out, " skipped: made by a newer Runtell, unknown to this one\n");
    }
}

static void show_changes(summary *s) {
    bool nothing = is_empty(s, LIST_CHANGED) && is_empty(s, LIST_WRITTEN) &&
                   is_empty(s, LIST_MADE) && is_empty(s, LIST_DELETED) && s->renames == 0;
    heading(s, "Changed");
    size_t lines = show_list(s, LIST_CHANGED, "  changed  ");
    show_lines(s, LIST_WRITTEN, "  wrote    ", CHANGE_LINES - lines);
    show_list(s, LIST_MADE, "  created  ");
    show_list(s, LIST_DELETED, "  deleted  ");
    rt_text_put(&s->out, rt_text_string(&s->renamed));
    if (s->renamed.failed) s->out.failed = true;
    if (s->renames > RENAME_LINES && !s->options->all) {
        rt_text_put(&s->out, "  renamed  ");
        rt_show_count(&s->out, s->renames - RENAME_LINES, "more file", NULL);
        rt_text_putc(&s->out, '\n');
    }
    if (nothing) {
        bool blind = s->blind || !s->record->complete || s->record->skipped;
        bool certain = is_empty(s, LIST_OPENED) && !s->cache_opened;
        rt_text_put(&s->out, blind     ? "  nothing that could be seen"
                             : certain ? "  nothing"
                                       : "  nothing for certain");
    }
    if (s->cache_changed) {
        rt_text_put(&s->out, nothing ? ", except " : "  and ");
        rt_show_count(&s->out, s->cache_changed, "file in caches", "files in caches");
    }
    if (nothing || s->cache_changed) rt_text_putc(&s->out, '\n');
    if (s->options->all) {
        show_list(s, LIST_TEMPORARY, "  wrote and deleted again  ");
    } else if (s->temporary) {
        rt_text_put(&s->out, "  wrote and deleted again: ");
        rt_show_count(&s->out, s->temporary, "temporary file", NULL);
        rt_text_putc(&s->out, '\n');
    }
}

static void show_programs(summary *s) {
    const rt_programs *p = &s->programs;
    bool all = s->options->all;
    /* A single program is what the title says already. */
    if (p->count == 0 || (!all && p->count == 1 && p->list[0].first == p->list[0].last)) return;
    heading(s, "Programs started");
    rt_programs_show(&s->programs, &s->out, all ? RT_NO_LIMIT : PROGRAM_LINES);
}

static void show_failures(summary *s) {
    /* Many of them are a habit of the program, and not why it has failed. */
    bool asked = s->asked && s->asked <= list_lines[LIST_ASKED];
    if (!is_empty(s, LIST_MISSING) || asked) {
        heading(s, s->options->all ? "Not found" : "Looked for, but not found");
        show_lines(s, LIST_MISSING, "  ", s->failed ? MISSING_LINES : list_lines[LIST_MISSING]);
        if (asked) show_list(s, LIST_ASKED, "  ");
        if (asked) s->not_found -= s->asked;
    }
    if (!is_empty(s, LIST_READ_DENIED) || !is_empty(s, LIST_WRITE_DENIED)) {
        heading(s, "Not allowed");
        show_list(s, LIST_READ_DENIED, "  read     ");
        show_list(s, LIST_WRITE_DENIED, "  change   ");
    }
    show_section(s, "Checked for access, but has none", LIST_CHECK_DENIED);
    if (!is_empty(s, LIST_READ_FAILED) || !is_empty(s, LIST_WRITE_FAILED)) {
        heading(s, "Failed for another reason");
        show_list(s, LIST_READ_FAILED, "  read     ");
        show_list(s, LIST_WRITE_FAILED, "  change   ");
    }
}

static void show_network(summary *s) {
    rt_text text = {0};
    rt_network_show(&s->network, &text, s->failed, s->options->all ? RT_NO_LIMIT : PEER_LINES,
                    &s->network_rest);
    if (text.length) heading(s, "Network");
    rt_text_put(&s->out, rt_text_string(&text));
    if (text.failed) s->out.failed = true;
    rt_text_free(&text);
}

static void show_variables(summary *s) {
    rt_text text = {0};
    rt_variables_show(s->record, s->options->all, &text, &s->variables_rest);
    if (text.length) heading(s, "Environment variables");
    rt_text_put(&s->out, rt_text_string(&text));
    if (text.failed) s->out.failed = true;
    rt_text_free(&text);
}

/* ---- What could not be seen ---- */

/* What programs do. If all of it is lost, there is no need to list it. */
#define LOST_ACTIONS ((unsigned)(RT_LOST_FILES | RT_LOST_NET | RT_LOST_CHILDREN))

/* Followed by the programs concerned. */
static const char *const gap_reasons[] = {
    [RT_GAP_PROTECTED] = "The system does not allow watching",
    [RT_GAP_STATIC] = "Statically linked, so library calls are invisible",
    [RT_GAP_ARCH] = "Built for another processor architecture",
    [RT_GAP_INJECT] = "Runtell could not get into",
    [RT_GAP_TRACE] = "Tracing system calls is not available for",
    [RT_GAP_DROPPED] = "Events were lost on the way from",
    [RT_GAP_RUNNING] = "Still running, so what it does from now on is unknown",
};

/* Programs with gaps: in `flags` of a node is what was lost, in `state` how often. */
typedef struct gap_list {
    rt_tree tree;
    rt_node **sorted; /* most frequent first */
    size_t count;
} gap_list;

static void add_gap(gap_list *list, const char *name, unsigned lost) {
    rt_node *node = rt_tree_add(&list->tree, name);
    if (!node) return;
    list->count += !node->flags;
    node->flags |= lost;
    node->state++;
}

static void collect_gap(void *context, rt_node *node, const char *path) {
    gap_list *list = context;
    (void)path;
    if (node->flags) list->sorted[list->count++] = node;
}

static int by_state(const void *a, const void *b) {
    const rt_node *x = *(rt_node *const *)a, *y = *(rt_node *const *)b;
    if (x->state != y->state) return x->state > y->state ? -1 : 1;
    return x->id < y->id ? -1 : x->id > y->id;
}

static bool sort_gaps(summary *s, gap_list *list) {
    if (list->count) list->sorted = calloc(list->count, sizeof *list->sorted);
    if (list->tree.failed || (list->count && !list->sorted)) {
        s->out.failed = true;
        return false;
    }
    list->count = 0;
    rt_tree_walk(&list->tree, collect_gap, list);
    if (list->count) qsort(list->sorted, list->count, sizeof *list->sorted, by_state);
    return list->count > 0;
}

static void free_gaps(gap_list *list) {
    rt_tree_free(&list->tree);
    free(list->sorted);
}

/* What was not watched anyway was not lost. */
static unsigned lost_by(const summary *s, const rt_event *gap) {
    return gap->u.gap.lost & s->record->header.watched;
}

static const char *name_of_gap(const summary *s, const rt_event *e) {
    const char *what = e->u.gap.what;
    if (!what) what = rt_programs_path(&s->programs, e->proc);
    return what ? what : "an unknown program";
}

/*
 * Whether something could be missing in the lists. Programs such as `date` do nothing that
 * would be in them, and `env` only starts another program.
 */
static bool hides_something(const summary *s, const rt_event *e) {
    static const char *const harmless[] = {
        "arch",   "basename", "clear",   "date",  "dirname", "echo",    "expr",     "false",
        "getconf", "groups",  "hostname", "id",   "locale",  "logname", "printenv", "printf",
        "pwd",    "seq",      "sleep",   "sw_vers", "sysctl", "tput",   "true",     "tty",
        "uname",  "uptime",   "vm_stat", "whoami", "yes",
    };
    const char *path = name_of_gap(s, e);
    if (rt_classify(path) != RT_CLASS_SYSTEM) return true;
    const char *name = rt_base_name(path);
    if (strcmp(name, "env") == 0) return (e->u.gap.lost & RT_LOST_CHILDREN) != 0;
    for (size_t i = 0; i < sizeof harmless / sizeof *harmless; i++) {
        if (strcmp(name, harmless[i]) == 0) return false;
    }
    return true;
}

static void show_gap_name(summary *s, const rt_node *node) {
    rt_text name = {0};
    rt_tree_path(node, &name);
    rt_show_path(&s->out, rt_text_string(&name), false);
    if (name.failed) s->out.failed = true;
    rt_text_free(&name);
}

/* A warning at the top, without which the lists below look complete. */
static void show_warning(summary *s) {
    gap_list list;
    rt_text masked = {0};
    memset(&list, 0, sizeof list);
    rt_tree_init(&list.tree);
    for (size_t i = 0; i < s->record->count; i++) {
        const rt_event *e = &s->record->events[i];
        if (e->type != RT_EVENT_GAP || !lost_by(s, e)) continue;
        bool running = e->u.gap.reason == RT_GAP_RUNNING;
        if (!running && !hides_something(s, e)) {
            s->harmless++;
            continue;
        }
        s->blind = true;
        if (running) continue; /* until the command ended it was seen like all others */
        /* The whole path, because without what is before it `user:x` looks harmless. */
        rt_text_clear(&masked);
        rt_mask_string(name_of_gap(s, e), &masked);
        add_gap(&list, rt_base_name(rt_text_string(&masked)), lost_by(s, e));
    }
    if (masked.failed) s->out.failed = true;
    rt_text_free(&masked);
    if (sort_gaps(s, &list)) {
        size_t shown = list.count > 4 ? 3 : list.count;
        rt_text_put(&s->out, "Incomplete: Runtell could not see everything that ");
        for (size_t i = 0; i < shown; i++) {
            rt_text_put(&s->out, i == 0 ? "" : i + 1 == list.count ? " and " : ", ");
            show_gap_name(s, list.sorted[i]);
        }
        if (shown < list.count) {
            rt_text_put(&s->out, " and ");
            rt_show_count(&s->out, list.count - shown, "more program", NULL);
        }
        rt_text_put(&s->out, " did\n");
    }
    free_gaps(&list);
}

static void put_lost(rt_text *out, unsigned lost) {
    static const struct {
        unsigned part;
        const char *name;
    } parts[] = {{RT_LOST_FILES, "its files"},
                 {RT_LOST_NET, "its connections"},
                 {RT_LOST_CHILDREN, "programs it started"},
                 {RT_LOST_ENV, "its variables"}};
    bool first = true;
    for (size_t i = 0; i < sizeof parts / sizeof *parts; i++) {
        if (!(lost & parts[i].part)) continue;
        if (!first) rt_text_put(out, ", ");
        rt_text_put(out, parts[i].name);
        first = false;
    }
}

/* What is missing is only worth telling if it is not everything. */
static void show_gap(summary *s, const rt_node *node) {
    rt_text *out = &s->out;
    unsigned everything = LOST_ACTIONS & s->record->header.watched;
    show_gap_name(s, node);
    if (s->options->all) {
        if (node->state > 1) rt_text_format(out, " (x%u)", node->state);
        rt_text_put(out, ": ");
        put_lost(out, node->flags);
    } else if ((node->flags & everything) != everything) {
        rt_text_put(out, " (");
        if (node->state > 1) rt_text_format(out, "x%u, ", node->state);
        put_lost(out, node->flags);
        rt_text_putc(out, ')');
    } else if (node->state > 1) {
        rt_text_format(out, " (x%u)", node->state);
    }
}

static void show_gaps_of(summary *s, rt_gap_reason reason, bool *first) {
    gap_list list;
    memset(&list, 0, sizeof list);
    rt_tree_init(&list.tree);
    for (size_t i = 0; i < s->record->count; i++) {
        const rt_event *e = &s->record->events[i];
        if (e->type != RT_EVENT_GAP || e->u.gap.reason != reason || !lost_by(s, e)) continue;
        if (s->options->all || reason == RT_GAP_RUNNING || hides_something(s, e)) {
            add_gap(&list, name_of_gap(s, e), lost_by(s, e));
        }
    }
    if (sort_gaps(s, &list)) {
        if (*first) heading(s, "Not seen");
        *first = false;
        size_t start = s->out.length;
        rt_text_format(&s->out, "  %s:", gap_reasons[reason]);
        for (size_t i = 0; i < list.count; i++) {
            if (s->options->all) {
                rt_text_put(&s->out, "\n    ");
            } else if (i && s->out.length - start > GAP_COLUMNS) {
                rt_text_put(&s->out, " and ");
                rt_show_count(&s->out, list.count - i, "more program", NULL);
                break;
            } else {
                rt_text_put(&s->out, i ? ", " : " ");
            }
            show_gap(s, list.sorted[i]);
        }
        rt_text_putc(&s->out, '\n');
    }
    free_gaps(&list);
}

static void show_gaps(summary *s) {
    bool first = true;
    for (int i = RT_GAP_PROTECTED; i <= RT_GAP_RUNNING; i++) {
        show_gaps_of(s, (rt_gap_reason)i, &first);
    }
    unsigned watched = s->record->header.watched;
    if (!(watched & RT_LOST_NET) || !(watched & RT_LOST_ENV)) {
        if (first) heading(s, "Not seen");
        first = false;
        rt_text_format(&s->out, "  %s: Runtell does not watch this here yet\n",
                       watched & RT_LOST_NET   ? "Environment variables"
                       : watched & RT_LOST_ENV ? "The network"
                                               : "The network and environment variables");
    }
    if (s->programs.unseen) {
        if (first) heading(s, "Not seen");
        rt_text_put(&s->out, "  How ");
        rt_show_count(&s->out, s->programs.unseen, "process", "processes");
        rt_text_put(&s->out, " started\n");
    }
}

/* ---- What was left out ---- */

static void add_rest(summary *s, bool *first, size_t count, const char *one, const char *many) {
    if (!count) return;
    if (!*first) rt_text_put(&s->out, ", ");
    rt_show_count(&s->out, count, one, many);
    *first = false;
}

static void show_rest(summary *s) {
    const rt_network_rest *net = &s->network_rest;
    bool first = true;
    if (!s->options->all && (s->system_files || s->cache_read || s->cache_opened ||
                             s->not_found || s->listed || s->checked || s->harmless ||
                             s->variables_rest.common || s->variables_rest.copied ||
                             net->name_servers || net->services ||
                             net->looked_up || net->to_itself)) {
        rt_text_put(&s->out, s->options->color ? "\x1b[1mLeft out\x1b[0m" : "Left out");
        rt_text_put(&s->out, " (--all shows everything): ");
        add_rest(s, &first, s->system_files, "system file", NULL);
        add_rest(s, &first, s->cache_opened, "cache file maybe changed",
                 "cache files maybe changed");
        add_rest(s, &first, s->cache_read, "cache file read", "cache files read");
        add_rest(s, &first, s->not_found, "place where nothing was found",
                 "places where nothing was found");
        add_rest(s, &first, s->listed, "directory listed", "directories listed");
        add_rest(s, &first, s->checked, "file only checked", "files only checked");
        add_rest(s, &first, s->harmless, "harmless program not watched",
                 "harmless programs not watched");
        add_rest(s, &first, s->variables_rest.common, "common variable looked up",
                 "common variables looked up");
        add_rest(s, &first, s->variables_rest.copied, "variable read together with all others",
                 "variables read all at once");
        add_rest(s, &first, net->looked_up, "host looked up only", "hosts looked up only");
        add_rest(s, &first, net->name_servers, "name server asked", "name servers asked");
        add_rest(s, &first, net->services, "service of the system used",
                 "services of the system used");
        add_rest(s, &first, net->to_itself, "connection of a program to itself",
                 "connections of programs to themselves");
        rt_text_putc(&s->out, '\n');
    }
}

/* ---- Interface ---- */

static bool has_failed(const summary *s) {
    const rt_run_result *result = s->options->result;
    if (result) return result->code || result->signal;
    return !s->record->complete || s->record->code || s->record->signal;
}

static void compose(summary *s) {
    s->failed = has_failed(s);
    rt_tree_walk(&s->activity.used, remember_name, s);
    rt_tree_walk(&s->activity.changes, sort_change, s);
    rt_tree_walk(&s->activity.used, sort_used, s);
    if (s->activity.used.failed || s->activity.changes.failed) s->out.failed = true;
    for (int i = 0; i < LIST_COUNT; i++) s->out.failed |= s->lists[i].failed;

    show_title(s);
    show_warning(s);
    show_changes(s);
    show_section(s, "Opened for writing, maybe changed", LIST_OPENED);
    show_network(s);
    show_section(s, "Configuration read", LIST_CONFIG);
    show_variables(s);
    show_programs(s);
    show_failures(s);
    show_section(s, "Other files read", LIST_OTHER);
    show_section(s, "Libraries loaded", LIST_LOADED);
    show_section(s, "Directories listed", LIST_LISTED);
    show_section(s, "Only checked", LIST_CHECKED);
    show_gaps(s);
    show_rest(s);
}

rt_status rt_summary_print(const rt_record *record, const rt_summary_options *options, FILE *out,
                           rt_error *err) {
    summary s;
    memset(&s, 0, sizeof s);
    s.record = record;
    s.options = options;
    for (int i = 0; i < LIST_COUNT; i++) rt_tree_init(&s.lists[i]);
    rt_status status = rt_activity_collect(&s.activity, record, err);
    if (status == RT_OK) status = rt_programs_collect(&s.programs, record, err);
    if (status == RT_OK) status = rt_network_collect(&s.network, record, options->all, err);
    if (status == RT_OK) {
        compose(&s);
        if (s.out.failed) {
            status = rt_fail(err, RT_ERR_NOMEM, 0, "out of memory");
        } else if (fwrite(s.out.data, 1, s.out.length, out) != s.out.length || fflush(out) != 0) {
            status = rt_fail(err, RT_ERR_IO, 0, "cannot write the summary: %s", strerror(errno));
        }
    }
    for (int i = 0; i < LIST_COUNT; i++) rt_tree_free(&s.lists[i]);
    rt_activity_free(&s.activity);
    rt_programs_free(&s.programs);
    rt_network_free(&s.network);
    rt_map_free(&s.known_names);
    rt_text_free(&s.renamed);
    rt_text_free(&s.out);
    return status;
}
