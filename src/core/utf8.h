#ifndef RUNTELL_UTF8_H
#define RUNTELL_UTF8_H

#include <stddef.h>

/* Length of the UTF-8 sequence at `s`, or 0 if the bytes are not valid UTF-8. */
size_t rt_utf8_length(const char *s, const char *end);

/* The character of a sequence that rt_utf8_length found to be valid. */
unsigned long rt_utf8_decode(const char *s, size_t length);

#endif
