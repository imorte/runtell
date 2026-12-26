/* Listens to our library inside the programs, see library/report.h. */
#include "follow.h"
#include "library/report.h"
#include "remote.h"

#include <arpa/inet.h>
#include <limits.h>
#include <netinet/in.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

/* No lookup uses more of the stack than this, and no program leaves more at once. */
#define DEEP (8u << 20)

/* More addresses than any name has. */
#define ADDRESSES 4096

static void set_quiet(const rt_process *process, uint64_t value) {
    rt_remote_write(process->pid, process->library + offsetof(rt_library_note, quiet), &value,
                    sizeof value);
}

static bool is_quiet(const rt_process *process) {
    uint64_t value;
    return rt_remote_read(process->pid, process->library + offsetof(rt_library_note, quiet),
                          &value, sizeof value) && value;
}

void rt_report_silence(rt_tracer *t, rt_process *process, bool quiet) {
    if (!process->library) return;
    if (!quiet && process->borrows) {
        rt_report_give_back(t, process);
        return;
    }
    set_quiet(process, quiet);
    const rt_process *parent = rt_tasks_process(&t->tasks, process->parent);
    /* Has this reached the parent as well? */
    process->borrows = quiet && process->forked && parent && !parent->filtered &&
                       parent->library == process->library && is_quiet(parent);
}

void rt_report_give_back(rt_tracer *t, rt_process *process) {
    if (!process->borrows) return;
    process->borrows = false;
    /* Another thread of the parent can have such a child as well, and it still needs this. */
    for (size_t i = 0; i < RT_BUCKETS; i++) {
        for (const rt_process *p = t->tasks.processes[i]; p; p = p->next) {
            if (p->borrows && p->library == process->library) return;
        }
    }
    const rt_process *parent = rt_tasks_process(&t->tasks, process->parent);
    if (parent && !parent->filtered) set_quiet(parent, 0);
}

/*
 * What a process does between fork and the start of another program belongs to its parent, as
 * long as that is still the same program.
 */
static rt_process *find_owner(rt_tracer *t, rt_process *process) {
    const rt_program *program = process->program;
    while (process && !process->announced) process = rt_tasks_process(&t->tasks, process->parent);
    return process && process->program == program ? process : NULL;
}

static void read_variable(rt_tracer *t, rt_task *task) {
    char name[PATH_MAX], value[PATH_MAX];
    rt_process *owner = find_owner(t, task->process);
    rt_event e = {.type = RT_EVENT_ENV};
    if (!owner || !rt_remote_path(task->tid, task->args[2], name)) return;
    if (!name[0] || strchr(name, '=')) return;
    e.u.env.name = name;
    e.u.env.is_set = task->args[3] != 0;
    if (e.u.env.is_set && task->args[4] && rt_env_value_is_harmless(name, strlen(name)) &&
        rt_remote_path(task->tid, task->args[4], value)) {
        e.u.env.value = value;
    }
    /* The library remembers what it has told us, but not what other forks have. */
    uint64_t hash = rt_reported_hash(RT_REPORTED_NOTHING, name);
    if (e.u.env.is_set) hash = rt_reported_hash(hash, "=");
    if (rt_reported_add(&owner->reported, hash)) rt_follow_event(t, owner, &e);
}

/* ---- Lookups ---- */

/* An address needs no lookup. The older ways to write one are allowed as well. */
static bool is_address(const char *host) {
    char text[INET6_ADDRSTRLEN];
    struct in_addr in;
    struct in6_addr in6;
    size_t length = strcspn(host, "%");
    if (inet_aton(host, &in)) return true;
    if (length >= sizeof text) return false;
    memcpy(text, host, length);
    text[length] = '\0';
    return inet_pton(AF_INET6, text, &in6) == 1;
}

/* Reports the lookup and forgets it. */
static void finish(rt_tracer *t, rt_task *task, rt_result result) {
    rt_lookup *l = task->lookup;
    rt_event e = {.type = RT_EVENT_NET};
    if (!l) return;
    e.u.net.op = RT_NET_RESOLVE;
    e.u.net.result = result;
    e.u.net.host = l->host;
    if (l->addrs) l->addrs[l->count] = NULL;
    e.u.net.addrs = (const char *const *)l->addrs;
    if (l->host) rt_follow_event(t, task->process, &e);
    rt_task_forget_lookup(task);
}

/* The library could not say how it ended, but may have written it down. */
static void finish_silent(rt_tracer *t, rt_task *task, const rt_lookup_state *state) {
    bool ended = state && state->ended == task->lookup->number;
    if (ended && state->result == RT_NO_RESULT) rt_task_forget_lookup(task);
    else finish(t, task, ended && state->result <= RT_RESULT_PENDING ? (rt_result)state->result
                                                                    : RT_RESULT_ERROR);
}

static bool read_state(const rt_task *task, rt_lookup_state *state) {
    return rt_remote_read(task->tid, task->lookup->state, state, sizeof *state);
}

bool rt_report_is_lookup(rt_tracer *t, rt_task *task) {
    const rt_lookup *l = task->lookup;
    rt_lookup_state state;
    if (!l) return false;
    bool below = task->stack < l->stack, known = read_state(task, &state);
    uint64_t distance = below ? l->stack - task->stack : task->stack - l->stack;
    bool running = known && state.running == l->number;
    if (running && distance > DEEP) return false; /* a signal handler with a stack of its own */
    if (running && below) return true;
    finish_silent(t, task, known ? &state : NULL);
    return false;
}

void rt_report_end(rt_tracer *t, rt_task *task) {
    rt_lookup_state state;
    if (task->lookup) finish_silent(t, task, read_state(task, &state) ? &state : NULL);
}

static void begin(rt_tracer *t, rt_task *task) {
    char host[PATH_MAX] = "";
    rt_report_end(t, task); /* the last one, if nobody has told us */
    if (task->args[3] && !rt_remote_path(task->tid, task->args[3], host)) return;
    rt_lookup *l = calloc(1, sizeof *l);
    if (!l) {
        t->queue.dropped = true;
        return;
    }
    l->state = task->args[2];
    l->number = task->args[4];
    l->stack = task->stack;
    if (host[0] && !is_address(host)) l->host = strdup(host);
    task->lookup = l;
}

static void add_address(rt_lookup *l, const unsigned char *bytes) {
    char text[INET6_ADDRSTRLEN];
    struct in6_addr in6;
    memcpy(&in6, bytes, sizeof in6);
    if (IN6_IS_ADDR_V4MAPPED(&in6)) inet_ntop(AF_INET, bytes + 12, text, sizeof text);
    else inet_ntop(AF_INET6, bytes, text, sizeof text);
    for (size_t i = 0; i < l->count; i++) {
        if (strcmp(l->addrs[i], text) == 0) return;
    }
    char **addrs = realloc(l->addrs, (l->count + 2) * sizeof *addrs);
    if (!addrs) return;
    l->addrs = addrs;
    addrs[l->count] = strdup(text);
    if (addrs[l->count]) l->count++;
}

static void found(rt_task *task) {
    unsigned char addresses[16][16];
    uint64_t count = task->args[4];
    if (count > 16 || task->lookup->count + count > ADDRESSES ||
        !rt_remote_read(task->tid, task->args[3], addresses, (size_t)count * 16)) {
        return;
    }
    for (size_t i = 0; i < count; i++) add_address(task->lookup, addresses[i]);
}

void rt_report_read(rt_tracer *t, rt_task *task) {
    const uint64_t *args = task->args;
    bool ours = task->lookup && task->lookup->number == args[2];
    switch (args[1]) {
    case RT_REPORT_ENV:
        read_variable(t, task);
        break;
    case RT_REPORT_LOOKUP:
        begin(t, task);
        break;
    case RT_REPORT_FOUND:
        if (ours) found(task);
        break;
    case RT_REPORT_LOOKUP_END:
        if (ours) finish_silent(t, task, &(rt_lookup_state){.ended = args[2], .result = args[3]});
        break;
    default:
        break;
    }
}
