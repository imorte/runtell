/* Looking into an observed process. Nothing found there is trusted. */
#ifndef RUNTELL_LINUX_REMOTE_H
#define RUNTELL_LINUX_REMOTE_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/types.h>

#define RT_LINK_SIZE (PATH_MAX + 64)

/* False if any part cannot be read; errno tells why. */
bool rt_remote_read(pid_t tid, uint64_t address, void *to, size_t size);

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

/* Describes the file that the link leads to. */
bool rt_remote_stat(pid_t tid, const char *name, struct stat *st);

/* The same for an open descriptor. */
bool rt_remote_descriptor(pid_t tid, int fd, char *to);
bool rt_remote_is_directory(pid_t tid, int fd);

/*
 * True if the io_uring `fd` has only requests waiting that use files the program
 * has already opened. False if there are others or it is not known.
 */
bool rt_remote_ring_is_harmless(pid_t tid, int fd);

/* Finds the process a thread belongs to and the parent of that process. */
bool rt_remote_family(pid_t tid, pid_t *process, pid_t *parent);

#endif
