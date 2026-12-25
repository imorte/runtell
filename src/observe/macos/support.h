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

uint64_t rt_clock_us(void); /* the same clock in every process */

/* `directory` is where a relative path starts, NULL for the working directory. */
bool rt_absolute(const char *directory, const char *path, char out[RT_PATH_SIZE]);

/* The value of `name` or NULL. `env` may be NULL. */
const char *rt_env_get(char *const *env, const char *name);

/*
 * Finds a program the way execvp does. `path` is the value of PATH, NULL for the
 * system's default. The result is what execvp would run, possibly relative.
 */
bool rt_find_program(const char *directory, const char *path, const char *name,
                     char out[RT_PATH_SIZE]);

#endif
