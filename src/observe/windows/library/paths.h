/* Turning the names used inside Windows into ordinary paths. */
#ifndef RUNTELL_PATHS_H
#define RUNTELL_PATHS_H

#include "nt.h"
#include "text.h"

#include "runtell/event.h"

#define RT_PATH_UNITS 32768 /* a UNICODE_STRING cannot hold more */

/* Too large for the stack of a thread we know nothing about. */
typedef struct rt_paths {
    wchar_t wide[RT_PATH_UNITS + 16];
    size_t length;
    bool redirected; /* a 32-bit program named a file in System32 */
    union {
        UNICODE_STRING string; /* followed by its text */
        char space[sizeof(UNICODE_STRING) + RT_PATH_UNITS * sizeof(wchar_t)];
        wchar_t text[RT_PATH_UNITS];
    } object;
    char first[RT_UTF8_SIZE(RT_PATH_UNITS + 16)];
    char second[RT_UTF8_SIZE(RT_PATH_UNITS + 16)];
} rt_paths;

/* NULL if there is no memory. Takes no lock. */
rt_paths *rt_paths_take(void);
void rt_paths_give(rt_paths *p);

/*
 * These put a path like C:\dir\file or \\server\share\file into p->wide. They return
 * false if the name does not belong to a file: pipes, consoles, NUL, whole disks.
 */
bool rt_path_of_name(rt_paths *p, const OBJECT_ATTRIBUTES *name);
bool rt_path_of_handle(rt_paths *p, HANDLE file);
bool rt_path_of_dos_name(rt_paths *p, const UNICODE_STRING *name);

/* Adds the name of an entry to the path of a directory. */
bool rt_path_append(rt_paths *p, const wchar_t *name, size_t count);

/* Looks whether there is something at the path in p->wide. Overwrites p->object. */
rt_existed rt_path_look(rt_paths *p);

#endif
