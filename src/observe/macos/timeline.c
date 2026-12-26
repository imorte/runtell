#include "timeline.h"
#include "channel.h"
#include "segment.h"
#include "support.h"

#include <signal.h>
#include <stdlib.h>
#include <string.h>

#define NONE SIZE_MAX
#define BUCKETS 4096
#define LOST_ALL (RT_LOST_FILES | RT_LOST_NET | RT_LOST_ENV | RT_LOST_CHILDREN)

/* A start, an exit or a gap. */
typedef struct step {
    rt_event event;
    size_t order;
    bool dropped;
    char *text; /* owns the strings of the event */
    const char **lists; /* and this its lists of strings */
} step;

/* One life of a process id: the system uses them again. */
typedef struct process {
    uint64_t pid;
    size_t older; /* the previous entry in the same bucket */

    /* The program it runs now, as indexes of steps or NONE. */
    size_t start;
    size_t gap;
    bool forked;   /* it is still the parent's program */
    bool busy;     /* and has done something */
    bool expected; /* our library should load, but has not reported yet */

    /* What the last exec replaced, in case it fails. */
    size_t previous;
    bool previous_dropped;

    /* If that was only a fork: whose program it ran, and from when to when. */
    uint64_t borrowed_from;
    uint64_t borrowed_us, returned_us;

    uint64_t last_us;
    uint64_t end_us;
    bool ended;
    bool waited; /* the parent saw it end, which settles the code */
    int64_t code;
    const char *signal;
} process;

struct rt_timeline {
    uint64_t root;
    step *steps;
    size_t step_count, step_capacity;
    process *processes;
    size_t process_count, process_capacity;
    size_t buckets[BUCKETS];
    bool lost;     /* something is missing, and we do not know what */
    bool admitted; /* the same, but there is a gap for it already */
    bool stranger; /* a process that we do not know has lost events */
    uint64_t now_us;

    /* While replaying. */
    rt_sink sink;
    size_t next;
};

/* ---- Storage ---- */

rt_timeline *rt_timeline_new(void) {
    rt_timeline *t = calloc(1, sizeof *t);
    if (t) rt_timeline_clear(t, 0);
    return t;
}

void rt_timeline_clear(rt_timeline *t, uint64_t root) {
    for (size_t i = 0; i < t->step_count; i++) {
        free(t->steps[i].text);
        free((void *)t->steps[i].lists);
    }
    t->root = root;
    t->step_count = t->process_count = 0;
    t->lost = t->admitted = t->stranger = false;
    for (size_t i = 0; i < BUCKETS; i++) t->buckets[i] = NONE;
}

void rt_timeline_free(rt_timeline *t) {
    if (!t) return;
    rt_timeline_clear(t, 0);
    free(t->steps);
    free(t->processes);
    free(t);
}

static bool grow(rt_timeline *t, void **items, size_t *capacity, size_t count, size_t size) {
    if (count < *capacity) return true;
    size_t bigger = *capacity ? *capacity * 2 : 64;
    void *p = realloc(*items, bigger * size);
    if (!p) {
        t->lost = true;
        return false;
    }
    *items = p;
    *capacity = bigger;
    return true;
}

static const char *keep(char **to, const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char *copy = memcpy(*to, s, n);
    *to += n;
    return copy;
}

/* Adds to both numbers what a list takes. */
static void measure(const char *const *list, size_t *size, size_t *count) {
    if (!list) return;
    for (; *list; list++) {
        *size += strlen(*list) + 1;
        ++*count;
    }
    ++*count;
}

static const char *const *keep_list(char **to, const char ***list_to, const char *const *list) {
    const char **copy = *list_to;
    if (!list) return NULL;
    while (*list) *(*list_to)++ = keep(to, *list++);
    *(*list_to)++ = NULL;
    return copy;
}

/* What the step had before stays until its strings have been copied: they can be the same. */
static bool copy_start(step *s, const rt_event *event) {
    size_t size = strlen(event->u.process.path) + 1, count = 1; /* never nothing */
    if (event->u.process.script) size += strlen(event->u.process.script) + 1;
    measure(event->u.process.argv, &size, &count);
    measure(event->u.process.env, &size, &count);
    char *text = malloc(size), *to = text;
    const char **lists = malloc(count * sizeof *lists), **list_to = lists;
    if (!text || !lists) {
        free(text);
        free((void *)lists);
        return false;
    }
    rt_event copy = *event;
    copy.u.process.path = keep(&to, event->u.process.path);
    copy.u.process.script = keep(&to, event->u.process.script);
    copy.u.process.argv = keep_list(&to, &list_to, event->u.process.argv);
    copy.u.process.env = keep_list(&to, &list_to, event->u.process.env);
    free(s->text);
    free((void *)s->lists);
    s->event = copy;
    s->text = text;
    s->lists = lists;
    return true;
}

/* Returns the index of a copy of the event, or NONE. */
static size_t add_step(rt_timeline *t, const rt_event *event) {
    if (!grow(t, (void **)&t->steps, &t->step_capacity, t->step_count, sizeof *t->steps)) {
        return NONE;
    }
    step *s = &t->steps[t->step_count];
    memset(s, 0, sizeof *s);
    s->event = *event;
    s->order = t->step_count++; /* freed with the timeline from here on */
    bool ok = true;
    if (event->type == RT_EVENT_PROCESS) {
        ok = copy_start(s, event);
    } else if (event->type == RT_EVENT_GAP && event->u.gap.what) {
        ok = (s->text = strdup(event->u.gap.what)) != NULL;
        s->event.u.gap.what = s->text;
    }
    if (!ok) {
        s->dropped = true;
        t->lost = true;
        return NONE;
    }
    return s->order;
}

static void drop(rt_timeline *t, size_t at) {
    if (at != NONE) t->steps[at].dropped = true;
}

/* The latest life of this process id, or NULL. */
static process *find(const rt_timeline *t, uint64_t pid) {
    for (size_t i = t->buckets[pid % BUCKETS]; i != NONE; i = t->processes[i].older) {
        if (t->processes[i].pid == pid) return &t->processes[i];
    }
    return NULL;
}

static process *add_process(rt_timeline *t, uint64_t pid) {
    if (!grow(t, (void **)&t->processes, &t->process_capacity, t->process_count,
              sizeof *t->processes)) {
        return NULL;
    }
    process *p = &t->processes[t->process_count];
    memset(p, 0, sizeof *p);
    p->pid = pid;
    p->start = p->gap = p->previous = NONE;
    p->older = t->buckets[pid % BUCKETS];
    t->buckets[pid % BUCKETS] = t->process_count++;
    return p;
}

/* ---- Working out what happened ---- */

/* Everything about the program is unknown, or at least it may be. */
static void add_gap(rt_timeline *t, process *p, rt_gap_reason reason, uint64_t time_us) {
    rt_event gap;
    memset(&gap, 0, sizeof gap);
    gap.type = RT_EVENT_GAP;
    gap.proc = p->pid;
    gap.time_us = time_us;
    gap.u.gap.reason = reason;
    gap.u.gap.lost = LOST_ALL;
    if (p->start != NONE) {
        const rt_event *start = &t->steps[p->start].event;
        gap.u.gap.what = start->u.process.path;
        if (start->u.process.env || start->u.process.same_env) gap.u.gap.lost &= ~RT_LOST_ENV;
    }
    p->gap = add_step(t, &gap);
}

/* The program was started so that our library loads, and never reported. */
static void settle_expected(rt_timeline *t, process *p) {
    if (!p->expected || p->start == NONE) return;
    p->expected = false;
    add_gap(t, p, RT_GAP_INJECT, t->steps[p->start].event.time_us);
}

/* Between two programs there can be some that nobody has reported. */
static uint64_t known_parent(const rt_timeline *t, uint64_t pid, const rt_start *start) {
    if (pid == t->root) return 0;
    if (start->parent != pid && find(t, start->parent)) return start->parent;
    if (start->nearest != pid && find(t, start->nearest)) return start->nearest;
    return t->root;
}

/*
 * The parent has reported the start, and now the program itself does. The parent knows what
 * it asked for, but only the program what it really got. The two only differ if we have not
 * foreseen something that the system does.
 */
static void complete_start(rt_timeline *t, size_t at, const rt_event *event) {
    rt_event both = t->steps[at].event;
    if (event->u.process.argv) both.u.process.argv = event->u.process.argv;
    if (event->u.process.env) both.u.process.env = event->u.process.env;
    if (!copy_start(&t->steps[at], &both)) t->lost = true;
}

static void undo_exec(rt_timeline *t, process *p) {
    if (p->previous == NONE) return;
    drop(t, p->start);
    drop(t, p->gap);
    if (p->previous_dropped) t->steps[p->previous].dropped = false;
    p->forked = p->previous_dropped;
    p->busy = !p->forked;
    p->start = p->previous;
    p->borrowed_from = 0;
    p->previous = p->gap = NONE;
    p->expected = false;
}

static void add_start(rt_timeline *t, const rt_event *event) {
    rt_start start = rt_start_decode(event->u.process.parent);
    rt_event clean = *event;
    process *p = find(t, event->proc);
    bool same_life =
        p && !p->ended && start.kind != RT_START_SPAWN && start.kind != RT_START_FORK;

    if (start.kind == RT_START_FAILED) {
        if (same_life) undo_exec(t, p);
        return;
    }
    if (start.kind == RT_START_FORK && p && !p->ended && p->forked) return; /* both sides */
    if (same_life && start.kind == RT_START_LOADED && p->expected) {
        p->expected = false;
        if (p->start != NONE) complete_start(t, p->start, event);
        return;
    }
    if (start.kind == RT_START_FORK) {
        const process *parent = find(t, start.parent);
        if (parent && parent->start != NONE) {
            clean.u.process.script = t->steps[parent->start].event.u.process.script;
        }
    }
    if (same_life && p->start != NONE) {
        settle_expected(t, p);
        clean.u.process.parent = t->steps[p->start].event.u.process.parent;
        /* A fork that does nothing but start a program is one event, not two. */
        p->previous_dropped = p->forked && !p->busy;
        if (p->previous_dropped) {
            drop(t, p->start);
            p->borrowed_from = clean.u.process.parent;
            p->borrowed_us = t->steps[p->start].event.time_us;
            p->returned_us = event->time_us;
        }
        p->previous = p->start;
    } else {
        clean.u.process.parent = known_parent(t, event->proc, &start);
        if (!same_life && !(p = add_process(t, event->proc))) return;
    }
    p->start = add_step(t, &clean);
    p->gap = NONE;
    p->forked = start.kind == RT_START_FORK;
    p->busy = false;
    p->expected = start.loads;
    p->last_us = event->time_us;
}

/* The strings of an event are gone when the timeline is replayed. */
static const char *lasting_signal(const char *name) {
    for (int i = 1; name && i < NSIG; i++) {
        if (strcmp(rt_signal_name(i), name) == 0) return rt_signal_name(i);
    }
    return NULL;
}

static void add_exit(rt_timeline *t, const rt_event *event) {
    process *p = find(t, event->proc);
    bool waited = event->u.exit.code & RT_EXIT_WAITED;
    if (!p) return;
    if (!p->ended) p->end_us = event->time_us;
    if (!p->ended || (waited && !p->waited)) {
        p->code = event->u.exit.code & ~RT_EXIT_WAITED;
        p->signal = lasting_signal(event->u.exit.signal);
    }
    p->ended = true;
    p->waited |= waited;
}

void rt_timeline_add(void *context, const rt_event *event) {
    rt_timeline *t = context;
    if (event->type == RT_EVENT_PROCESS) {
        add_start(t, event);
    } else if (event->type == RT_EVENT_EXIT) {
        add_exit(t, event);
    } else {
        process *p = find(t, event->proc);
        if (event->type == RT_EVENT_GAP) {
            size_t at = add_step(t, event);
            if (event->u.gap.reason == RT_GAP_DROPPED && !event->u.gap.what) t->admitted = true;
            if (p && p->start != NONE && t->steps[p->start].event.time_us == event->time_us) {
                p->gap = at;
            }
        } else if (p) {
            /* execvp looks up PATH, and libraries look up something whenever there is a fork. */
            if (event->type != RT_EVENT_ENV) p->busy = true;
            p->last_us = event->time_us;
        }
    }
}

void rt_timeline_add_lost(rt_timeline *t, uint64_t pid, uint64_t time_us) {
    process *p = find(t, pid);
    if (!p) {
        t->stranger = true;
        return;
    }
    p->expected = false; /* that report is among them */
    add_gap(t, p, RT_GAP_DROPPED, time_us);
}

static bool is_running(const process *p) {
    return !p->ended && rt_is_running(p->pid);
}

bool rt_timeline_running(const rt_timeline *t) {
    for (size_t i = 0; i < t->process_count; i++) {
        if (is_running(&t->processes[i])) return true;
    }
    return false;
}

static int rank(const step *s) {
    return s->event.type == RT_EVENT_PROCESS ? 0 : s->event.type == RT_EVENT_GAP ? 1 : 2;
}

static int by_time(const void *a, const void *b) {
    const step *x = a, *y = b;
    if (x->event.time_us != y->event.time_us) return x->event.time_us < y->event.time_us ? -1 : 1;
    if (rank(x) != rank(y)) return rank(x) - rank(y);
    return x->order < y->order ? -1 : x->order > y->order;
}

void rt_timeline_finish(rt_timeline *t, uint64_t now_us) {
    t->now_us = now_us;
    /* The report we expect may be among what is missing. */
    bool complete = !t->lost && !t->admitted;
    /* The youngest first: if a child ended in the same moment, then before its parent. */
    for (size_t i = t->process_count; i-- > 0;) {
        process *p = &t->processes[i];
        rt_event e;
        memset(&e, 0, sizeof e);
        e.proc = p->pid;
        if (complete) settle_expected(t, p);
        if (p->ended) {
            e.type = RT_EVENT_EXIT;
            /* Other threads can go on for a moment after one has called exit. */
            e.time_us = p->last_us > p->end_us ? p->last_us : p->end_us;
            e.u.exit.code = p->code;
            e.u.exit.signal = p->signal;
            add_step(t, &e);
        } else if (p->start != NONE && is_running(p)) {
            /* Left in the background: what it does from now on is not recorded. */
            add_gap(t, p, RT_GAP_RUNNING, now_us);
        } else if (p->start != NONE && p->gap == NONE && complete) {
            /* Killed, probably, and nobody could tell us. */
            add_gap(t, p, RT_GAP_DROPPED, p->last_us);
        }
    }
    if (t->step_count) qsort(t->steps, t->step_count, sizeof *t->steps, by_time);
}

/* ---- Passing on ---- */

/* Passes on the steps before `event`, or all that are left. */
static void flush(rt_timeline *t, const rt_event *event) {
    for (; t->next < t->step_count; t->next++) {
        const step *s = &t->steps[t->next];
        if (event) {
            uint64_t at = s->event.time_us;
            if (at > event->time_us || (at == event->time_us && rank(s) == 2)) return;
        }
        if (!s->dropped) t->sink.event(t->sink.context, &s->event);
    }
}

/* Whose program this process ran at that time, if it was a fork that only started another. */
static uint64_t borrowed_from(const rt_timeline *t, uint64_t pid, uint64_t time_us) {
    for (size_t i = t->buckets[pid % BUCKETS]; i != NONE; i = t->processes[i].older) {
        const process *p = &t->processes[i];
        if (p->pid == pid && time_us >= p->borrowed_us && time_us <= p->returned_us) {
            return p->borrowed_from;
        }
    }
    return 0;
}

/* Who an event belongs to: such a fork is not in the record. */
static uint64_t owner(const rt_timeline *t, uint64_t pid, uint64_t time_us) {
    /* Programs can write anything into their segments, also forks that lead in a circle. */
    for (int forks = 0; forks < 100; forks++) {
        uint64_t parent = borrowed_from(t, pid, time_us);
        if (!parent) break;
        pid = parent;
    }
    return pid;
}

static void pass_on(void *context, const rt_event *event) {
    rt_timeline *t = context;
    if (event->type == RT_EVENT_PROCESS || event->type == RT_EVENT_EXIT ||
        event->type == RT_EVENT_GAP) {
        return; /* already among the steps */
    }
    flush(t, event);
    rt_event own = *event;
    if (event->type == RT_EVENT_ENV) own.proc = owner(t, event->proc, event->time_us);
    t->sink.event(t->sink.context, &own);
}

void rt_timeline_replay(rt_timeline *t, const char *session_dir, uint64_t start_us, rt_sink sink) {
    rt_sink own = {pass_on, t};
    t->sink = sink;
    t->next = 0;
    if (rt_segments_replay(session_dir, start_us, t->root, own, NULL) != RT_OK) t->lost = true;
    flush(t, NULL);
    if ((!t->lost && !t->stranger) || t->admitted) return;
    rt_event gap;
    memset(&gap, 0, sizeof gap);
    gap.type = RT_EVENT_GAP;
    gap.proc = t->root;
    gap.time_us = t->now_us;
    gap.u.gap.reason = RT_GAP_DROPPED;
    gap.u.gap.lost = LOST_ALL;
    sink.event(sink.context, &gap);
}
