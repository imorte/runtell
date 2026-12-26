/* Finds the functions that the library stands in front of. */
#ifndef RUNTELL_LINUX_SYMBOLS_H
#define RUNTELL_LINUX_SYMBOLS_H

/*
 * The function of this name that the program would call without us, or NULL. `known` remembers
 * it for the next time.
 */
void *rt_next_symbol(void **known, const char *name);

#endif
