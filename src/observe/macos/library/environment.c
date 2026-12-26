/*
 * Hooks for looking up environment variables. Programs do this in loops and in signal
 * handlers, so all but the first lookup of a name must cost next to nothing.
 */
#include "library.h"
#include "seen.h"

#include <stdlib.h>
#include <string.h>

/* A forked child has a copy: it is the same program, and its parent has reported these. */
#define NAMES 1024
static _Atomic(uint64_t) looked_up[NAMES];

static __attribute__((noinline)) void report_lookup(const char *name, const char *value) {
    rt_event e;
    memset(&e, 0, sizeof e);
    e.type = RT_EVENT_ENV;
    e.u.env.name = name;
    e.u.env.is_set = value != NULL;
    e.u.env.value = rt_env_value_is_harmless(name, strlen(name)) ? value : NULL;
    rt_emit(&e);
}

static char *hook_getenv(const char *name) {
    char *value = getenv(name);
    if (!name || !*name || !rt_observing()) return value;
    /* macOS also accepts "NAME=value" and ignores the value. That is none of our business. */
    if (strchr(name, '=')) return value;
    size_t length = strlen(name);
    uint64_t key = rt_seen_mix(RT_SEEN_START, name, length);
    key = rt_seen_mix(key, value ? "=" : "", 1);
    /* For these the answer is more than whether there is one. */
    if (value && rt_env_value_is_harmless(name, length)) {
        key = rt_seen_mix(key, value, strlen(value));
    }
    /* Lookups are only a hint. If there are too many different ones, the rest is left out. */
    if (rt_seen_add(looked_up, NAMES, key) == RT_SEEN_NEW) report_lookup(name, value);
    return value;
}
RT_INTERPOSE(hook_getenv, getenv);
