/*
 * Finds processes of this run by looking at the system. When a shell ends right after it
 * has put a program in the background, the program may not have got far enough to report
 * itself, and nobody else knows about it.
 */
#ifndef RUNTELL_MACOS_UNREPORTED_H
#define RUNTELL_MACOS_UNREPORTED_H

#include <stdbool.h>
#include <stddef.h>
#include <sys/time.h>
#include <sys/types.h>

/*
 * Returns how many were found, at most `max`. `since` is when the command started.
 *
 * A program of macOS cannot be recognised, but whatever has started it has reported it
 * before. So look here first and read the events afterwards: what is missing from both
 * does not exist.
 */
size_t rt_find_processes(const char *session_dir, struct timeval since, pid_t *out, size_t max);

/* False also for a process that has ended and is only waited for. */
bool rt_is_running(pid_t pid);

#endif
