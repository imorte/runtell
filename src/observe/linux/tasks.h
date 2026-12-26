/* The processes and threads that are being observed. */
#ifndef RUNTELL_LINUX_TASKS_H
#define RUNTELL_LINUX_TASKS_H

#include "calls.h"
#include "stack.h"

#include "runtell/event.h"

#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

/* Shared by a process and the copies it makes of itself with fork. */
typedef struct rt_program {
    unsigned users;
    char *path;
    char *script;      /* or NULL */
    const char **argv; /* or NULL if unknown */
    const char **env;  /* or NULL if unknown */
    char *text;        /* what argv points to */
    char *names;       /* what env points to */
    rt_gap_reason hidden; /* why env is not known */
    bool foreign;      /* makes its calls by the rules of another architecture */
} rt_program;

/* What was reported about a program and must not be repeated, as hashes. */
#define RT_REPORTED_NOTHING 0xcbf29ce484222325u
uint64_t rt_reported_hash(uint64_t before, const char *text);

typedef struct rt_reported {
    uint64_t *seen; /* 0: free */
    size_t count;
    size_t capacity;
} rt_reported;

/* False if it was there before. */
bool rt_reported_add(rt_reported *reported, uint64_t hash);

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
    bool forked;    /* and has not started a program since then */
    bool own_view;  /* the same path may lead it to another file than us */
    bool supervised; /* another program may answer its calls, and we do not see those */
    bool filtered;   /* it has forbidden itself some calls, perhaps those of our library */
    bool restricted; /* the same for files */
    char *script;    /* the command is a script that names no program to run it */
    uint64_t library; /* the rt_library_note for our library, or 0 */
    bool borrows;     /* its note is that of its parent, which is quiet because of it */
    enum { RT_LOADED, RT_ADDED, RT_OPENED_LIBRARY } loading; /* what the loader does with it */
    rt_reported reported;
    size_t threads; /* that are not ending */
    size_t sockets; /* how many rt_sockets has for it */
    size_t sockets_limit; /* when to look for closed ones among them, 0: at the usual number */
    unsigned char gaps[RT_GAP_RUNNING + 1]; /* what was already reported as lost, by reason */
    rt_opened opened[RT_OPENED];
    unsigned next_opened;
    struct rt_process *next;
} rt_process;

/* A thread that looks up a host with the help of our library. */
typedef struct rt_lookup {
    uint64_t state;  /* where the thread has its rt_lookup_state */
    uint64_t number;
    uint64_t stack; /* everything below is part of the lookup */
    char *host;
    char **addrs;
    size_t count;
} rt_lookup;

/* A thread. `call` is what it is doing right now, NULL if nothing we follow. */
typedef struct rt_task {
    pid_t tid;
    rt_process *process;
    bool early; /* its parent has not told us about it yet */
    bool ending; /* and will do nothing more */
    bool connects; /* it has begun a connection whose outcome was not known at once */
    const rt_call *call;
    char *path;
    char *to;
    int hidden; /* errno: why we could not find out a path, 0 if we could */
    rt_existed existed; /* whether there was something where the call puts a file */
    uint64_t flags;
    uint64_t args[6]; /* of the call */
    uint64_t stack; /* its stack pointer in the call */
    int fd;
    int port;
    bool silenced; /* because of this call our library is quiet */
    rt_lookup *lookup; /* or NULL */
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

/* The thread is about to end, or lives on after all. */
void rt_task_set_ending(rt_task *task, bool ending);

rt_process *rt_tasks_process(rt_tasks *t, pid_t pid);
/* A copy of `parent`, or without a program if that is NULL. */
rt_process *rt_tasks_add_process(rt_tasks *t, pid_t pid, const rt_process *parent);
void rt_tasks_remove_process(rt_tasks *t, pid_t pid);

/* Makes the process a copy of `parent`, which it was forked from. */
void rt_process_copy(rt_process *process, const rt_process *parent);

/* The thread is no longer inside a call. */
void rt_task_forget_call(rt_task *task);
void rt_task_forget_lookup(rt_task *task);

/* `text` holds `size` bytes: the arguments, each with its NUL. May be NULL. */
rt_program *rt_program_new(const char *path, const char *text, size_t size);

/* The same for the environment. False when out of memory. */
bool rt_program_set_env(rt_program *program, const char *names, size_t size);
void rt_program_release(rt_program *program);

#endif
