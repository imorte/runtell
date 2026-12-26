/*
 * Runs a scene of an actor under the observer and turns what was observed into text, which can
 * be compared with what should be there.
 */
#ifndef RUNTELL_TESTS_LINUX_HARNESS_H
#define RUNTELL_TESTS_LINUX_HARNESS_H

#include "runtell/record.h"

#include <stddef.h>
#include <stdio.h>
#include <sys/types.h>

#define SKIPPED 77
#define OUT_SIZE (1 << 20)

extern const char *observe_path;
extern const char *actors;   /* directory */
extern const char *libraries; /* directory */
extern char work[64];        /* holds the next three */
extern char scene[80];       /* where the actor works, "@" in the expected events */
extern char session[80];
extern char record_path[80];
extern char actor[4096];     /* the program to run */

typedef struct test {
    const char *name;
    void (*run)(void);
} test;

/* What `main` does. The list ends with an empty one. */
int run_test(int argc, char **argv, const test *tests);

_Noreturn void fail(const char *format, ...);
_Noreturn void skip(const char *why);

/* Fails with errno. */
void check(bool ok, const char *what);

void use_actor(const char *name);
void in_scene(char *path, size_t size, const char *name);
void pause_ms(int ms);

/* Waits until the actor has created the file. */
void await(const char *name);

/* What to do in the new process before it becomes the observer. */
typedef void (*preparation)(void);

#define COMMAND(...) ((const char *const[]){__VA_ARGS__, NULL})
pid_t start(preparation prepare, const char *const *command);
int wait_for(pid_t pid);

/* Returns the exit code of the observer. */
int run(preparation prepare, const char *const *command);

/* ---- What was observed ---- */

extern rt_record record;
extern char out[OUT_SIZE];
bool in_test(const char *path);
void read_record(void);

/*
 * Puts the events into `out`, one per line: processes, gaps, the network, files of the scene
 * and those variables that start with TEST_, and NODE_ENV.
 */
void show(void);
int count_lines(const char *with);
void expect(const char *expected);
void expect_code(int64_t code, int signal);

/* Runs a scene of the actor and expects this. */
void play(const char *name, const char *expected);

/* ---- Being somebody else ---- */

void become_nobody(void);
void need_root(void);

/* Copies the actor into the scene, so that owner and mode can be changed. */
void copy_actor(const char *name, mode_t mode);

#endif
