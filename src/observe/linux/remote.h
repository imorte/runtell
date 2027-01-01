/* Looking into an observed process. Nothing found there is trusted. */
#ifndef RUNTELL_LINUX_REMOTE_H
#define RUNTELL_LINUX_REMOTE_H

#include "runtell/event.h"

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/types.h>

#define RT_LINK_SIZE (PATH_MAX + 64)

/* False if any part cannot be read; errno tells why. */
bool rt_remote_read(pid_t tid, uint64_t address, void *to, size_t size);

/* Reads up to the end of the page at most. Returns how much, or -1. */
ssize_t rt_remote_some(pid_t tid, uint64_t address, void *to, size_t size);

/* False unless everything was written. Does not work for programs we may not look into. */
bool rt_remote_write(pid_t tid, uint64_t address, const void *from, size_t size);

/*
 * Copies a path into `to`, which holds PATH_MAX bytes, and always terminates it. A
 * longer one is cut: the system refuses it anyway. False if it cannot be read; errno
 * tells why.
 */
bool rt_remote_path(pid_t tid, uint64_t address, char *to);

/*
 * Reads /proc/<tid>/<name>, a link to a file, into `to`, which holds RT_LINK_SIZE
 * bytes. False if that is not possible or the link does not lead to a file.
 */
bool rt_remote_link(pid_t tid, const char *name, char *to);

/*
 * For a process with its own root or its own mounts: true if `path` leads it to the same
 * file as us. The path starts at the link `name`, which reads as `base`.
 */
bool rt_remote_same_file(pid_t tid, const char *name, const char *base, const char *path);

/* The same for a library with an absolute path, and whether the process may run what is there. */
bool rt_remote_can_load(pid_t tid, const char *path);

/*
 * Whether there is something at the path, itself a link or not. The path starts at the link
 * `name`. `own_view` as above; `below`: nothing in the path leads out of where it starts.
 */
rt_existed rt_remote_existed(pid_t tid, const char *name, const char *path, bool own_view,
                             bool below);

/*
 * Reads up to 1 MiB of /proc/<pid>/<name>. For cmdline, reads the whole list (up to 6 MiB)
 * or returns NULL. An empty argument list has size zero. Otherwise `size` includes the final NUL.
 */
char *rt_remote_text(pid_t pid, const char *name, size_t *size);

/* Describes the file that the link leads to. */
bool rt_remote_stat(pid_t tid, const char *name, struct stat *st);

bool rt_remote_is_directory(pid_t tid, int fd);

/* Reads an extended attribute of what the link leads to. */
bool rt_remote_attribute(pid_t tid, const char *name, const char *attribute, char *to, size_t size);

/*
 * True if the io_uring `fd` has only requests waiting that use files the program
 * has already opened. False if there are others or it is not known.
 */
bool rt_remote_ring_is_harmless(pid_t tid, int fd);

/* Works until the thread is gone for good, so also after it has ended. */
typedef struct rt_family {
    pid_t process; /* that the thread belongs to */
    pid_t parent;  /* of that process, 0 if it is not known */
    pid_t tracer;  /* of the thread, 0 if there is none */
} rt_family;

/* False if it cannot be found out; errno tells why. */
bool rt_remote_family(pid_t tid, rt_family *family);

#endif
