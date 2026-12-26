/* The processes and threads that are being observed. */
#ifndef RUNTELL_LINUX_TASKS_H
#define RUNTELL_LINUX_TASKS_H

#include "calls.h"

#include "runtell/event.h"

#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

/* Shared by a process and the copies it makes of itself with fork. */
typedef struct rt_program {
    unsigned users;
    char *path;
    const char **argv; /* or NULL if unknown */
    char *text;        /* what argv points to */
    bool foreign;      /* makes its calls by the rules of another architecture */
} rt_program;

/* A file that was opened for reading and may turn out to be a library. */
typedef struct rt_opened {
    int fd; /* -1: unused */
    bool loaded;
    uint64_t position; /* of its event in the queue */
} rt_opened;

#define RT_OPENED 16

typedef struct rt_process {
    pid_t pid;
    pid_t parent;
    rt_program *program;
    bool announced; /* a PROCESS event was sent */
    bool starting;  /* the command, before it becomes the program we were asked to run */
    bool stopped;   /* by a signal such as SIGSTOP */
    bool own_view;  /* the same path may lead it to another file than us */
    bool supervised; /* another program may answer its calls, and we do not see those */
    unsigned char gaps[RT_GAP_RUNNING + 1]; /* what was already reported as lost, by reason */
    rt_opened opened[RT_OPENED];
    unsigned next_opened;
    struct rt_process *next;
} rt_process;

/* A thread. `call` is what it is doing right now, NULL if nothing we follow. */
typedef struct rt_task {
    pid_t tid;
    rt_process *process;
    bool early; /* its parent has not told us about it yet */
    const rt_call *call;
    char *path;
    char *to;
    int hidden; /* errno: why we could not find out a path, 0 if we could */
    rt_existed existed; /* whether there was something where the call puts a file */
    uint64_t flags;
    uint64_t first; /* the first argument */
    int fd;
    struct rt_task *next;
} rt_task;

#define RT_BUCKETS 1024

typedef struct rt_tasks {
    rt_task *tasks[RT_BUCKETS];
    rt_process *processes[RT_BUCKETS];
} rt_tasks;

/* The functions that add something return NULL when out of memory. */
rt_task *rt_tasks_find(rt_tasks *t, pid_t tid);
rt_task *rt_tasks_add(rt_tasks *t, pid_t tid, rt_process *process);
void rt_tasks_remove(rt_tasks *t, pid_t tid);

rt_process *rt_tasks_process(rt_tasks *t, pid_t pid);
/* A copy of `parent`, or without a program if that is NULL. */
rt_process *rt_tasks_add_process(rt_tasks *t, pid_t pid, const rt_process *parent);
void rt_tasks_remove_process(rt_tasks *t, pid_t pid);

/* Makes the process a copy of `parent`, which it was forked from. */
void rt_process_copy(rt_process *process, const rt_process *parent);

/* The thread is no longer inside a call. */
void rt_task_forget_call(rt_task *task);

/* `text` holds `size` bytes: the arguments, each with its NUL. May be NULL. */
rt_program *rt_program_new(const char *path, const char *text, size_t size);
void rt_program_release(rt_program *program);

#endif
