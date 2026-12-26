/*
 * Uses its environment, and looks for traces of the library that watches it. usage: env_actor
 * <scene> <empty directory> [more]. The expected events are in test_env.c.
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <spawn.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <elf.h>
#ifdef __GLIBC__
#include <gnu/libc-version.h>
#endif

/* musl comes without the headers of the system. */
struct filter_step {
    unsigned short code;
    unsigned char yes, no;
    unsigned value;
};
struct filter {
    unsigned short length;
    struct filter_step *steps;
};
enum { LOAD = 0x20, IF_EQUAL = 0x15, RETURN = 0x06 };
#define KILL_PROCESS 0x80000000u
#define ALLOW 0x7fff0000u

extern char **environ;
static char **args;
static char **stack; /* where the system has put argv */
static char self[4096];

/* A scene that cannot do what it is supposed to do ends with this code. */
static void check(int ok, const char *what) {
    if (ok) return;
    fprintf(stderr, "env_actor: %s: %s\n", what, strerror(errno));
    _exit(99);
}

static int is(const char *name, const char *value) {
    const char *found = getenv(name);
    return value ? found && strcmp(found, value) == 0 : !found;
}

/* Starts this program again, with these variables. Returns its exit code. */
static int start(const char *scene, char **variables) {
    char *argv[] = {"env_actor", (char *)scene, ".", NULL};
    pid_t pid;
    int status;
    check(posix_spawn(&pid, self, NULL, NULL, argv, variables) == 0, "posix_spawn");
    check(waitpid(pid, &status, 0) == pid && WIFEXITED(status), "waitpid");
    return WEXITSTATUS(status);
}

/* ---- Looking up ---- */

static int asks(void) {
    char *value = getenv("TEST_SET");
    check(value && strcmp(value, "hidden value") == 0, "TEST_SET");
    check(is("TEST_SET", "hidden value") && is("TEST_NOT", NULL), "getenv");
    check(is("TEST_", NULL) && is("TEST_SE", NULL) && is("TEST_SET_NOT", NULL), "similar names");
    check(is("", NULL) && is("NODE_ENV", "yes") && is("TEST_EMPTY", ""), "getenv");
    check(setenv("TEST_NOT", "now it is", 1) == 0 && is("TEST_NOT", "now it is"), "setenv");
    check(putenv("TEST_PUT=1") == 0 && is("TEST_PUT", "1"), "putenv");
    check(unsetenv("TEST_SET") == 0 && is("TEST_SET", NULL), "unsetenv");
    check(clearenv() == 0 && is("TEST_PUT", NULL) && is("TEST_EMPTY", NULL), "clearenv");
    return 0;
}

static void *asks_often(void *context) {
    for (int i = 0; i < 1000; i++) {
        check(is("TEST_SET", "hidden value") && is("TEST_NOT", NULL), "getenv");
    }
    return context;
}

static int threads(void) {
    pthread_t thread[8];
    for (int i = 0; i < 8; i++) pthread_create(&thread[i], NULL, asks_often, NULL);
    for (int i = 0; i < 8; i++) pthread_join(thread[i], NULL);
    return 0;
}

/* For own_getenv.c. */
static int own(void) {
    check(is("TEST_OWN", "own") && is("TEST_SET", "hidden value"), "getenv");
    const char *found = secure_getenv("TEST_OWN");
    check(found && strcmp(found, "secure") == 0, "secure_getenv");
    return 0;
}

#define CHANGING 200
static char changing[CHANGING][16];
static volatile long now;
static volatile int enough;

static void *change(void *context) {
    while (!enough) {
        long next = now + 1;
        now = next;
        unsetenv(changing[next % CHANGING]);
        setenv(changing[next % CHANGING], "x", 1);
    }
    return context;
}

/* A variable that nobody touches is always there, even while others come and go. */
static int races(void) {
    pthread_t thread;
#ifdef __GLIBC__
    if (strverscmp(gnu_get_libc_version(), "2.41") < 0) return 77;
#else
    return 77;
#endif
    for (int i = 0; i < CHANGING; i++) {
        snprintf(changing[i], sizeof changing[i], "TEST_%d", i);
        setenv(changing[i], "x", 1);
    }
    pthread_create(&thread, NULL, change, NULL);
    for (int i = 0; i < 1000000; i++) {
        long before = now;
        const char *found = getenv(changing[(before + CHANGING / 2) % CHANGING]);
        check(found || now - before > CHANGING / 4, "a variable is missing");
    }
    enough = 1;
    pthread_join(thread, NULL);
    return 0;
}

/* More names than there is room for. */
static int many(void) {
    char name[32];
    for (int round = 0; round < 3; round++) {
        for (int i = 0; i < 3000; i++) {
            snprintf(name, sizeof name, "TEST_%d", i);
            check(is(name, NULL), "getenv");
        }
    }
    return 0;
}

/* Only looking something up does not make a process worth reporting. */
static int forks(void) {
    char *argv[] = {"env_actor", "nothing", ".", NULL};
    check(is("TEST_SET", "hidden value"), "getenv");
    for (int i = 0; i < 3; i++) {
        pid_t pid = fork();
        if (pid == 0) {
            check(is("TEST_SET", "hidden value") && is("TEST_NOT", NULL), "getenv");
            execv(self, argv);
            _exit(1);
        }
        waitpid(pid, NULL, 0);
    }
    return 0;
}

static int nothing(void) {
    return 0;
}

/* ---- Passing on ---- */

static int levels(void) {
    char *less[] = {"NODE_ENV=other", "TEST_B=secret=b", "TEST_A", NULL};
    char *none[] = {NULL};
    setenv("TEST_MORE", "secret", 1);
    check(start("nothing", environ) == 0, "start");
    check(start("second", less) == 0, "start");
    check(start("nothing", none) == 0, "start");
    if (fork() == 0) {
        /* The parent is another program by then. */
        usleep(200000);
        check(access("x", F_OK) < 0, "access");
        _exit(0);
    }
    char *argv[] = {"env_actor", "waits", ".", NULL};
    execve(self, argv, less);
    return 1;
}

static int second(void) {
    check(is("TEST_MORE", NULL) && is("TEST_B", "secret=b"), "getenv");
    return start("nothing", environ);
}

static int waits(void) {
    check(wait(NULL) > 0, "wait");
    return 0;
}

/* ---- Traces ---- */

/* What follows the environment on the stack, for those who look there for it. */
static int is_untouched(void) {
    char **p = stack;
    while (*p++) {
    }
    char **variables = p;
    while (*p) {
        if (strncmp(*p++, "LD_PRELOAD=", 11) == 0 && !args[0]) return 0;
    }
    const unsigned long *pair = (const unsigned long *)(p + 1);
    int entry = 0, page = 0;
    for (; pair[0] != AT_NULL; pair += 2) {
        entry |= pair[0] == AT_ENTRY && pair[1];
        page |= pair[0] == AT_PAGESZ && pair[1] == (unsigned long)sysconf(_SC_PAGESIZE);
    }
    return variables == environ && entry && page;
}

/* The file has what the system was given, each with a NUL. */
static int is_as_given(void) {
    static char given[1 << 16];
    FILE *f = fopen("/proc/self/environ", "r");
    size_t size = f ? fread(given, 1, sizeof given - 1, f) : 0;
    const char *p = given;
    size_t n = 0;
    if (f) fclose(f);
    for (; environ[n] && p < given + size; n++) {
        if (strcmp(environ[n], p) != 0) return 0;
        p += strlen(p) + 1;
    }
    return !environ[n] && p == given + size;
}

static void check_traces(const char *expected) {
    check(is("LD_PRELOAD", expected), "LD_PRELOAD");
    check(is_untouched(), "the stack");
    check(is_as_given(), "the environment");
}

/* Another argument is the value that LD_PRELOAD should have. */
static int clean(void) {
    check_traces(args[0]);
    return args[0] ? 0 : start("clean-child", environ);
}

static int clean_child(void) {
    check_traces(NULL);
    return 0;
}

/* For early.c. The library has made a copy of the environment, which is clean as well. */
static int clean_later(void) {
    check(is("LD_PRELOAD", NULL) && is("TEST_EARLY", "1"), "getenv");
    return 0;
}

/* The same, and it was clean before the library has made its copy. */
static int clean_before(void) {
    check(is("TEST_SEEN", NULL), "the copy");
    return clean_later();
}

/* ---- Programs that watch themselves ---- */

/* A call that it does not expect is the end. Our library must not make one from then on. */
static void allow_no_prctl(void) {
    struct filter_step steps[] = {
        {LOAD, 0, 0, 0 /* the number of the call */},
        {IF_EQUAL, 0, 1, SYS_prctl},
        {RETURN, 0, 0, KILL_PROCESS},
        {RETURN, 0, 0, ALLOW},
    };
    struct filter filter = {4, steps};
    check(prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0, "prctl");
    check(prctl(PR_SET_SECCOMP, 2, &filter) == 0, "filter");
}

static int filters(void) {
    /* This only asks whether the system knows filters. */
    check(prctl(PR_SET_SECCOMP, 2, NULL) < 0, "no filter");
    check(syscall(SYS_seccomp, 1, 0, NULL) < 0, "no filter");
    check(is("TEST_SET", "hidden value"), "getenv");
    allow_no_prctl();
    check(is("TEST_NOT", NULL), "getenv");
    return start("asks-more", environ);
}

static volatile int first_ready, second_done;

static void *vfork_first(void *context) {
    int status;
    pid_t pid = vfork();
    if (pid == 0) {
        allow_no_prctl();
        first_ready = 1;
        while (!second_done) usleep(1000);
        _exit(is("TEST_NOT", NULL) ? 0 : 1);
    }
    check(waitpid(pid, &status, 0) == pid && status == 0, "the first child");
    return context;
}

/* Two of them at once. The end of one does not allow the other one anything. */
static void vfork_twice(void) {
    pthread_t thread;
    int status;
    pthread_create(&thread, NULL, vfork_first, NULL);
    while (!first_ready) usleep(1000);
    pid_t pid = vfork();
    if (pid == 0) {
        allow_no_prctl();
        _exit(0);
    }
    check(waitpid(pid, &status, 0) == pid && status == 0, "the second child");
    second_done = 1;
    pthread_join(thread, NULL);
    check(is("TEST_3", NULL), "getenv");
}

/* After vfork the child has the memory of the parent, and with it our library. */
static int vforks(void) {
    char *argv[] = {"env_actor", "nothing", ".", NULL}, name[] = "TEST_0";
    for (volatile int i = 0; i < 3; i++) {
        int status;
        pid_t pid = vfork();
        if (pid == 0) {
            allow_no_prctl();
            if (i == 0) execv(self, argv);
            if (i == 1 && execv("/nonexistent", argv) != 0 && !is("TEST_NOT", NULL)) _exit(1);
            _exit(0);
        }
        /* The parent runs again at once, and it is still allowed everything. */
        name[5] = (char)('0' + i);
        check(is(name, NULL), "getenv");
        check(waitpid(pid, &status, 0) == pid && status == 0, "the child");
    }
    vfork_twice();
    return 0;
}

/* The new program can read everything but the directory of our library. */
static int restricts(void) {
    const unsigned long long reading = 1 << 2 | 1 << 3; /* files and directories */
    struct {
        unsigned long long access;
        int directory;
    } __attribute__((packed)) rule = {reading, -1};
    int rules = (int)syscall(444, &reading, sizeof reading, 0); /* landlock_create_ruleset */
    if (rules < 0) return 77;
    for (int i = 0; args[i]; i++) {
        rule.directory = open(args[i], O_PATH);
        /* Such a directory does not exist everywhere. */
        if (rule.directory >= 0) check(syscall(445, rules, 1, &rule, 0) == 0, "landlock_add_rule");
    }
    check(prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0, "prctl");
    check(syscall(446, rules, 0) == 0, "landlock_restrict_self");
    check(is("TEST_NOT", NULL), "getenv");
    pid_t child = fork();
    if (child == 0) { /* restricts even more */
        allow_no_prctl();
        _exit(is("TEST_OTHER", NULL) ? 0 : 1);
    }
    int status;
    check(waitpid(child, &status, 0) == child && status == 0, "both");
    return start("asks-more", environ);
}

static int asks_more(void) {
    check(is("TEST_SET", "hidden value"), "getenv");
    return 0;
}

static const struct {
    const char *name;
    int (*play)(void);
} scenes[] = {
    {"asks", asks},
    {"threads", threads},
    {"many", many},
    {"own", own},
    {"races", races},
    {"forks", forks},
    {"nothing", nothing},
    {"levels", levels},
    {"second", second},
    {"waits", waits},
    {"clean", clean},
    {"clean-child", clean_child},
    {"clean-later", clean_later},
    {"clean-before", clean_before},
    {"filters", filters},
    {"vforks", vforks},
    {"restricts", restricts},
    {"asks-more", asks_more},
};

int main(int argc, char **argv) {
    if (argc < 3 || chdir(argv[2]) != 0) return 98;
    args = argv + 3;
    stack = argv;
    ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
    if (n > 0) self[n] = '\0';
    for (size_t i = 0; i < sizeof scenes / sizeof *scenes; i++) {
        if (strcmp(argv[1], scenes[i].name) == 0) return scenes[i].play();
    }
    return 98;
}
