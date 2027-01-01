#include "runtell/event.h"

#include <stddef.h>
#include <string.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

/* Defines <prefix>_name and <prefix>_from_name for an enum counted from 0. */
#define DEFINE_NAMES(type, ...)                                                                    \
    static const char *const type##_names[] = {__VA_ARGS__};                                       \
    const char *type##_name(type v) {                                                              \
        return (size_t)v < COUNT(type##_names) ? type##_names[(size_t)v] : NULL;                   \
    }                                                                                              \
    bool type##_from_name(const char *name, type *out) {                                           \
        for (size_t i = 0; i < COUNT(type##_names); i++) {                                         \
            if (strcmp(name, type##_names[i]) == 0) {                                              \
                *out = (type)i;                                                                    \
                return true;                                                                       \
            }                                                                                      \
        }                                                                                          \
        return false;                                                                              \
    }

/* The order must match the enums in event.h. */
DEFINE_NAMES(rt_event_type, "process", "exit", "file", "net", "env", "gap")
DEFINE_NAMES(rt_result, "ok", "missing", "denied", "error", "refused", "timeout", "unreachable",
             "in-use", "pending")
DEFINE_NAMES(rt_file_op, "read", "write", "list", "probe", "load", "mkdir", "delete", "rename")
DEFINE_NAMES(rt_net_op, "resolve", "connect", "listen")
DEFINE_NAMES(rt_net_proto, "tcp", "udp", "unix", "other")
DEFINE_NAMES(rt_gap_reason, "protected", "static", "arch", "inject", "trace", "dropped", "running",
             "other")

bool rt_result_fits(rt_event_type type, rt_result result) {
    return rt_result_name(result) && (type == RT_EVENT_NET || result <= RT_RESULT_ERROR);
}

static const struct {
    rt_lost bit;
    const char *name;
} lost_names[] = {
    {RT_LOST_FILES, "files"},
    {RT_LOST_NET, "net"},
    {RT_LOST_ENV, "env"},
    {RT_LOST_CHILDREN, "children"},
    {RT_LOST_ARGUMENTS, "arguments"},
};

const char *rt_lost_name(rt_lost single_bit) {
    for (size_t i = 0; i < COUNT(lost_names); i++) {
        if (lost_names[i].bit == single_bit) return lost_names[i].name;
    }
    return NULL;
}

bool rt_lost_from_name(const char *name, rt_lost *out) {
    for (size_t i = 0; i < COUNT(lost_names); i++) {
        if (strcmp(name, lost_names[i].name) == 0) {
            *out = lost_names[i].bit;
            return true;
        }
    }
    return false;
}
