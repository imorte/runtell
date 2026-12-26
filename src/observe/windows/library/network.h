/* What the hooks for connections (network.c) and for names (lookups.c) share. */
#ifndef RUNTELL_NETWORK_H
#define RUNTELL_NETWORK_H

#include "library.h" /* first: it includes windows.h in the way that ntstatus.h needs */

#include "addresses.h"
#include "paths.h"

/* We are inside of another function of the network, or of our own code. */
static inline bool rt_network_is_quiet(void) {
    return rt_thread_is(RT_QUIET | RT_NETWORK);
}

#endif
