/* What kind of file a path is, judged by its name alone. */
#ifndef RUNTELL_CLASSIFY_H
#define RUNTELL_CLASSIFY_H

#include <stdbool.h>

typedef enum rt_class {
    RT_CLASS_OTHER,
    RT_CLASS_CONFIG,  /* settings and credentials: what makes two machines differ */
    RT_CLASS_MANAGED, /* a tool looks after it: node_modules, .git */
    RT_CLASS_SYSTEM,  /* comes with the system or its package manager */
    RT_CLASS_CACHE,   /* can be deleted and nothing changes */
    RT_CLASS_DEVICE   /* not a file on a disk */
} rt_class;

/* `path` is as in a record: "~/.npmrc", "$PROJECT/package.json", "/usr/lib/x". */
rt_class rt_classify(const char *path);

/* `.env`, `.env.local`: settings that keep a program from starting if they are missing. */
bool rt_is_env_file(const char *path);

/*
 * A setting that people know by its name, such as package.json or .npmrc, in a place where it
 * is one.
 */
bool rt_is_known_config(const char *path);

/* A file whose whole purpose is to keep passwords or keys, or that often has some. */
bool rt_holds_secrets(const char *path);

/* Outside the home directory, but people and not only packages put files here: /etc, /opt. */
bool rt_is_shared_place(const char *path);

/* Shells try the terminal, `ps` everything in /proc, and Node.js looks for settings of AIX. */
bool rt_fails_everywhere(const char *path);

/* A device that keeps what is written to it: a disk, a setting of the system. */
bool rt_is_lasting_device(const char *path);

#endif
