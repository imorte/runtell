#include "unreported.h"

#include <libproc.h>
#include <stdlib.h>
#include <string.h>
#include <sys/proc.h>
#include <sys/proc_info.h>
#include <sys/sysctl.h>
#include <unistd.h>

#define MAX_GROUP 1024
#define LOOKS 5
#define LOOK_AGAIN_US 1000

bool rt_is_running(pid_t pid) {
    struct proc_bsdshortinfo info;
    int size = (int)sizeof info;
    return proc_pidinfo(pid, PROC_PIDT_SHORTBSDINFO, 0, &info, size) == size &&
           info.pbsi_status != SZOMB;
}

static bool started_since(pid_t pid, struct timeval since) {
    struct proc_bsdinfo info;
    int size = (int)sizeof info;
    if (proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &info, size) != size) return false;
    if (info.pbi_status == SZOMB) return false;
    uint64_t sec = (uint64_t)since.tv_sec, usec = (uint64_t)since.tv_usec;
    return info.pbi_start_tvsec > sec ||
           (info.pbi_start_tvsec == sec && info.pbi_start_tvusec >= usec);
}

/*
 * The arguments and the environment that a program was started with mention the session,
 * because we have put it there. The group can also contain programs of somebody else.
 * Both cannot be read while the process is in the middle of exec, so look again.
 */
static bool is_ours(pid_t pid, const char *session_dir, char *buffer, size_t size) {
    int name[] = {CTL_KERN, KERN_PROCARGS2, pid};
    for (int i = 0; i < LOOKS && rt_is_running(pid); i++) {
        size_t length = size;
        if (i > 0) usleep(LOOK_AGAIN_US);
        if (sysctl(name, 3, buffer, &length, NULL, 0) == 0 &&
            memmem(buffer, length, session_dir, strlen(session_dir))) {
            return true;
        }
    }
    return false;
}

size_t rt_find_processes(const char *session_dir, struct timeval since, pid_t *out, size_t max) {
    pid_t group[MAX_GROUP];
    int count = proc_listpgrppids(getpgrp(), group, sizeof group);
    int argmax = 0;
    size_t found = 0, length = sizeof argmax;
    char *buffer = NULL;
    for (int i = 0; i < count && i < MAX_GROUP && found < max; i++) {
        if (group[i] == getpid() || !started_since(group[i], since)) continue;
        if (!buffer) {
            if (sysctlbyname("kern.argmax", &argmax, &length, NULL, 0) != 0) break;
            if (!(buffer = malloc((size_t)argmax))) break;
        }
        if (is_ours(group[i], session_dir, buffer, (size_t)argmax)) out[found++] = group[i];
    }
    free(buffer);
    return found;
}
