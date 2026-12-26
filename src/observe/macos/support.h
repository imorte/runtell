/*
 * Helpers that work inside other programs: no allocation from the heap, no locks,
 * no stdio, usable in a forked child of a program with threads.
 */
#ifndef RUNTELL_MACOS_SUPPORT_H
#define RUNTELL_MACOS_SUPPORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/syslimits.h>
#include <sys/types.h>

/* Room for a directory and a path below it, both as long as the system allows. */
#define RT_PATH_SIZE (2 * PATH_MAX)

/* Memory that is released all at once. */
typedef struct rt_scratch {
    char *base;
    size_t used;
} rt_scratch;

bool rt_scratch_open(rt_scratch *s);
void rt_scratch_close(rt_scratch *s);
void *rt_scratch_alloc(rt_scratch *s, size_t size); /* NULL when full */
char *rt_scratch_join(rt_scratch *s, const char *const *parts, size_t count);

/*
 * The usual calls, except that a cancelled thread does not end inside of them: the
 * program did not make them and does not expect it.
 */
int rt_open(const char *path, int flags, ...) __asm("_open$NOCANCEL");
int rt_close(int fd) __asm("_close$NOCANCEL");
int rt_fcntl(int fd, int command, ...) __asm("_fcntl$NOCANCEL");
ssize_t rt_pread(int fd, void *out, size_t size, off_t offset) __asm("_pread$NOCANCEL");

char *rt_number_text(uint64_t number, char out[24]); /* returns `out` */

uint64_t rt_clock_us(void); /* the same clock in every process */

/* False if the process has ended, also if nobody has waited for it yet. */
bool rt_is_running(uint64_t pid);
bool rt_is_stopped(uint64_t pid);

/* Whether a file may get that big. The system ends programs that go beyond their limit. */
bool rt_may_write(uint64_t size);

/*
 * RT_PATH_SIZE bytes for a short time. They are not on the stack, because a thread can
 * have as little as 8 KB of that. NULL if there is no memory; giving back NULL is fine.
 */
char *rt_buffer_take(void);
void rt_buffer_give(char *buffer);

/* In a forked child: the threads that had taken some do not exist any more. */
void rt_buffers_reset(void);

/* The three parts one after the other, cut if they are too long. */
void rt_path_join(char out[RT_PATH_SIZE], const char *a, const char *b, const char *c);

/* Adds a relative path to the directory that is in `out`. */
bool rt_path_append(char out[RT_PATH_SIZE], const char *path);

/* `directory` is where a relative path starts, NULL for the working directory. */
bool rt_absolute(const char *directory, const char *path, char out[RT_PATH_SIZE]);

/* The value of `name` or NULL. `env` may be NULL. */
const char *rt_env_get(char *const *env, const char *name);

/*
 * What may be said about an environment, for `env` of a PROCESS event: names, and values
 * only of those that are harmless. Leaves out what starts with `without`, unless that is
 * NULL. NULL if there is no memory.
 */
const char *const *rt_env_names(rt_scratch *memory, char *const *env, const char *without);

/*
 * Finds a program the way execvp does. `path` is the value of PATH, NULL for the
 * system's default. The result is what execvp would run, possibly relative.
 */
bool rt_find_program(const char *directory, const char *path, const char *name,
                     char out[RT_PATH_SIZE]);

#endif
