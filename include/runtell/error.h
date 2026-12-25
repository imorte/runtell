#ifndef RUNTELL_ERROR_H
#define RUNTELL_ERROR_H

#include <stddef.h>

typedef enum rt_status {
    RT_OK = 0,
    RT_ERR_NOMEM,
    RT_ERR_IO,
    RT_ERR_FORMAT,      /* not a valid record */
    RT_ERR_VERSION,     /* written by a newer, incompatible Runtell */
    RT_ERR_UNSUPPORTED, /* this system or this feature is not supported */
    RT_ERR_NOT_FOUND,   /* the command does not exist */
    RT_ERR_NOT_RUNNABLE /* the command exists but cannot be started */
} rt_status;

/* Filled in only when a function returns something other than RT_OK. */
typedef struct rt_error {
    rt_status status;
    size_t line; /* line of the record, 0 if not about a line */
    char message[256];
} rt_error;

/* `err` may be NULL. Returns `status`, so callers can write `return rt_fail(...)`. */
#if defined(__GNUC__)
__attribute__((format(printf, 4, 5)))
#endif
rt_status rt_fail(rt_error *err, rt_status status, size_t line, const char *format, ...);

#endif
