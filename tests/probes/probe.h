/*
 * What the probes share. Every function that touches a file makes one call for it,
 * so the record of a probe can be predicted line by line. Paths are UTF-8 on every
 * system.
 */
#ifndef PROBE_H
#define PROBE_H

#include <stdbool.h>
#include <stddef.h>

typedef enum outcome { DONE, MISSING, DENIED, OTHER_ERROR } outcome;

/*
 * A probe that did not do what its test is about proves nothing, so it stops with
 * PROBE_BROKEN and says why.
 */
#define PROBE_BROKEN 99
#define WANT(wanted, call) want((wanted), (call), #call)
void want(outcome wanted, outcome got, const char *call);
void broken(const char *why);

outcome read_file(const char *path);
/* `mode` is that of fopen. */
outcome write_file(const char *path, const char *mode);
outcome check_path(const char *path);
outcome list_directory(const char *path);
outcome make_directory(const char *path);
outcome change_directory(const char *path);
outcome rename_path(const char *from, const char *to);
outcome delete_file(const char *path);
outcome delete_directory(const char *path);

/* The program `name` next to this one. `self` is argv[0], an absolute path. */
const char *sibling(const char *self, const char *name);

/*
 * Starts a program with up to 16 arguments, waits for it and returns its exit code:
 * 128 + signal if it was killed, -1 if it could not be started.
 */
int start(const char *program, const char *const *arguments);
int start_without_environment(const char *program, const char *const *arguments);

#endif
