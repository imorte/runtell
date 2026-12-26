/* Finds the functions that the library stands in front of. */
#ifndef RUNTELL_LINUX_SYMBOLS_H
#define RUNTELL_LINUX_SYMBOLS_H

#include <stdbool.h>
#include <stddef.h>

typedef struct rt_symbol {
    char name[20];
    void *function; /* NULL if there is none */
} rt_symbol;

/*
 * Fills in the functions of these names that the program would call without us. No library may
 * be loaded or closed at the same time. False if it is too early.
 */
bool rt_find_symbols(rt_symbol *wanted, size_t count);

#endif
