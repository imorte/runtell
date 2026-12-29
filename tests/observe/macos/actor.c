/*
 * Does known things in the current directory. Prints what every call returned, so
 * that a run under Runtell can be compared with one without.
 */
#include <Availability.h>
#include <arpa/inet.h>
#include <copyfile.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <pthread.h>
#include <removefile.h>
#include <signal.h>
#include <spawn.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/acl.h>
#include <sys/attr.h>
#include <sys/clonefile.h>
#include <sys/mount.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>

#pragma clang diagnostic ignored "-Wdeprecated-declarations"

/* Like sandbox_init, whose ready-made profiles are gone from recent systems. */
int sandbox_init_with_parameters(const char *profile, uint64_t flags,
                                 const char *const parameters[], char **error);

extern char **environ;
static const char *self; /* absolute path of this program */

/* Prints success or errno, and leaves errno as it found it. */
#define TRY(call)                                                      \
    do {                                                               \
        errno = 0;                                                     \
        long result = (long)(call);                                    \
        printf("%s: %s %d\n", #call, result == -1 ? "-1" : "ok", errno); \
    } while (0)

static void close_ok(int fd) {
    if (fd >= 0) close(fd);
}

static int touch(const char *path) {
    int fd = open(path, O_WRONLY | O_CREAT, 0644);
    if (fd < 0) return 1;
    close(fd);
    return 0;
}

static void wait_for(pid_t pid) {
    int status = 0;
    if (waitpid(pid, &status, 0) != pid) printf("waitpid failed\n");
    else if (WIFSIGNALED(status)) printf("signal %d\n", WTERMSIG(status));
    else printf("code %d\n", WEXITSTATUS(status));
}

static void spawn(const char *path, char **argv, char **env,
                  const posix_spawn_file_actions_t *actions) {
    pid_t pid;
    int rc = posix_spawn(&pid, path, actions, NULL, argv, env);
    printf("posix_spawn %d\n", rc);
    if (rc == 0) wait_for(pid);
}

/* ---- Files ---- */

static int do_open(void) {
    struct stat st;
    umask(0);
    close_ok(open("input.txt", O_RDONLY));
    TRY(open("missing.txt", O_RDONLY));
    TRY(open("input.txt/below", O_RDONLY));
    int fd = open("new.txt", O_WRONLY | O_CREAT | O_EXCL, 0640);
    if (fstat(fd, &st) == 0) printf("mode %o\n", st.st_mode & 07777);
    close_ok(fd);
    TRY(open("new.txt", O_WRONLY | O_CREAT | O_EXCL, 0640));
    close_ok(open("new.txt", O_RDWR));
    chmod("new.txt", 0);
    TRY(open("new.txt", O_RDONLY));
    TRY(open(NULL, O_RDONLY));
    int dir = open("dir", O_RDONLY | O_DIRECTORY);
    close_ok(openat(dir, "inner.txt", O_RDONLY));
    close_ok(openat(dir, "made.txt", O_WRONLY | O_CREAT, 0600));
    if (fstatat(dir, "made.txt", &st, 0) == 0) printf("mode %o\n", st.st_mode & 07777);
    TRY(openat(-7, "inner.txt", O_RDONLY));
    close_ok(dir);
    FILE *f = fopen("input.txt", "r");
    f = freopen("new2.txt", "w", f);
    fclose(f);
    f = fopen("new2.txt", "a+");
    fclose(f);
    printf("fopen %d\n", fopen("nodir/x", "r") != NULL);
    truncate("new2.txt", 10);
    chdir("dir");
    close_ok(open("inner.txt", O_RDONLY));
    close_ok(open("../input.txt", O_RDONLY));
    close_ok(open("./inner.txt", O_RDONLY));
    char *cwd = getcwd(NULL, 0); /* no event */
    free(cwd);
    return 0;
}

static int do_probe(void) {
    struct stat st;
    char target[100];
    TRY(stat("input.txt", &st));
    TRY(stat("missing.txt", &st));
    symlink("input.txt", "link");
    TRY(lstat("link", &st));
    TRY(access("input.txt", R_OK));
    TRY(access("input.txt", X_OK));
    int dir = open("dir", O_RDONLY);
    TRY(fstatat(dir, "inner.txt", &st, 0));
    TRY(faccessat(dir, "nothing", F_OK, 0));
    TRY(readlink("link", target, sizeof target) == 9 ? 0 : -1);
    free(realpath("link", NULL));
    TRY(stat("", &st));
    TRY(stat(NULL, &st));
    return 0;
}

static int do_list(void) {
    struct dirent **entries;
    DIR *d = opendir("dir");
    int n = 0;
    while (readdir(d)) n++;
    closedir(d);
    printf("opendir %d\n", n);
    printf("missing %d\n", opendir("nodir") != NULL);
    printf("scandir %d\n", scandir("dir", &entries, NULL, alphasort));
    int fd = open("dir", O_RDONLY);
    d = fdopendir(fd);
    n = 0;
    while (readdir(d)) n++;
    closedir(d);
    printf("fdopendir %d\n", n);
    return 0;
}

static int do_change(void) {
    TRY(mkdir("a", 0755));
    TRY(mkdir("a", 0755));
    TRY(mkdir("no/dir", 0755));
    int dir = open("a", O_RDONLY);
    TRY(mkdirat(dir, "b", 0755));
    touch("x");
    touch("y");
    TRY(rename("x", "a/x"));
    TRY(rename("missing", "z"));
    TRY(renameat(dir, "x", AT_FDCWD, "x2"));
    TRY(renamex_np("x2", "y", RENAME_SWAP));
    TRY(link("y", "hard"));
    TRY(symlink("y", "soft"));
    TRY(unlink("hard"));
    TRY(unlink("missing"));
    TRY(unlink("a"));
    TRY(remove("soft"));
    TRY(unlinkat(dir, "b", AT_REMOVEDIR));
    TRY(rmdir("a"));
    TRY(mkdir("c", 0755));
    TRY(remove("c"));
    return 0;
}

static int do_copy(void) {
    TRY(clonefile("input.txt", "clone.txt", 0));
    TRY(clonefile("missing.txt", "clone2.txt", 0));
    TRY(clonefile("input.txt", "nodir/clone3.txt", 0));
    TRY(copyfile("input.txt", "copy.txt", NULL, COPYFILE_DATA));
    TRY(copyfile("input.txt", "copy2.txt", NULL, COPYFILE_CLONE));
    TRY(copyfile("input.txt", "copy.txt", NULL, COPYFILE_DATA));
    return 0;
}

/* The old names exist, the new ones do not. */
static int do_existed(void) {
    touch("old");
    int dir = open("dir", O_RDONLY);
    close_ok(open("input.txt", O_WRONLY));
    close_ok(open("input.txt", O_WRONLY | O_CREAT | O_TRUNC, 0600));
    close_ok(open("new", O_WRONLY | O_CREAT, 0600));
    close_ok(open("excl", O_WRONLY | O_CREAT | O_EXCL, 0600));
    TRY(open("old", O_WRONLY | O_CREAT | O_EXCL, 0600));
    close_ok(openat(dir, "inner.txt", O_WRONLY | O_CREAT, 0600));
    close_ok(openat(dir, "made", O_WRONLY | O_CREAT, 0600));
    close_ok(creat("old", 0600));
    close_ok(creat("creat", 0600));

    /* A link is something, but opening it makes the file that it leads to. */
    TRY(symlink("target", "link"));
    close_ok(open("link", O_WRONLY | O_CREAT, 0600));
    close_ok(open("link", O_WRONLY | O_CREAT, 0600));
    TRY(open("link", O_WRONLY | O_CREAT | O_NOFOLLOW, 0600));

    TRY(link("old", "hard"));
    TRY(mkfifo("fifo", 0600));
    TRY(clonefile("old", "clone", 0));
    TRY(chmod("old", 0644));
    TRY(truncate("old", 3));

    TRY(rename("excl", "moved"));
    TRY(rename("new", "moved"));
    TRY(symlink("nowhere", "dangling"));
    TRY(rename("moved", "dangling"));
    TRY(renameat(AT_FDCWD, "dangling", dir, "moved"));
    TRY(renamex_np("old", "clone", RENAME_SWAP));
    TRY(renamex_np("old", "old2", RENAME_EXCL));
    TRY(renamex_np("old2", "clone", RENAME_EXCL));

    close_ok(syscall(SYS_open, "old2", O_WRONLY | O_CREAT, 0600));
    close_ok(syscall(SYS_open, "old3", O_WRONLY | O_CREAT, 0600));
    TRY(syscall(SYS_rename, "old3", "old2"));
    TRY(syscall(SYS_mkfifo, "fifo2", 0600));
    TRY(syscall(SYS_chmod, "fifo2", 0644));
    return 0;
}

/* A file for every function that is easily forgotten. The names tell which one. */
static const char *made(const char *name) {
    touch(name);
    return name;
}

static int do_every_call(void) {
    char buffer[1000];
    struct stat st;
    struct statfs fs;
    struct statvfs vfs;
    const struct timeval times[2] = {{1, 0}, {1, 0}};
    const struct timespec exact[2] = {{1, 0}, {1, 0}};
    struct attrlist list = {ATTR_BIT_MAP_COUNT, 0, ATTR_CMN_FNDRINFO, 0, 0, 0, 0};
    char info[32] = {0};
    filesec_t security = filesec_init();
    mkdir("all", 0755);
    close_ok(creat("all/creat", 0640));
    TRY(chmod(made("all/chmod"), 0600));
    TRY(lchmod(made("all/lchmod"), 0600));
    TRY(fchmodat(AT_FDCWD, made("all/fchmodat"), 0600, 0));
    TRY(chown(made("all/chown"), (uid_t)-1, (gid_t)-1));
    TRY(lchown(made("all/lchown"), (uid_t)-1, (gid_t)-1));
    TRY(fchownat(AT_FDCWD, made("all/fchownat"), (uid_t)-1, (gid_t)-1, 0));
    TRY(chflags(made("all/chflags"), 0));
    TRY(lchflags(made("all/lchflags"), 0));
    TRY(utimes(made("all/utimes"), times));
    TRY(lutimes(made("all/lutimes"), times));
    TRY(utimensat(AT_FDCWD, made("all/utimensat"), exact, 0));
    TRY(utime(made("all/utime"), NULL));
    TRY(setxattr(made("all/setxattr"), "a", "b", 1, 0, 0));
    TRY(getxattr("all/setxattr", "a", buffer, 1, 0, 0));
    TRY(listxattr("all/setxattr", buffer, sizeof buffer, 0));
    TRY(removexattr("all/setxattr", "a", 0));
    TRY(setattrlist(made("all/setattrlist"), &list, info, sizeof info, 0));
    TRY(getattrlist("all/setattrlist", &list, buffer, sizeof buffer, 0));
    TRY(statfs(made("all/statfs"), &fs));
    TRY(statvfs(made("all/statvfs"), &vfs));
    TRY(pathconf(made("all/pathconf"), _PC_NAME_MAX) > 0);
    TRY(statx_np(made("all/statx"), &st, security));
    TRY(mkfifo("all/mkfifo", 0600));
    TRY(mknod("all/mknod", S_IFIFO | 0600, 0));
    TRY(mkdirx_np("all/mkdirx", security));
    TRY(mkpath_np("all/mkpath", 0755));
    close_ok(open_dprotected_np("all/protected", O_WRONLY | O_CREAT, 1, 0, 0600));
    TRY(chdir("all/missing"));
    return 0;
}

static int do_load(const char *plugin) {
    void *p = dlopen(plugin, RTLD_NOW);
    int (*find_itself)(void) = p ? (int (*)(void))dlsym(p, "plugin_find_itself") : NULL;
    printf("dlopen %d, finds itself %d\n", p != NULL, find_itself && find_itself());
    return 0;
}

static void try_to_load(const char *path) {
    errno = 0;
    printf("%d %d ", dlopen(path, RTLD_NOW) != NULL, errno);
    printf("%s\n", dlerror());
}

static int do_load_missing(void) {
    try_to_load("nodir/x.so");
    try_to_load("input.txt");
    printf("%d\n", dlopen("dir/x.so", RTLD_NOW | RTLD_NOLOAD) != NULL); /* only a question */
    try_to_load("@rpath/x.so");
    printf("%d\n", dlopen(NULL, RTLD_NOW) != NULL);
    return 0;
}

/* What can be changed although the file is only open for reading. */
static int read_only(const char *name) {
    touch(name);
    return open(name, O_RDONLY);
}

static int do_descriptors(void) {
    const struct timeval times[2] = {{1, 0}, {1, 0}};
    const struct timespec exact[2] = {{1, 0}, {1, 0}};
    struct attrlist list = {ATTR_BIT_MAP_COUNT, 0, ATTR_CMN_FNDRINFO, 0, 0, 0, 0};
    char info[32] = {0};
    int pipes[2];
    acl_t acl = acl_init(1);
    filesec_t security = filesec_init();
    mode_t mode = 0600;
    filesec_set_property(security, FILESEC_MODE, &mode);
    mkdir("fd", 0755);
    TRY(fchmod(read_only("fd/fchmod"), 0600));
    TRY(fchmodx_np(read_only("fd/fchmodx"), security));
    TRY(fchown(read_only("fd/fchown"), (uid_t)-1, (gid_t)-1));
    TRY(fchflags(read_only("fd/fchflags"), 0));
    TRY(futimes(read_only("fd/futimes"), times));
    TRY(futimens(read_only("fd/futimens"), exact));
    TRY(fsetattrlist(read_only("fd/fsetattrlist"), &list, info, sizeof info, 0));
    TRY(acl_set_fd(read_only("fd/acl"), acl));
    int fd = read_only("fd/xattr");
    TRY(fsetxattr(fd, "a", "b", 1, 0, 0));
    TRY(fremovexattr(fd, "a", 0));
    TRY(fremovexattr(fd, "a", 0));
    /* Opening it said that it may change. */
    fd = open("fd/written", O_RDWR | O_CREAT, 0600);
    TRY(fchmod(fd, 0644));
    TRY(fchmod(-1, 0644));
    pipe(pipes);
    TRY(fchmod(pipes[0], 0600));
    return 0;
}

static int do_bind(void) {
    struct sockaddr_un name = {.sun_family = AF_UNIX, .sun_path = "socket"};
    struct sockaddr_in port = {.sin_family = AF_INET, .sin_addr = {htonl(INADDR_LOOPBACK)}};
    const struct sockaddr *address = (const struct sockaddr *)&name;
    /* The system does not need a zero at the end. */
    socklen_t length = offsetof(struct sockaddr_un, sun_path) + 6;
    memset(name.sun_path + 6, 'x', sizeof name.sun_path - 6);
    TRY(bind(socket(AF_UNIX, SOCK_STREAM, 0), address, length));
    TRY(bind(socket(AF_UNIX, SOCK_STREAM, 0), address, length));
    TRY(syscall(SYS_bind, socket(AF_UNIX, SOCK_DGRAM, 0), address, length - 1));
    TRY(bind(socket(AF_INET, SOCK_STREAM, 0), (const struct sockaddr *)&port, sizeof port));
    TRY(bind(-1, address, length));
    TRY(bind(socket(AF_UNIX, SOCK_STREAM, 0), NULL, length));
    return 0;
}

/* The system opens these files for the new program. */
static int do_spawn_open(void) {
    char *plain[] = {"actor", "touch", "one", NULL}, *inner[] = {"./inner.sh", "x", NULL};
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 0, "input.txt", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&actions, 1, "out", O_WRONLY | O_CREAT | O_TRUNC, 0600);
    posix_spawn_file_actions_addchdir_np(&actions, "dir");
    posix_spawn_file_actions_addopen(&actions, 2, "both", O_RDWR | O_CREAT | O_EXCL, 0600);
    spawn("./inner.sh", inner, environ, &actions);
    unlink("dir/both");
    spawn("./inner.sh", inner, environ, &actions); /* now there is something to replace */
    spawn("./inner.sh", inner, environ, &actions); /* and now O_EXCL fails */
    unlink("dir/both");
    spawn("./nosuch", inner, environ, &actions); /* they are opened all the same */
    posix_spawn_file_actions_destroy(&actions);

    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 0, "nodir/x", O_RDONLY, 0);
    spawn(self, plain, environ, &actions);
    posix_spawn_file_actions_destroy(&actions);
    spawn(self, plain, environ, NULL);
    return 0;
}

/* The compiler warns about syscall because Apple does not promise that it stays. */
static int do_syscall(void) {
    char buffer[4096];
    struct stat st;
    off_t position = 0;
    long base = 0;
    TRY(syscall(SYS_mkdir, "a", 0755));
    int fd = syscall(SYS_open, "a/x", O_WRONLY | O_CREAT, 0640);
    if (fstat(fd, &st) == 0) printf("mode %o\n", st.st_mode & 07777);
    close_ok(fd);
    int dir = open("a", O_RDONLY);
    TRY(syscall(SYS_openat, dir, "y", O_RDONLY));
    TRY(syscall(SYS_renameat, dir, "x", dir, "z"));
    TRY(syscall(SYS_rename, "a/z", "x"));
    touch("y");
    TRY(syscall(SYS_renameatx_np, AT_FDCWD, "x", AT_FDCWD, "y", RENAME_SWAP));
    TRY(syscall(SYS_stat64, "x", &st));
    TRY(syscall(SYS_unlink, "x"));
    dir = open("dir", O_RDONLY);
    TRY(syscall(SYS_getdirentries64, dir, buffer, sizeof buffer, &base) > 0 ? 0 : -1);
    TRY(syscall(SYS_getpid) == getpid() ? 0 : -1);
    /* The offset is the fourth argument and takes a whole register. */
    fd = open("/dev/null", O_RDONLY);
    TRY(syscall(SYS_pread, fd, buffer, (size_t)1, position));
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        char *plain[] = {"actor", "touch", "one", NULL};
        syscall(SYS_execve, self, plain, environ);
        _exit(1);
    }
    int status = -1;
    TRY(syscall(SYS_wait4, pid, &status, 0, NULL) == pid ? 0 : -1);
    printf("status %d\n", status);
    TRY(syscall(SYS_clonefileat, AT_FDCWD, "input.txt", AT_FDCWD, "clone.txt", 0));
    fflush(stdout);
    syscall(SYS_exit, 9);
    return 0;
}

/* Deeper than PATH_MAX. Goes back up, because tools cannot delete that easily. */
static int do_deep(void) {
    char name[101];
    memset(name, 'd', 100);
    name[100] = '\0';
    for (int i = 0; i < 13; i++) {
        TRY(mkdir(name, 0755));
        TRY(chdir(name));
    }
    printf("touch %d\n", touch("file"));
    TRY(rename("file", "file2"));
    TRY(unlink("file2"));
    for (int i = 0; i < 13; i++) {
        TRY(chdir(".."));
        TRY(rmdir(name));
    }
    return 0;
}

/* ---- Programs ---- */

static int do_spawn(void) {
    char *plain[] = {"actor", "touch", "one", NULL};
    char *code[] = {"actor", "exit", "300", NULL};
    char *killed[] = {"actor", "die", NULL};
    char *names[] = {"actor", "names", NULL};
    char *script[] = {"./inner.sh", "arg", NULL};
    char *own_env[] = {"ONLY=1", NULL};
    posix_spawn_file_actions_t actions;
    pid_t pid;

    spawn(self, plain, environ, NULL);
    spawn(self, code, environ, NULL);
    spawn(self, killed, environ, NULL);
    fflush(stdout);
    spawn(self, names, own_env, NULL);
    spawn("nosuch", plain, environ, NULL);
    spawn("input.txt", plain, environ, NULL);
    printf("posix_spawnp %d\n", posix_spawnp(&pid, "no-such-program", NULL, NULL, plain, environ));

    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addchdir_np(&actions, "dir");
    fflush(stdout);
    spawn("./inner.sh", script, environ, &actions);
    posix_spawn_file_actions_destroy(&actions);

    int status;
    if (posix_spawn(&pid, self, NULL, NULL, plain, environ) == 0) wait(NULL);
    if (posix_spawn(&pid, self, NULL, NULL, plain, environ) == 0) wait3(&status, 0, NULL);
    if (posix_spawn(&pid, self, NULL, NULL, plain, environ) == 0) wait4(pid, &status, 0, NULL);
    siginfo_t info;
    if (posix_spawn(&pid, self, NULL, NULL, plain, environ) == 0) {
        waitid(P_PID, (id_t)pid, &info, WEXITED);
        printf("waitid %d\n", info.si_status);
    }
    return 0;
}

/* Functions that older systems do not have. Says which ones it has called. */
static int do_newer_calls(void) {
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
    if (__builtin_available(macOS 26.0, *)) {
        char *script[] = {"./inner.sh", "arg", NULL};
        posix_spawn_file_actions_t actions;
        printf("addchdir\n");
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_addchdir(&actions, "dir");
        fflush(stdout);
        spawn("./inner.sh", script, environ, &actions);
        posix_spawn_file_actions_destroy(&actions);
    }
#endif
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 270000
    if (__builtin_available(macOS 27.0, *)) {
        printf("fchflagsat\n");
        TRY(fchflagsat(AT_FDCWD, "input.txt", 0, 0));
    }
#endif
    return 0;
}

/* A program that ends before anything in it has run, our library included. */
static int do_never_ran(void) {
    char *plain[] = {"actor", "touch", "one", NULL};
    posix_spawnattr_t attributes;
    pid_t pid;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_START_SUSPENDED);
    if (posix_spawn(&pid, self, NULL, &attributes, plain, environ) != 0) return 1;
    kill(pid, SIGKILL);
    wait_for(pid);
    return 0;
}

/* Asks for the part of a universal program that is for Intel processors. */
static int do_spawn_intel(char *program) {
    char *plain[] = {program, "touch", "one", NULL};
    cpu_type_t type = CPU_TYPE_X86_64;
    posix_spawnattr_t attributes;
    size_t set;
    pid_t pid;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setbinpref_np(&attributes, 1, &type, &set);
    if (posix_spawn(&pid, program, NULL, &attributes, plain, environ) != 0) return 1;
    wait_for(pid);
    return 0;
}

static int do_exec(void) {
    char *plain[] = {"actor", "touch", "one", NULL};
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) _exit(execv(self, plain));
    wait_for(pid);
    if ((pid = fork()) == 0) _exit(execl(self, "actor", "touch", "two", (char *)NULL));
    wait_for(pid);
    if ((pid = fork()) == 0) {
        touch("before");
        char *env[] = {"ONLY=1", NULL};
        _exit(execle(self, "actor", "touch", "three", (char *)NULL, env));
    }
    wait_for(pid);
    if ((pid = fork()) == 0) {
        /* All of these fail: no program has started. */
        TRY(execv("nosuch", plain));
        TRY(execv("input.txt", plain));
        TRY(execv("noshebang", plain));
        TRY(execvp("no-such-program", plain));
        fflush(stdout);
        _exit(9);
    }
    wait_for(pid);
    if ((pid = vfork()) == 0) {
        execv(self, plain);
        _exit(1);
    }
    wait_for(pid);
    if ((pid = fork()) == 0) {
        posix_spawnattr_t attributes;
        posix_spawnattr_init(&attributes);
        posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETEXEC);
        _exit(posix_spawn(NULL, self, NULL, &attributes, plain, environ));
    }
    wait_for(pid);
    return 0;
}

static int do_fork(void) {
    pid_t pid;
    fflush(stdout);
    if ((pid = fork()) == 0) {
        touch("child");
        exit(4);
    }
    wait_for(pid);
    fflush(stdout);
    if ((pid = vfork()) == 0) _exit(5);
    wait_for(pid);
    touch("parent");
    return 6;
}

static int do_shell(void) {
    char command[2000];
    snprintf(command, sizeof command, "'%s' touch one; exit 3", self);
    fflush(stdout);
    int status = system(command);
    printf("system %d\n", WEXITSTATUS(status));
    snprintf(command, sizeof command, "'%s' touch two", self);
    FILE *f = popen(command, "r");
    status = pclose(f);
    printf("popen %d\n", WEXITSTATUS(status));
    return 0;
}

/* Runs every text with the shell. */
static int do_each_text(char **argv) {
    char *shell = *argv++;
    for (; *argv; argv++) {
        char *command[] = {shell, "-c", *argv, "name", "arg", NULL};
        printf("--- %s\n", *argv);
        fprintf(stderr, "--- %s\n", *argv);
        fflush(stdout);
        spawn(shell, command, environ, NULL);
    }
    return 0;
}

/* Makes a script of every text and runs it. */
static int do_each_script(char **argv) {
    char *command[] = {"./tool", "a b", "c", NULL};
    char *with_shell[] = {"sh", "./tool", "a b", "c", NULL};
    for (; *argv; argv++) {
        printf("--- %s\n", *argv);
        fprintf(stderr, "--- %s\n", *argv);
        fflush(stdout);
        FILE *f = fopen("tool", "w");
        if (!f || fputs(*argv, f) < 0 || fclose(f) != 0) return 1;
        chmod("tool", 0755);
        if (**argv == '#') spawn("./tool", command, environ, NULL);
        else spawn("/bin/sh", with_shell, environ, NULL);
    }
    return 0;
}

/* Stops a shell like kill() in Node does, and looks whether its command is gone as well. */
static int do_stop_shell(char *text) {
    char *command[] = {"sh", "-c", text, NULL};
    pid_t pid, inner = 0;
    unlink("ready");
    if (posix_spawn(&pid, "/bin/sh", NULL, NULL, command, environ) != 0) return 1;
    for (int i = 0; i < 5000 && !inner; i++) {
        FILE *f = fopen("ready", "r");
        if (f) {
            if (fscanf(f, "%d", &inner) != 1) inner = 0;
            fclose(f);
        }
        usleep(1000);
    }
    kill(pid, SIGTERM);
    wait_for(pid);
    usleep(20000);
    printf("same process %d, still there %d\n", inner == pid, kill(inner, 0) == 0);
    if (inner != pid) kill(inner, SIGKILL);
    return 0;
}

/* ---- Trouble ---- */

static int do_wreck(const char *session) {
    touch("before");
    TRY(removefile(session, NULL, REMOVEFILE_RECURSIVE));
    TRY(access(session, F_OK));
    touch("after");
    return 7;
}

/* Children can no longer write to the session, so they must be left alone. */
static int do_sandbox(void) {
    char *error = NULL;
    char *plain[] = {"actor", "exit", "5", NULL};
    const char *profile = "(version 1)(allow default)(deny file-write*)";
    printf("sandbox %d\n", sandbox_init_with_parameters(profile, 0, NULL, &error));
    spawn(self, plain, environ, NULL);
    return 0;
}

/* If our library kept a descriptor open, its data would end up in this file. */
static int do_close_all(void) {
    char text[100] = "";
    for (int fd = 0; fd < 256; fd++) close(fd);
    for (int i = 0; i < 100; i++) touch("noise");
    int fd = open("output", O_RDWR | O_CREAT, 0644);
    if (fd != 0 || write(fd, "hello", 5) != 5) return 1;
    for (int i = 0; i < 100; i++) touch("noise");
    if (pread(fd, text, sizeof text, 0) != 5 || strcmp(text, "hello") != 0) return 2;
    return 0;
}

static pid_t read_ready(void) {
    int pid = 0;
    for (int i = 0; i < 5000 && !pid; i++) {
        FILE *f = fopen("ready", "r");
        if (f && fscanf(f, "%d", &pid) != 1) pid = 0;
        if (f) fclose(f);
        usleep(1000);
    }
    return pid;
}

/* Starts a program that waits, and ends or stays. */
static int do_start(bool stay) {
    char *child[] = {"actor", "wait-for-signal", NULL};
    pid_t pid;
    if (posix_spawn(&pid, self, NULL, NULL, child, environ) != 0) return 1;
    if (stay) sleep(5);
    return 0;
}

/* A parent that ends has asked Runtell to watch its child. This is gone when Runtell does. */
static void wait_until_watched(pid_t pid) {
    char request[100];
    snprintf(request, sizeof request, "../session/requests/%d", (int)pid);
    for (int i = 0; i < 5000 && access(request, F_OK) == 0; i++) usleep(1000);
}

/*
 * Kills a program that nobody waits for: a child, a grandchild whose parent has ended, or
 * both of them.
 */
static int do_kill_unnoticed(const char *whom) {
    char *leave[] = {"actor", "start-and-leave", NULL};
    char *stay[] = {"actor", "start-and-stay", NULL};
    pid_t parent = 0, pid;
    if (strcmp(whom, "child") == 0) do_start(false);
    if (strcmp(whom, "grandchild") == 0) spawn(self, leave, environ, NULL);
    if (strcmp(whom, "both") == 0) posix_spawn(&parent, self, NULL, NULL, stay, environ);
    if ((pid = read_ready()) == 0) return 1;
    wait_until_watched(pid);
    if (parent) kill(parent, SIGSTOP);
    kill(pid, SIGKILL);
    if (parent) kill(parent, SIGKILL);
    if (parent) wait_for(parent);
    usleep(50000);
    return 0;
}

/* Waits in the middle of the call: there is nobody who reads. */
static void *make_forever(void *name) {
    open(name, O_WRONLY | O_CREAT, 0600);
    return NULL;
}

/* Ends, one way or the other, while threads are busy with calls that can make files. */
static int do_end_busy(const char *how) {
    pthread_t threads[2];
    mkfifo("fifo", 0600);
    for (int i = 0; i < 2; i++) pthread_create(&threads[i], NULL, make_forever, "fifo");
    usleep(50000);
    touch("other"); /* a call that is over does not count */
    if (strcmp(how, "kill") == 0) kill(getpid(), SIGKILL);
    return 0;
}

#define THREADS 8
#define STATS 4000

static void *stat_a_lot(void *context) {
    struct stat st;
    char name[60];
    for (int i = 0; i < STATS; i++) {
        snprintf(name, sizeof name, "thread-%d", (int)(intptr_t)context);
        errno = 77;
        if (stat(name, &st) != -1 || errno != ENOENT) abort();
    }
    return NULL;
}

static int do_threads(void) {
    pthread_t threads[THREADS];
    for (int i = 0; i < THREADS; i++) {
        pthread_create(&threads[i], NULL, stat_a_lot, (void *)(intptr_t)i);
    }
    /* A child of a program with threads, while they all use the library. */
    for (int i = 0; i < 5; i++) {
        pid_t pid = fork();
        if (pid == 0) _exit(touch("forked"));
        wait_for(pid);
    }
    for (int i = 0; i < THREADS; i++) pthread_join(threads[i], NULL);
    return 0;
}

/*
 * As small as they can be, and partly used. Printing needs more than is left, so that comes
 * later.
 */
static int small_results[16];

static void *use_small_stack(void *context) {
    char *shell[] = {"sh", "-c", "exit 3", NULL}, *script[] = {"./inner.sh", "x", NULL};
    char used[3000];
    struct stat st;
    int *r = small_results, status = 0;
    pid_t pid;
    memset(used, 1, sizeof used);
    *r++ = mkdir("a", 0755);
    int dir = open("a", O_RDONLY);
    int fd = openat(dir, "b", O_WRONLY | O_CREAT, 0644);
    *r++ = fd >= 0;
    close_ok(fd);
    *r++ = renameat(dir, "b", dir, "c");
    *r++ = fstatat(dir, "c", &st, 0);
    *r++ = stat("missing", &st);
    *r++ = syscall(SYS_unlink, "a/c");
    *r++ = posix_spawn(&pid, "nosuch", NULL, NULL, shell, environ);
    *r++ = posix_spawn(&pid, "/bin/sh", NULL, NULL, shell, environ);
    waitpid(pid, &status, 0);
    *r++ = WEXITSTATUS(status);
    if ((pid = fork()) == 0) {
        chdir("dir");
        execve("nosuch", script, environ);
        execve("./inner.sh", script, environ);
        _exit(1);
    }
    waitpid(pid, &status, 0);
    *r++ = WEXITSTATUS(status);
    *(int *)context = used[(size_t)pid % sizeof used];
    return NULL;
}

static int do_small_stack(void) {
    pthread_attr_t attributes;
    pthread_t thread;
    int result = 0;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, PTHREAD_STACK_MIN);
    if (pthread_create(&thread, &attributes, use_small_stack, &result) != 0) return 1;
    pthread_join(thread, NULL);
    printf("%d:", result);
    for (int i = 0; i < 16; i++) printf(" %d", small_results[i]);
    printf("\n");
    return 0;
}

/* Uses up all descriptors, then does more than fits into one segment. */
static int do_no_descriptors(void) {
    struct rlimit limit = {64, 64};
    setrlimit(RLIMIT_NOFILE, &limit);
    while (open("input.txt", O_RDONLY) >= 0) continue;
    stat_a_lot(NULL);
    stat_a_lot(NULL);
    stat_a_lot(NULL);
    return 0;
}

/* The test removes the session while this waits for the file "go". */
static int do_outlive(void) {
    struct stat st;
    touch("ready");
    while (stat("go", &st) != 0) usleep(1000);
    for (int i = 0; i < 4; i++) stat_a_lot(NULL);
    char *plain[] = {"actor", "names", NULL};
    spawn(self, plain, environ, NULL);
    printf("outlived\n");
    return 0;
}

/* Starts a shell whenever it is told to. That must not take longer than usual. */
static int do_leftover(void) {
    touch("ready");
    for (int i = 1; i <= 2; i++) {
        char name[20];
        struct stat st;
        snprintf(name, sizeof name, "go-%d", i);
        for (int k = 0; k < 10000 && stat(name, &st) != 0; k++) usleep(1000);
        uint64_t before = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        int status = system("exit 5");
        uint64_t took = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - before;
        FILE *f = fopen("done.new", "w");
        if (!f) return 1;
        fprintf(f, "code %d, soon %d\n", WEXITSTATUS(status), took < 2000000000);
        fclose(f);
        snprintf(name, sizeof name, "done-%d", i);
        rename("done.new", name);
    }
    return 0;
}

static int do_background(void) {
    if (fork() == 0) {
        close(1);
        close(2);
        sleep(1);
        _exit(0);
    }
    return 0;
}

static void write_ready(void) {
    FILE *f = fopen("ready.new", "w");
    fprintf(f, "%d\n", getpid());
    fclose(f);
    rename("ready.new", "ready");
}

static int do_wait_for_signal(void) {
    write_ready();
    for (int i = 0; i < 1000; i++) usleep(10000);
    return 0;
}

static volatile sig_atomic_t arrived;

static void on_signal(int number) {
    (void)number;
    arrived++;
}

/* A second signal would follow the first one at once. */
static int do_count_signal(int number) {
    signal(number, on_signal);
    touch("ready");
    for (int i = 0; i < 1000 && !arrived; i++) usleep(5000);
    for (int i = 0; i < 20; i++) usleep(5000);
    return arrived;
}

static int print_names(void) {
    /* Go finds the path of the program behind the environment. */
    char **behind = environ;
    while (*behind) behind++;
    if (strncmp(behind[1] ? behind[1] : "", "executable_path=", 16) != 0) printf("moved ");
    printf("names:");
    for (char **e = environ; *e; e++) printf(" %.*s", (int)strcspn(*e, "="), *e);
    printf("\n");
    return 0;
}

int main(int argc, char **argv) {
    const char *what = argc > 1 ? argv[1] : "";
    char path[PATH_MAX];
    uint32_t size = sizeof path;
    _NSGetExecutablePath(path, &size);
    self = path;
    if (strcmp(what, "touch") == 0) return argc > 2 ? touch(argv[2]) : 1;
    if (strcmp(what, "exit") == 0) return argc > 2 ? atoi(argv[2]) : 1;
    if (strcmp(what, "die") == 0) return kill(getpid(), SIGKILL);
    if (strcmp(what, "names") == 0) return print_names();
    if (strcmp(what, "open") == 0) return do_open();
    if (strcmp(what, "probe") == 0) return do_probe();
    if (strcmp(what, "list") == 0) return do_list();
    if (strcmp(what, "change") == 0) return do_change();
    if (strcmp(what, "copy") == 0) return do_copy();
    if (strcmp(what, "existed") == 0) return do_existed();
    if (strcmp(what, "every-call") == 0) return do_every_call();
    if (strcmp(what, "load") == 0) return do_load(argv[2]);
    if (strcmp(what, "load-missing") == 0) return do_load_missing();
    if (strcmp(what, "descriptors") == 0) return do_descriptors();
    if (strcmp(what, "bind") == 0) return do_bind();
    if (strcmp(what, "spawn-open") == 0) return do_spawn_open();
    if (strcmp(what, "spawn") == 0) return do_spawn();
    if (strcmp(what, "newer-calls") == 0) return do_newer_calls();
    if (strcmp(what, "never-ran") == 0) return do_never_ran();
    if (strcmp(what, "spawn-intel") == 0) return do_spawn_intel(argv[2]);
    if (strcmp(what, "exec") == 0) return do_exec();
    if (strcmp(what, "fork") == 0) return do_fork();
    if (strcmp(what, "shell") == 0) return do_shell();
    if (strcmp(what, "sandbox") == 0) return do_sandbox();
    if (strcmp(what, "close-all") == 0) return do_close_all();
    if (strcmp(what, "threads") == 0) return do_threads();
    if (strcmp(what, "kill-unnoticed") == 0) return do_kill_unnoticed(argv[2]);
    if (strcmp(what, "start-and-leave") == 0) return do_start(false);
    if (strcmp(what, "start-and-stay") == 0) return do_start(true);
    if (strcmp(what, "end-busy") == 0) return do_end_busy(argv[2]);
    if (strcmp(what, "no-descriptors") == 0) return do_no_descriptors();
    if (strcmp(what, "outlive") == 0) return do_outlive();
    if (strcmp(what, "background") == 0) return do_background();
    if (strcmp(what, "leftover") == 0) return do_leftover();
    if (strcmp(what, "small-stack") == 0) return do_small_stack();
    if (strcmp(what, "run") == 0) {
        spawn(argv[2], argv + 2, environ, NULL);
        return 0;
    }
    if (strcmp(what, "wait-for-signal") == 0) return do_wait_for_signal();
    if (strcmp(what, "count-signal") == 0) return do_count_signal(atoi(argv[2]));
    if (strcmp(what, "syscall") == 0) return do_syscall();
    if (strcmp(what, "deep") == 0) return do_deep();
    if (strcmp(what, "each-text") == 0) return do_each_text(argv + 2);
    if (strcmp(what, "each-script") == 0) return do_each_script(argv + 2);
    if (strcmp(what, "stop-shell") == 0) return do_stop_shell(argv[2]);
    if (strcmp(what, "wreck") == 0) return do_wreck(argv[2]);
    fprintf(stderr, "actor: what is %s?\n", what);
    return 99;
}
