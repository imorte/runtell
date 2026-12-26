#ifndef RUNTELL_TEXT_H
#define RUNTELL_TEXT_H

#include <stdbool.h>
#include <stddef.h>
#include <wchar.h>

/* Bytes needed for `n` UTF-16 units in UTF-8, with the final zero. */
#define RT_UTF8_SIZE(n) (3 * (n) + 1)

/*
 * Converts to UTF-8 and returns the length. `out` has room for RT_UTF8_SIZE(count).
 * Windows allows file names that are not valid UTF-16; a lone surrogate becomes the
 * three bytes it would take in UTF-8, so nothing is lost.
 */
size_t rt_utf8(char *out, const wchar_t *text, size_t count);

/*
 * The same for the name of an environment variable: in upper case, because Windows does not
 * care. Only the letters of ASCII are changed.
 */
size_t rt_utf8_name(char *out, const wchar_t *name, size_t count);

/*
 * Splits a command line exactly like CommandLineToArgvW, which cannot be used inside
 * other programs because it would load shell32.dll. The result is NULL-terminated and
 * freed with rt_free_arguments. NULL if there is no memory.
 *
 * With `shell` it follows cmd.exe instead: all that comes after /c or /k is a single
 * argument, the command that cmd.exe will run.
 */
const char **rt_split_arguments(const wchar_t *line, size_t count, bool shell);
void rt_free_arguments(const char **arguments);

/* Compares without case the first letters of `text` with `prefix`, which is ASCII. */
bool rt_starts_with(const wchar_t *text, size_t count, const wchar_t *prefix);

#endif
