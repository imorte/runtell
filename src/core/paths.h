/*
 * Turns the paths an observer reports into the paths of a record: absolute, with
 * `/`, and with the home, project and temporary directories replaced by a name.
 *
 * Works on text only and never looks at the disk, so records of any system can be
 * cleaned on any other.
 */
#ifndef RUNTELL_PATHS_H
#define RUNTELL_PATHS_H

#include "text.h"

#include <stdbool.h>
#include <stddef.h>

typedef enum rt_path_style { RT_PATHS_LINUX, RT_PATHS_MACOS, RT_PATHS_WINDOWS } rt_path_style;

/* If two places are the same directory, the first one here gives the name. */
typedef enum rt_place { RT_PLACE_PROJECT, RT_PLACE_HOME, RT_PLACE_TMP } rt_place;

#define RT_PATHS_MAX_ROOTS 16

typedef struct rt_paths {
    rt_path_style style;
    size_t count;
    struct {
        char *path;
        size_t length;
        rt_place place;
    } roots[RT_PATHS_MAX_ROOTS];
} rt_paths;

/*
 * Names a directory. The same place can be added under several spellings, for
 * example with symlinks resolved. NULL, relative paths and the root of the file
 * system are ignored: replacing `/` would hide where every file is.
 */
void rt_paths_add(rt_paths *paths, rt_place place, const char *directory);

/* Appends the clean path to `out`. What is not absolute only gets its slashes fixed. */
void rt_paths_clean(const rt_paths *paths, const char *path, rt_text *out);

/*
 * Appends a command-line argument with the named directories inside it replaced, as
 * in `--prefix=/home/me/x` or `-I/home/me/x`. Everything else stays as it is.
 */
void rt_paths_clean_argument(const rt_paths *paths, const char *argument, rt_text *out);

void rt_paths_free(rt_paths *paths);

#endif
