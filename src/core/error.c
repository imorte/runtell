#include "runtell/error.h"

#include <stdarg.h>
#include <stdio.h>

rt_status rt_fail(rt_error *err, rt_status status, size_t line, const char *format, ...) {
    if (err) {
        va_list args;
        err->status = status;
        err->line = line;
        va_start(args, format);
        vsnprintf(err->message, sizeof err->message, format, args);
        va_end(args);
    }
    return status;
}
