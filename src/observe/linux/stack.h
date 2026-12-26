/*
 * What the system has put on the stack of a program that starts: arguments, environment and
 * some numbers. At that moment nobody else has seen it, and nobody shares it.
 */
#ifndef RUNTELL_LINUX_STACK_H
#define RUNTELL_LINUX_STACK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

typedef struct rt_stack {
    uint64_t pointer;
    uint64_t end;
    uint64_t *words; /* argc, argv, NULL, the environment, NULL, pairs of numbers */
    size_t count;
    size_t capacity;
    size_t variables;  /* where in `words` the environment begins */
    size_t numbers;    /* the same for the pairs */
    size_t preload;    /* where LD_PRELOAD is, or 0 */
    bool native;       /* otherwise it is a program of 32 bits */
    bool loader_talks; /* a variable asks the loader to print what it does */
    bool changed;      /* `words` is not what is on the stack */
} rt_stack;

/* False if it cannot be read; errno tells why, and `stack` is empty. */
bool rt_stack_read(pid_t tid, rt_stack *stack);
void rt_stack_free(rt_stack *stack);

/* One of the numbers, such as AT_BASE, or 0. */
uint64_t rt_stack_number(const rt_stack *stack, uint64_t type);

/*
 * The names of the variables, each with its NUL, and with the value only where that is allowed.
 * NULL if they cannot be read; errno tells why. A program that starts another one before our
 * library has cleaned up passes on the variable for `library`: it is left out, here and in
 * `words`.
 */
char *rt_stack_variables(pid_t tid, rt_stack *stack, const char *library, size_t *size);

/* The same for a program that runs already, or for ourselves: what it was started with. */
char *rt_environment(pid_t pid, size_t *size);

/*
 * Puts `words` on the stack. If `library` is not NULL, there will also be a variable that makes
 * the loader of the program load it, until the library removes it again. Returns where the
 * rt_library_note is, or 0 if there is none.
 */
uint64_t rt_stack_write(pid_t tid, const rt_stack *stack, const char *library);

#endif
