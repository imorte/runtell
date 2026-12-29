/*
 * Copies of system tools that several Runtells use at the same time, see copy_make.c. Every test
 * has a directory of its own for them, which is empty at first. So they never touch the copies
 * that the user of this computer has.
 */
#include "harness.h"

#include <dirent.h>
#include <libkern/OSByteOrder.h>
#include <libproc.h>
#include <mach-o/fat.h>
#include <mach-o/loader.h>
#include <removefile.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define AT_ONCE 4
#define ROUNDS 4
#define ROUND_SECONDS 2.5

static double now(void) {
    return (double)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e9;
}

/* ---- A directory for the copies ---- */

static char own[PATH_MAX], copies[PATH_MAX + 8]; /* the second is in the first */
static pid_t owner;

/* Whether a process runs one of the copies: also one that nobody waits for any more. */
static bool is_in_use(void) {
    static pid_t pids[16384];
    char path[PROC_PIDPATHINFO_MAXSIZE], real[PATH_MAX];
    int count = proc_listallpids(pids, sizeof pids);
    if (!realpath(own, real)) return false;
    for (int i = 0; i < count; i++) {
        if (proc_pidpath(pids[i], path, sizeof path) <= 0) continue;
        if (strncmp(path, real, strlen(real)) == 0) return true;
    }
    return false;
}

/* Nothing may happen to a new program while macOS examines it, or no other one can start. */
static void remove_own(void) {
    if (!own[0] || getpid() != owner) return;
    for (int i = 0, quiet = 0; quiet < 3; i++) {
        quiet = is_in_use() ? 0 : quiet + 1;
        usleep(20000);
        if (i < 1000) continue;
        fprintf(stderr, "a copy in %s is still running\n", own);
        return;
    }
    removefile(own, NULL, REMOVEFILE_RECURSIVE);
    own[0] = '\0';
}

/* macOS adds the name in this variable to its directories for each user. */
static void use_own_directory(void) {
    static int number;
    char name[64];
    remove_own();
    if (number == 0) atexit(remove_own);
    snprintf(name, sizeof name, "runtell-test-%d-%d", (int)getpid(), ++number);
    unsetenv("DIRHELPER_USER_DIR_SUFFIX");
    if (confstr(_CS_DARWIN_USER_CACHE_DIR, own, sizeof own - sizeof name) == 0) die("confstr");
    strcat(own, name);
    snprintf(copies, sizeof copies, "%s/runtell", own);
    owner = getpid();
    setenv("DIRHELPER_USER_DIR_SUFFIX", name, 1);
}

/* Those that are not finished have the number of their Runtell after a dot. */
static size_t count_copies(bool finished) {
    DIR *d = opendir(copies);
    struct dirent *entry;
    size_t n = 0;
    while (d && (entry = readdir(d))) {
        if (entry->d_name[0] != '.') n += (strchr(entry->d_name, '.') == NULL) == finished;
    }
    if (d) closedir(d);
    return n;
}

static void expect_no_gaps(void) {
    for (size_t i = 0; i < record.count; i++) {
        const rt_event *e = &record.events[i];
        if (e->type != RT_EVENT_GAP) continue;
        if (!e->u.gap.what || strcmp(e->u.gap.what, "/bin/sleep") != 0) {
            fail("a gap: %s", e->u.gap.what ? e->u.gap.what : "-");
        }
    }
}

/* ---- Side by side ---- */

typedef struct copy {
    char name[32];
    ino_t file;
} copy;
static copy seen[32];
static size_t seen_count;

/*
 * macOS kills a program if the name is gone that it looks for. That needs bad luck, so this looks
 * for what makes it possible: a copy with a second name, which somebody will take away, or one
 * that was replaced although it was right.
 */
static void check_copies(void) {
    char path[PATH_MAX + 300];
    struct dirent *entry;
    struct stat st;
    DIR *d = opendir(copies);
    while (d && !failures && (entry = readdir(d))) {
        size_t i = 0;
        if (strchr(entry->d_name, '.')) continue;
        snprintf(path, sizeof path, "%s/%s", copies, entry->d_name);
        while (i < seen_count && strcmp(seen[i].name, entry->d_name) != 0) i++;
        if (lstat(path, &st) != 0) {
            fail("%s is gone", path);
        } else if (st.st_nlink != 1) {
            fail("%s has %d names", path, (int)st.st_nlink);
        } else if (i < seen_count && st.st_ino != seen[i].file) {
            fail("%s was replaced", path);
        } else if (i == seen_count && i < sizeof seen / sizeof *seen) {
            snprintf(seen[i].name, sizeof seen[i].name, "%s", entry->d_name);
            seen[seen_count++].file = st.st_ino;
        }
    }
    if (d) closedir(d);
}

/* Some start many tools, others end soon: both kinds are needed for one to disturb another. */
static void run_until(int number, double end) {
    static const char *const scripts[] = {
        "for i in 1 2 3; do echo $i > a && cp a b && cat b && mv b c && ls && rm c || exit 9; "
        "dash -c 'exit 3'; sh -c \"echo $?\"; done; exit 7",
        "sh -c 'echo $0; exit 7'; exit $?"};
    const char *command[] = {"/bin/sh", "-c", scripts[number % 2], NULL};
    char name[16];
    snprintf(name, sizeof name, "%d", number);
    use_work(name);
    run_both(command);
    while (!failures && now() < end) run_observed(command);
}

static void test_side_by_side(void) {
    for (int round = 0; round < ROUNDS && !failures; round++) {
        double end = now() + ROUND_SECONDS;
        int status, running = AT_ONCE;
        use_own_directory();
        seen_count = 0;
        for (int i = 0; i < AT_ONCE; i++) {
            pid_t pid = fork();
            if (pid < 0) die("fork");
            if (pid > 0) continue;
            run_until(i, end);
            _exit(failures != 0);
        }
        while (running > 0) {
            pid_t ended = waitpid(-1, &status, WNOHANG);
            if (ended < 0) die("waitpid");
            if (ended > 0 && status != 0) fail("a command was disturbed");
            if (ended > 0) running--;
            check_copies();
            usleep(1000);
        }
        if (count_copies(true) == 0) fail("no copies in %s", copies);
    }
}

/* ---- Their architecture ---- */

/* Returns the number of architectures, or 0 if there is one that macOS 15 would not start. */
static uint32_t count_architectures(FILE *f) {
    struct fat_header fat;
    struct mach_header_64 h;
    struct fat_arch list[8];
    if (fread(&fat, sizeof fat, 1, f) != 1 || OSSwapBigToHostInt32(fat.magic) != FAT_MAGIC) return 0;
    uint32_t count = OSSwapBigToHostInt32(fat.nfat_arch);
    if (count > 8 || fread(list, sizeof *list, count, f) != count) return 0;
    for (uint32_t i = 0; i < count; i++) {
        if (fseek(f, OSSwapBigToHostInt32(list[i].offset), SEEK_SET) != 0 ||
            fread(&h, sizeof h, 1, f) != 1 ||
            (cpu_type_t)OSSwapBigToHostInt32(list[i].cputype) != h.cputype ||
            (cpu_subtype_t)OSSwapBigToHostInt32(list[i].cpusubtype) != h.cpusubtype ||
            (h.cputype == CPU_TYPE_ARM64 && h.cpusubtype != CPU_SUBTYPE_ARM64_ALL)) {
            return 0;
        }
    }
    return count;
}

/* The system that this runs on may not mind if a copy is still arm64e, but macOS 15 does. */
static void test_plain_copies(void) {
    const char *command[] = {"/bin/sh", "-c", "echo 1 > a; cat a; rm a; exit 7", NULL};
    char path[PATH_MAX + 300];
    struct dirent *entry;
    use_own_directory();
    use_work("plain");
    run_both(command);
    expect_no_gaps();
    if (count_copies(true) < 3) fail("no copies in %s", copies);
    DIR *d = opendir(copies);
    while (d && (entry = readdir(d))) {
        if (strchr(entry->d_name, '.')) continue;
        snprintf(path, sizeof path, "%s/%s", copies, entry->d_name);
        FILE *f = fopen(path, "rb");
        if (!f) die(path);
        if (count_architectures(f) == 0) fail("%s is not for arm64", path);
        fclose(f);
    }
    if (d) closedir(d);
}

/* ---- When something goes wrong ---- */

/*
 * Somebody empties the directory while two commands run. The first has made the copies, the second
 * has found them there. What runs already goes on, and what comes later gets a new copy. Only a
 * program that starts at this very moment can be killed by macOS, so here none does.
 */
static void test_emptied_copies(void) {
    static const char *const names[] = {"one", "two"};
    const char *command[] = {
        "/bin/sh", "-c", "dash -c 'exit 3'; echo $? > ready; "
        "until [ -e go ]; do sleep 0.05; done; dash -c 'exit 4'; echo $?; cat ready; ls dir; "
        "sh -c 'echo $0'; exit 5", NULL};
    pid_t pids[2];
    use_own_directory();
    for (int i = 0; i < 2; i++) {
        use_work(names[i]);
        script("go", "");
        run_plain(command);
        extra_name[0] = '\0';
        prepare_directory();
        pids[i] = start_observed(command);
        wait_for_file("ready");
    }
    usleep(200000); /* until the copy runs that waits, see rt_copy_hold */
    if (count_copies(false) != 0) fail("a copy is not finished");
    if (removefile(copies, NULL, REMOVEFILE_RECURSIVE) != 0) die(copies);
    for (int i = 0; i < 2; i++) {
        use_work(names[i]);
        write_file(run_dir, "go", "", 0644);
    }
    for (int i = 0; i < 2; i++) {
        use_work(names[i]);
        check_observed(finish(pids[i]));
        expect_no_gaps();
    }
    if (count_copies(true) == 0) fail("there are no new copies");
    if (count_copies(false) != 0) fail("a copy that nobody needs is still there");
}

/* The command goes on, and what was not finished does not disturb the next one. */
static void test_killed_while_copying(void) {
    const char *command[] = {
        "/bin/sh", "-c", "for i in 1 2 3; do echo $i > a && cp a b && cat b && mv b c && ls && "
        "rm c || exit 9; sh -c 'echo $0'; done; : > done; exit 7", NULL};
    for (int i = 0; i < 4; i++) {
        use_own_directory();
        use_work("killed");
        run_plain(command);
        prepare_directory();
        pid_t pid = start_observed(command);
        wait_for_file("a"); /* the copy of the shell is finished, now come the others */
        for (int k = 0; k < 5000 && count_copies(false) == 0; k++) usleep(1000);
        if (count_copies(false) == 0) fail("no copy is made");
        usleep((useconds_t)i * 30000);
        kill(pid, SIGKILL);
        finish(pid);
        use_work("next");
        run_both(command);
        expect_no_gaps();
        use_work("killed");
        wait_for_file("done");
        compare_outputs();
    }
}

const test tests[] = {
    {"side-by-side", test_side_by_side},
    {"plain-copies", test_plain_copies},
    {"emptied-copies", test_emptied_copies},
    {"killed-while-copying", test_killed_while_copying},
    {NULL, NULL},
};
