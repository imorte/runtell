#include "tasks.h"

#include <stdlib.h>
#include <string.h>

static size_t bucket(pid_t id) {
    return (size_t)id % RT_BUCKETS;
}

rt_task *rt_tasks_find(rt_tasks *t, pid_t tid) {
    rt_task *task = t->tasks[bucket(tid)];
    while (task && task->tid != tid) task = task->next;
    return task;
}

rt_task *rt_tasks_add(rt_tasks *t, pid_t tid, rt_process *process) {
    rt_task *task = calloc(1, sizeof *task);
    if (!task) return NULL;
    task->tid = tid;
    task->process = process;
    task->next = t->tasks[bucket(tid)];
    t->tasks[bucket(tid)] = task;
    process->threads++;
    return task;
}

void rt_task_set_ending(rt_task *task, bool ending) {
    if (task->ending == ending) return;
    task->ending = ending;
    if (ending) task->process->threads--;
    else task->process->threads++;
}

void rt_task_forget_call(rt_task *task) {
    free(task->path);
    free(task->to);
    task->path = NULL;
    task->to = NULL;
    task->hidden = 0;
    task->port = 0;
    task->silenced = false;
    task->existed = RT_EXISTED_UNKNOWN;
    task->call = NULL;
}

void rt_task_forget_lookup(rt_task *task) {
    rt_lookup *l = task->lookup;
    if (!l) return;
    for (size_t i = 0; i < l->count; i++) free(l->addrs[i]);
    free(l->addrs);
    free(l->host);
    free(l);
    task->lookup = NULL;
}

void rt_tasks_remove(rt_tasks *t, pid_t tid) {
    rt_task **p = &t->tasks[bucket(tid)];
    while (*p && (*p)->tid != tid) p = &(*p)->next;
    rt_task *task = *p;
    if (!task) return;
    *p = task->next;
    rt_task_set_ending(task, true);
    rt_task_forget_call(task);
    rt_task_forget_lookup(task);
    free(task);
}

rt_process *rt_tasks_process(rt_tasks *t, pid_t pid) {
    rt_process *process = t->processes[bucket(pid)];
    while (process && process->pid != pid) process = process->next;
    return process;
}

void rt_process_copy(rt_process *process, const rt_process *parent) {
    if (parent->program) parent->program->users++;
    rt_program_release(process->program);
    process->program = parent->program;
    process->parent = parent->pid;
    process->forked = true;
    process->own_view |= parent->own_view;
    process->supervised |= parent->supervised;
    process->filtered |= parent->filtered;
    process->restricted |= parent->restricted;
    process->library = parent->library;
}

rt_process *rt_tasks_add_process(rt_tasks *t, pid_t pid, const rt_process *parent) {
    rt_process *process = calloc(1, sizeof *process);
    if (!process) return NULL;
    process->pid = pid;
    for (size_t i = 0; i < RT_OPENED; i++) process->opened[i].fd = -1;
    if (parent) rt_process_copy(process, parent);
    process->next = t->processes[bucket(pid)];
    t->processes[bucket(pid)] = process;
    return process;
}

void rt_tasks_remove_process(rt_tasks *t, pid_t pid) {
    rt_process **p = &t->processes[bucket(pid)];
    while (*p && (*p)->pid != pid) p = &(*p)->next;
    rt_process *process = *p;
    if (!process) return;
    /* Its threads have ended before it. This is only for one we may have missed. */
    for (size_t i = 0; i < RT_BUCKETS; i++) {
        for (rt_task *task = t->tasks[i], *next; task; task = next) {
            next = task->next;
            if (task->process == process) rt_tasks_remove(t, task->tid);
        }
    }
    *p = process->next;
    rt_program_release(process->program);
    free(process->reported.seen);
    free(process->script);
    free(process);
}

/* FNV-1a */
uint64_t rt_reported_hash(uint64_t before, const char *text) {
    for (; *text; text++) before = (before ^ (unsigned char)*text) * 0x100000001b3u;
    return before;
}

bool rt_reported_add(rt_reported *c, uint64_t hash) {
    if (!hash) hash = 1;
    if (c->count * 2 >= c->capacity) {
        rt_reported bigger = {NULL, 0, c->capacity ? c->capacity * 4 : 16};
        bigger.seen = calloc(bigger.capacity, sizeof *bigger.seen);
        if (!bigger.seen) return true; /* rather twice than never */
        for (size_t i = 0; i < c->capacity; i++) {
            if (c->seen[i]) rt_reported_add(&bigger, c->seen[i]);
        }
        free(c->seen);
        *c = bigger;
    }
    size_t i = (size_t)(hash ^ hash >> 32) % c->capacity; /* the lower bits alone are weak */
    for (; c->seen[i]; i = (i + 1) % c->capacity) {
        if (c->seen[i] == hash) return false;
    }
    c->seen[i] = hash;
    c->count++;
    return true;
}

/* Copies `size` bytes of strings, each with its NUL, and makes a list of them. */
static bool copy_strings(const char *from, size_t size, char **text, const char ***list) {
    size_t count = 0;
    for (size_t i = 0; i < size; i++) count += from[i] == '\0';
    *text = malloc(size + 1);
    *list = malloc((count + 1) * sizeof **list);
    if (!*text || !*list) {
        free(*text);
        free(*list);
        *text = NULL;
        *list = NULL;
        return false;
    }
    if (size) memcpy(*text, from, size);
    const char *p = *text;
    for (size_t i = 0; i < count; i++) {
        (*list)[i] = p;
        p += strlen(p) + 1;
    }
    (*list)[count] = NULL;
    return true;
}

rt_program *rt_program_new(const char *path, const char *text, size_t size) {
    rt_program *program = calloc(1, sizeof *program);
    if (!program) return NULL;
    program->users = 1;
    program->path = strdup(path);
    /* An empty list is known. Only a missing list should cause a gap. */
    if (!program->path || (text && !copy_strings(text, size, &program->text, &program->argv))) {
        rt_program_release(program);
        return NULL;
    }
    return program;
}

bool rt_program_set_env(rt_program *program, const char *names, size_t size) {
    return copy_strings(names, size, &program->names, &program->env);
}

void rt_program_release(rt_program *program) {
    if (!program || --program->users > 0) return;
    free(program->path);
    free(program->script);
    free(program->argv);
    free(program->text);
    free(program->env);
    free(program->names);
    free(program);
}
