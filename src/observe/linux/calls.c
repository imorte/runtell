#include "calls.h"
#include "library/report.h"

#include <linux/sched.h>
#include <linux/seccomp.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>

/* Newer than some system headers. These numbers are the same on every system. */
#ifndef SYS_move_mount
#define SYS_move_mount 429
#endif
#ifndef SYS_openat2
#define SYS_openat2 437
#endif
#ifndef SYS_faccessat2
#define SYS_faccessat2 439
#endif
#ifndef SYS_landlock_restrict_self
#define SYS_landlock_restrict_self 446
#endif
#ifndef SYS_fchmodat2
#define SYS_fchmodat2 452
#endif
#ifndef SYS_setxattrat
#define SYS_setxattrat 463
#define SYS_getxattrat 464
#define SYS_listxattrat 465
#define SYS_removexattrat 466
#endif
#ifndef SYS_file_getattr
#define SYS_file_getattr 468
#define SYS_file_setattr 469
#endif

/* First bit of the x32 variant of x86_64 calls. */
#define X32_BIT 0x40000000u

#define PATH(name, kind, path) {SYS_##name, RT_CALL_##kind, -1, path, -1, -1, -1}
#define AT(name, kind, dir, path) {SYS_##name, RT_CALL_##kind, dir, path, -1, -1, -1}
#define FD(name, kind) {SYS_##name, RT_CALL_##kind, 0, -1, -1, -1, -1}
#define OTHER(name, kind) {SYS_##name, RT_CALL_##kind, -1, -1, -1, -1, -1}

static const rt_call calls[] = {
    {SYS_openat, RT_CALL_OPEN, 0, 1, 2, -1, -1},
    {SYS_openat2, RT_CALL_OPENAT2, 0, 1, 2, -1, -1},
    {SYS_open_by_handle_at, RT_CALL_OPEN_HANDLE, -1, -1, 2, -1, -1},
    {SYS_renameat, RT_CALL_RENAME, 0, 1, -1, 2, 3},
    {SYS_renameat2, RT_CALL_RENAME, 0, 1, 4, 2, 3},
    AT(newfstatat, PROBE, 0, 1),
    AT(statx, PROBE, 0, 1),
    AT(faccessat, PROBE, 0, 1),
    AT(faccessat2, PROBE, 0, 1),
    AT(readlinkat, PROBE, 0, 1),
    AT(name_to_handle_at, PROBE, 0, 1),
    AT(getxattrat, PROBE, 0, 1),
    AT(listxattrat, PROBE, 0, 1),
    AT(file_getattr, PROBE, 0, 1),
    PATH(statfs, PROBE, 0),
    PATH(chdir, CHDIR, 0),
    PATH(getxattr, PROBE, 0),
    PATH(lgetxattr, PROBE, 0),
    PATH(listxattr, PROBE, 0),
    PATH(llistxattr, PROBE, 0),
    PATH(inotify_add_watch, PROBE, 1),
    AT(linkat, CREATE, 2, 3), /* a second name for a file */
    AT(symlinkat, CREATE, 1, 2),
    AT(mknodat, CREATE, 0, 1),
    OTHER(bind, BIND),
    PATH(truncate, CHANGE, 0),
    PATH(setxattr, CHANGE, 0),
    PATH(lsetxattr, CHANGE, 0),
    PATH(removexattr, CHANGE, 0),
    PATH(lremovexattr, CHANGE, 0),
    AT(fchmodat, CHANGE, 0, 1),
    AT(fchmodat2, CHANGE, 0, 1),
    AT(fchownat, CHANGE, 0, 1),
    AT(utimensat, CHANGE, 0, 1),
    AT(setxattrat, CHANGE, 0, 1),
    AT(removexattrat, CHANGE, 0, 1),
    AT(file_setattr, CHANGE, 0, 1),
    FD(fchmod, CHANGE),
    FD(fchown, CHANGE),
    FD(fsetxattr, CHANGE),
    FD(fremovexattr, CHANGE),
    AT(mkdirat, MKDIR, 0, 1),
    AT(unlinkat, DELETE, 0, 1),
    PATH(chroot, CHROOT, 0),
    OTHER(pivot_root, VIEW),
    OTHER(unshare, VIEW),
    OTHER(setns, VIEW),
    OTHER(mount, VIEW),
    OTHER(move_mount, VIEW),
    PATH(execve, EXEC, 0),
    AT(execveat, EXEC, 0, 1),
    OTHER(mmap, MAP),
    OTHER(io_uring_setup, RING),
    OTHER(io_uring_enter, SUBMIT),
    OTHER(ptrace, PTRACE),
    OTHER(seccomp, SECCOMP),
    OTHER(prctl, PRCTL),
    OTHER(landlock_restrict_self, RESTRICT),
    OTHER(clone, CLONE),
    OTHER(connect, CONNECT),
    OTHER(listen, LISTEN),
    OTHER(sendto, SEND),
    OTHER(sendmsg, SEND_MESSAGE),
    OTHER(sendmmsg, SEND_MANY),
    OTHER(getsockopt, ASK_ERROR),
#ifdef __x86_64__
    {SYS_open, RT_CALL_OPEN, -1, 0, 1, -1, -1},
    {SYS_rename, RT_CALL_RENAME, -1, 0, -1, -1, 1},
    PATH(creat, CREAT, 0),
    PATH(link, CREATE, 1),
    PATH(stat, PROBE, 0),
    PATH(lstat, PROBE, 0),
    PATH(access, PROBE, 0),
    PATH(readlink, PROBE, 0),
    PATH(chmod, CHANGE, 0),
    PATH(chown, CHANGE, 0),
    PATH(lchown, CHANGE, 0),
    PATH(utime, CHANGE, 0),
    PATH(utimes, CHANGE, 0),
    AT(futimesat, CHANGE, 0, 1),
    PATH(mknod, CREATE, 0),
    PATH(symlink, CREATE, 1),
    PATH(mkdir, MKDIR, 0),
    PATH(rmdir, DELETE, 0),
    PATH(unlink, DELETE, 0),
#endif
};

#define CALLS (sizeof calls / sizeof *calls)

static const rt_call foreign = {0, RT_CALL_FOREIGN, -1, -1, -1, -1, -1};

const rt_call *rt_call_by_id(unsigned id) {
    if (id < CALLS) return &calls[id];
    return id == CALLS ? &foreign : NULL;
}

/* ---- Filter ---- */

/* Up to seven instructions for each call, and a frame around them. */
static struct sock_filter code[CALLS * 7 + 32];
static unsigned short length;

static void add(unsigned short op, unsigned k, unsigned yes, unsigned no) {
    code[length++] = (struct sock_filter){op, (unsigned char)yes, (unsigned char)no, k};
}

static void load(size_t offset) {
    add(BPF_LD | BPF_W | BPF_ABS, (unsigned)offset, 0, 0);
}

/* The lower half, enough for flags. Both processors are little-endian. */
static void load_argument(unsigned i) {
    load(offsetof(struct seccomp_data, args) + i * 8);
}

static void leave(unsigned action) {
    add(BPF_RET | BPF_K, action, 0, 0);
}

/*
 * Stops at a call only for some values of its arguments. What follows are `n` instructions
 * that end at `stop`, right after them, or skip it.
 */
static void begin(unsigned number, unsigned n) {
    add(BPF_JMP | BPF_JEQ | BPF_K, number, 0, n + 2);
}

static void stop(unsigned id) {
    leave(SECCOMP_RET_TRACE | id);
    leave(SECCOMP_RET_ALLOW);
}

#ifdef __x86_64__
/*
 * A 64-bit program can make calls by the rules of i386 or x32. They work, but they
 * are not followed. Opening a file is enough to find out that it happens.
 */
static void stop_at_foreign_open(unsigned open_number, unsigned openat_number) {
    add(BPF_JMP | BPF_JEQ | BPF_K, open_number, 1, 0);
    add(BPF_JMP | BPF_JEQ | BPF_K, openat_number, 0, 1);
    leave(SECCOMP_RET_TRACE | CALLS);
    leave(SECCOMP_RET_ALLOW);
}
#endif

const struct sock_fprog *rt_call_filter(void) {
    static struct sock_fprog program = {0, code};
    length = 0;
    load(offsetof(struct seccomp_data, arch));
#ifdef __x86_64__
    add(BPF_JMP | BPF_JEQ | BPF_K, RT_NATIVE_ARCH, 5, 0);
    load(offsetof(struct seccomp_data, nr));
    stop_at_foreign_open(5, 295);
    load(offsetof(struct seccomp_data, nr));
    add(BPF_JMP | BPF_JGE | BPF_K, X32_BIT, 0, 4);
    stop_at_foreign_open(X32_BIT | SYS_open, X32_BIT | SYS_openat);
#else
    add(BPF_JMP | BPF_JEQ | BPF_K, RT_NATIVE_ARCH, 1, 0);
    leave(SECCOMP_RET_ALLOW);
    load(offsetof(struct seccomp_data, nr));
#endif
    for (unsigned id = 0; id < CALLS; id++) {
        unsigned number = calls[id].number;
        switch (calls[id].kind) {
        case RT_CALL_MAP:
            begin(number, 4);
            load_argument(2);
            add(BPF_JMP | BPF_JSET | BPF_K, PROT_EXEC, 0, 3);
            load_argument(3);
            add(BPF_JMP | BPF_JSET | BPF_K, MAP_ANONYMOUS, 1, 0);
            stop(id);
            break;
        case RT_CALL_SUBMIT: /* not if it only waits */
            begin(number, 2);
            load_argument(1);
            add(BPF_JMP | BPF_JEQ | BPF_K, 0, 1, 0);
            stop(id);
            break;
        case RT_CALL_CLONE:
            begin(number, 2);
            load_argument(0);
            add(BPF_JMP | BPF_JSET | BPF_K, CLONE_UNTRACED | CLONE_NEWNS, 0, 1);
            stop(id);
            break;
        case RT_CALL_PRCTL:
            begin(number, 3);
            load_argument(0);
            add(BPF_JMP | BPF_JEQ | BPF_K, RT_REPORT, 1, 0);
            add(BPF_JMP | BPF_JEQ | BPF_K, PR_SET_SECCOMP, 0, 1);
            stop(id);
            break;
        case RT_CALL_SEND: /* the address is not NULL */
            begin(number, 4);
            load_argument(4);
            add(BPF_JMP | BPF_JEQ | BPF_K, 0, 0, 2);
            load(offsetof(struct seccomp_data, args) + 4 * 8 + 4);
            add(BPF_JMP | BPF_JEQ | BPF_K, 0, 1, 0);
            stop(id);
            break;
        case RT_CALL_ASK_ERROR:
            begin(number, 4);
            load_argument(1);
            add(BPF_JMP | BPF_JEQ | BPF_K, SOL_SOCKET, 0, 3);
            load_argument(2);
            add(BPF_JMP | BPF_JEQ | BPF_K, SO_ERROR, 0, 1);
            stop(id);
            break;
        default:
            add(BPF_JMP | BPF_JEQ | BPF_K, number, 0, 1);
            leave(SECCOMP_RET_TRACE | id);
            break;
        }
    }
    leave(SECCOMP_RET_ALLOW);
    program.len = length;
    return &program;
}
