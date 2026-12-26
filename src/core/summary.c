#include "summary.h"

#include "activity.h"
#include "classify.h"
#include "display.h"
#include "map.h"
#include "programs.h"
#include "text.h"

#include <errno.h>
#include <string.h>

/* Files that are shown as one list. */
typedef enum list_id {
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
    [LIST_WRITTEN] = 8,      [LIST_MADE] = 3,        [LIST_DELETED] = 4,
    [LIST_OPENED] = 4,
    [LIST_CONFIG] = 7,       [LIST_OTHER] = 5,       [LIST_MISSING] = 7,
    [LIST_READ_DENIED] = 4,  [LIST_WRITE_DENIED] = 4, [LIST_READ_FAILED] = 3,
    [LIST_WRITE_FAILED] = 3, [LIST_CHECK_DENIED] = 3,
    [LIST_ASKED] = 6,
};
#define MISSING_LINES 10 /* for LIST_MISSING if the command has failed: here is why */
#define PROGRAM_LINES 9
#define RENAME_LINES 4
#define GAP_LINES 4

typedef struct summary {
    const rt_record *record;
    const rt_summary_options *options;
    rt_text out;
    rt_activity activity;
    rt_programs programs;
    rt_tree lists[LIST_COUNT];
    rt_map known_names; /* hashes of file names, with FOUND and WANTED_HERE */
    rt_text renamed;
    size_t renames;
    unsigned lost; /* everything the gaps say is missing */
    bool failed;   /* the command, as far as we know */

    /* What was counted instead of shown. */
    size_t temporary;
    size_t system_files;
    size_t cache_read;
    size_t cache_written;
    size_t not_found;
    size_t asked;
    size_t listed;
    size_t checked;
} summary;

/* ---- Sorting files into lists ---- */

static void add_to(summary *s, list_id id, const char *path, bool whole) {
    rt_node *node = rt_tree_add(&s->lists[id], path);
    if (!node) return;
    node->flags |= whole ? RT_SHOW_WHOLE | RT_SHOW_FILE : RT_SHOW_FILE;
    if (rt_is_env_file(path)) node->flags |= RT_SHOW_ALONE;
    else if (rt_is_known_config(path)) node->flags |= RT_SHOW_KNOWN;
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
    if (class == RT_CLASS_DEVICE) return;
    if (class == RT_CLASS_CACHE && !all) {
        if (node->state == RT_CHANGE_OPENED) s->cache_read++;
        else if (node->state != RT_CHANGE_MADE) s->cache_written++;
        return;
    }
    switch (node->state) {
    case RT_CHANGE_OPENED:
        add_to(s, LIST_OPENED, path, false);
        break;
    case RT_CHANGE_WRITTEN:
        add_to(s, LIST_WRITTEN, path, false);
        break;
    case RT_CHANGE_MADE: {
        /* The files in it say enough. */
        bool empty = true;
        for (const rt_node *child = node->first_child; child; child = child->next) {
            if (child->state != RT_CHANGE_NONE) empty = false;
        }
        if (empty || all) add_to(s, LIST_MADE, path, true);
        break;
    }
    case RT_CHANGE_DELETED: {
        rt_node *shown = rt_tree_add(&s->lists[LIST_DELETED], path);
        /* A directory stands for its files, but is not one of them. */
        if (shown) shown->flags |= node->first_child ? RT_SHOW_WHOLE : RT_SHOW_FILE;
        if (shown && all) shown->flags |= RT_SHOW_FILE;
        break;
    }
    case RT_CHANGE_RENAMED:
        if (s->renames++ < RENAME_LINES || all) {
            rt_text_put(&s->renamed, "  renamed  ");
            rt_show_path(&s->renamed, node->origin, false);
            rt_text_put(&s->renamed, " -> ");
            rt_show_path(&s->renamed, path, false);
            rt_text_putc(&s->renamed, '\n');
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
        rt_show_exit(&s->out, result ? result->code : r->code, result ? result->signal : r->signal);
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
    bool nothing = is_empty(s, LIST_WRITTEN) && is_empty(s, LIST_MADE) &&
                   is_empty(s, LIST_DELETED) && s->renames == 0;
    heading(s, "Changed");
    show_list(s, LIST_WRITTEN, "  wrote    ");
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
        bool blind = !s->record->complete || s->record->skipped ||
                     (s->lost & (RT_LOST_FILES | RT_LOST_CHILDREN));
        rt_text_put(&s->out, blind                        ? "  nothing that could be seen\n"
                             : is_empty(s, LIST_OPENED) ? "  nothing\n"
                                                        : "  nothing for certain\n");
    }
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

/* ---- What could not be seen ---- */

/* Followed by the programs concerned. */
static const char *const gap_reasons[] = {
    [RT_GAP_PROTECTED] = "The system does not allow watching",
    [RT_GAP_STATIC] = "Statically linked, so library calls are invisible",
    [RT_GAP_ARCH] = "Built for another processor architecture",
    [RT_GAP_INJECT] = "Runtell could not get into",
    [RT_GAP_TRACE] = "Tracing system calls is not available for",
    [RT_GAP_ENV_BULK] = "Read all environment variables at once",
    [RT_GAP_DROPPED] = "Events were lost on the way from",
    [RT_GAP_RUNNING] = "Still running, so what it does from now on is unknown",
};

static void show_lost(rt_text *out, unsigned lost) {
    static const struct {
        rt_lost bit;
        const char *name;
    } names[] = {{RT_LOST_FILES, "files"},
                 {RT_LOST_NET, "network"},
                 {RT_LOST_ENV, "environment variables"},
                 {RT_LOST_CHILDREN, "programs it started"}};
    const char *before = ": ";
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
        if (!(lost & names[i].bit)) continue;
        rt_text_put(out, before);
        rt_text_put(out, names[i].name);
        before = ", ";
    }
}

typedef struct gap_list {
    summary *summary;
    size_t shown;
    size_t more;
    unsigned more_lost;
} gap_list;

static void show_gap(void *context, rt_node *node, const char *path) {
    gap_list *list = context;
    rt_text *out = &list->summary->out;
    if (!node->flags) return;
    if (list->shown == GAP_LINES && !list->summary->options->all) {
        list->more++;
        list->more_lost |= node->flags;
        return;
    }
    list->shown++;
    rt_text_put(out, "    ");
    rt_show_path(out, path, false);
    if (node->state > 1) rt_text_format(out, " (x%u)", node->state);
    show_lost(out, node->flags);
    rt_text_putc(out, '\n');
}

/* The programs with this gap: `flags` is what was lost, `state` how often. */
static void show_gaps_of(summary *s, rt_gap_reason reason) {
    rt_tree programs;
    gap_list list = {s, 0, 0, 0};
    rt_tree_init(&programs);
    for (size_t i = 0; i < s->record->count; i++) {
        const rt_event *e = &s->record->events[i];
        if (e->type != RT_EVENT_GAP || e->u.gap.reason != reason) continue;
        const char *what = e->u.gap.what;
        if (!what) what = rt_programs_path(&s->programs, e->proc);
        rt_node *node = rt_tree_add(&programs, what ? what : "(unknown program)");
        if (!node) break;
        node->flags |= e->u.gap.lost;
        node->state++;
    }
    if (programs.top.first_child) {
        rt_text_format(&s->out, "  %s:\n", gap_reasons[reason]);
        rt_tree_walk(&programs, show_gap, &list);
    }
    if (list.more) {
        rt_text_put(&s->out, "    and ");
        rt_show_count(&s->out, list.more, "more program", NULL);
        show_lost(&s->out, list.more_lost);
        rt_text_putc(&s->out, '\n');
    }
    if (programs.failed) s->out.failed = true;
    rt_tree_free(&programs);
}

static void show_gaps(summary *s) {
    if (!s->lost && !s->programs.unseen) return;
    heading(s, "Not seen");
    for (int i = RT_GAP_PROTECTED; i <= RT_GAP_RUNNING; i++) show_gaps_of(s, (rt_gap_reason)i);
    if (s->programs.unseen) {
        rt_text_put(&s->out, "  How ");
        rt_show_count(&s->out, s->programs.unseen, "process", "processes");
        rt_text_put(&s->out, " started\n");
    }
}

/* ---- What was left out ---- */

static void add_rest(summary *s, bool *first, size_t count, const char *one, const char *many) {
    if (!count) return;
    rt_text_put(&s->out, *first ? "  " : ", ");
    rt_show_count(&s->out, count, one, many);
    *first = false;
}

static void show_rest(summary *s) {
    size_t net = 0, env = 0;
    bool first = true;
    for (size_t i = 0; i < s->record->count; i++) {
        net += s->record->events[i].type == RT_EVENT_NET;
        env += s->record->events[i].type == RT_EVENT_ENV;
    }
    if (!s->options->all &&
        (s->system_files || s->cache_read || s->cache_written || s->not_found || s->listed ||
         s->checked)) {
        heading(s, "Left out (--all shows everything)");
        add_rest(s, &first, s->system_files, "system file", NULL);
        add_rest(s, &first, s->cache_written, "cache file changed", "cache files changed");
        add_rest(s, &first, s->cache_read, "cache file read", "cache files read");
        add_rest(s, &first, s->not_found, "place where nothing was found",
                 "places where nothing was found");
        add_rest(s, &first, s->listed, "directory listed", "directories listed");
        add_rest(s, &first, s->checked, "file only checked", "files only checked");
        rt_text_putc(&s->out, '\n');
    }
    if (net + env) {
        heading(s, "In the record, but this version cannot show it");
        first = true;
        add_rest(s, &first, net, "network event", NULL);
        add_rest(s, &first, env, "environment lookup", NULL);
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
    for (size_t i = 0; i < s->record->count; i++) {
        if (s->record->events[i].type == RT_EVENT_GAP) s->lost |= s->record->events[i].u.gap.lost;
    }
    rt_tree_walk(&s->activity.used, remember_name, s);
    rt_tree_walk(&s->activity.changes, sort_change, s);
    rt_tree_walk(&s->activity.used, sort_used, s);
    if (s->activity.used.failed || s->activity.changes.failed) s->out.failed = true;
    for (int i = 0; i < LIST_COUNT; i++) s->out.failed |= s->lists[i].failed;

    show_title(s);
    show_changes(s);
    show_section(s, "Opened for writing, maybe changed", LIST_OPENED);
    show_section(s, "Configuration read", LIST_CONFIG);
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
    rt_map_free(&s.known_names);
    rt_text_free(&s.renamed);
    rt_text_free(&s.out);
    return status;
}
