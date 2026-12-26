/* Listens to our library inside the programs, see library/report.h. */
#include "follow.h"
#include "library/report.h"
#include "remote.h"

#include <limits.h>
#include <stddef.h>
#include <string.h>

void rt_report_silence(const rt_process *process, bool quiet) {
    uint64_t value = quiet;
    if (!process->library) return;
    rt_remote_write(process->pid, process->library + offsetof(rt_library_note, quiet), &value,
                    sizeof value);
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

void rt_report_read(rt_tracer *t, rt_task *task) {
    if (task->args[1] == RT_REPORT_ENV) read_variable(t, task);
}
