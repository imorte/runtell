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
    return task;
}

void rt_task_forget_call(rt_task *task) {
    free(task->path);
    free(task->to);
    task->path = NULL;
    task->to = NULL;
    task->hidden = 0;
    task->existed = RT_EXISTED_UNKNOWN;
    task->call = NULL;
}

void rt_tasks_remove(rt_tasks *t, pid_t tid) {
    rt_task **p = &t->tasks[bucket(tid)];
    while (*p && (*p)->tid != tid) p = &(*p)->next;
    rt_task *task = *p;
    if (!task) return;
    *p = task->next;
    rt_task_forget_call(task);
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
    process->own_view |= parent->own_view;
    process->supervised |= parent->supervised;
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
    free(process);
}

rt_program *rt_program_new(const char *path, const char *text, size_t size) {
    rt_program *program = calloc(1, sizeof *program);
    if (!program) return NULL;
    program->users = 1;
    program->path = strdup(path);
    if (text && size > 0) {
        size_t count = 0;
        for (size_t i = 0; i < size; i++) count += text[i] == '\0';
        program->text = malloc(size);
        program->argv = malloc((count + 1) * sizeof *program->argv);
        if (program->text && program->argv) {
            memcpy(program->text, text, size);
            const char *p = program->text;
            for (size_t i = 0; i < count; i++) {
                program->argv[i] = p;
                p += strlen(p) + 1;
            }
            program->argv[count] = NULL;
        }
    }
    if (!program->path || (text && size > 0 && (!program->text || !program->argv))) {
        rt_program_release(program);
        return NULL;
    }
    return program;
}

void rt_program_release(rt_program *program) {
    if (!program || --program->users > 0) return;
    free(program->path);
    free(program->argv);
    free(program->text);
    free(program);
}
