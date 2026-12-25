/* What kind of file a path is, judged by its name alone. */
#ifndef RUNTELL_CLASSIFY_H
#define RUNTELL_CLASSIFY_H

#include <stdbool.h>

typedef enum rt_class {
    RT_CLASS_OTHER,
    RT_CLASS_CONFIG,     /* settings and credentials: what makes two machines differ */
    RT_CLASS_DEPENDENCY, /* installed packages, such as node_modules */
    RT_CLASS_SYSTEM,     /* comes with the system or its package manager */
    RT_CLASS_CACHE,      /* can be deleted and nothing changes */
    RT_CLASS_DEVICE      /* not a file on a disk */
} rt_class;

/* `path` is as in a record: "~/.npmrc", "$PROJECT/package.json", "/usr/lib/x". */
rt_class rt_classify(const char *path);

/* Does the name alone look like settings? Says nothing about where the file is. */
bool rt_is_config_name(const char *path);

#endif
