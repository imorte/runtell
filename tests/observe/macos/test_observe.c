/* Tests of files and programs. See harness.h for how they work. */
#include "harness.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <util.h>

/* ---- Files ---- */

static void test_open(void) {
    RUN(actor, "open");
    expect(FILES | GAPS, "1 read ok input.txt\n"
                         "1 read missing missing.txt\n"
                         "1 read missing input.txt/below\n"
                         "1 write ok new.txt\n"
                         "1 write error new.txt\n"
                         "1 write ok new.txt\n"
                         "1 read ok new.txt\n"
                         "1 write ok new.txt\n"
                         "1 read denied new.txt\n"
                         "1 probe ok dir\n"
                         "1 read ok dir/inner.txt\n"
                         "1 write ok dir/made.txt\n"
                         "1 probe ok dir/made.txt\n"
                         "1 read ok input.txt\n"
                         "1 write ok new2.txt\n"
                         "1 write ok new2.txt\n"
                         "1 read ok new2.txt\n"
                         "1 read missing nodir/x\n"
                         "1 write ok new2.txt\n"
                         "1 read ok dir/inner.txt\n"
                         "1 read ok dir/../input.txt\n"
                         "1 read ok dir/inner.txt\n");
}

static void test_probe(void) {
    RUN(actor, "probe");
    expect(FILES, "1 probe ok input.txt\n"
                  "1 probe missing missing.txt\n"
                  "1 write ok link\n"
                  "1 probe ok link\n"
                  "1 probe ok input.txt\n"
                  "1 probe denied input.txt\n"
                  "1 probe ok dir\n"
                  "1 probe ok dir/inner.txt\n"
                  "1 probe missing dir/nothing\n"
                  "1 probe ok link\n"
                  "1 probe ok link\n");
}

static void test_list(void) {
    RUN(actor, "list");
    expect(FILES, "1 list ok dir\n"
                  "1 list missing nodir\n"
                  "1 list ok dir\n"
                  "1 probe ok dir\n"
                  "1 list ok dir\n");
}

static void test_change(void) {
    RUN(actor, "change");
    expect(FILES, "1 mkdir ok a\n"
                  "1 mkdir error a\n"
                  "1 mkdir missing no/dir\n"
                  "1 probe ok a\n"
                  "1 mkdir ok a/b\n"
                  "1 write ok x\n"
                  "1 write ok y\n"
                  "1 rename ok x -> a/x\n"
                  "1 rename missing missing -> z\n"
                  "1 rename ok a/x -> x2\n"
                  "1 write ok x2\n"
                  "1 write ok y\n"
                  "1 write ok hard\n"
                  "1 write ok soft\n"
                  "1 delete ok hard\n"
                  "1 delete missing missing\n"
                  "1 delete denied a\n"
                  "1 delete ok soft\n"
                  "1 delete ok a/b\n"
                  "1 delete ok a\n"
                  "1 mkdir ok c\n"
                  "1 delete ok c\n");
}

static void test_copy(void) {
    show_existed = true;
    RUN(actor, "copy");
    expect_count(1, "1 write ok clone.txt (new)");
    expect_count(1, "1 write missing clone2.txt");
    expect_count(1, "1 write missing nodir/clone3.txt");
    expect_count(1, "1 write ok copy.txt (new)");
    expect_count(1, "1 write ok copy2.txt (new)");
    /* How often depends on the version of copyfile. */
    if (!count_events("1 write ok copy.txt (old)")) fail("the second copy is missing");
    show_existed = false;
}

static void test_existed(void) {
    show_existed = true;
    RUN(actor, "existed");
    expect(FILES | GAPS, "1 write ok old (new)\n"
                         "1 probe ok dir\n"
                         "1 write ok input.txt (old)\n"
                         "1 write ok input.txt (old)\n"
                         "1 write ok new (new)\n"
                         "1 write ok excl (new)\n"
                         "1 write error old\n"
                         "1 write ok dir/inner.txt (old)\n"
                         "1 write ok dir/made (new)\n"
                         "1 write ok old (old)\n"
                         "1 write ok creat (new)\n"
                         "1 write ok link (new)\n"
                         "1 write ok link (new)\n"
                         "1 write ok link (old)\n"
                         "1 write error link\n"
                         "1 write ok hard (new)\n"
                         "1 write ok fifo (new)\n"
                         "1 write ok clone (new)\n"
                         "1 write ok old (old)\n"
                         "1 write ok old (old)\n"
                         "1 rename ok excl -> moved (new)\n"
                         "1 rename ok new -> moved (old)\n"
                         "1 write ok dangling (new)\n"
                         "1 rename ok moved -> dangling (old)\n"
                         "1 rename ok dangling -> dir/moved (new)\n"
                         "1 write ok old (old)\n"
                         "1 write ok clone (old)\n"
                         "1 rename ok old -> old2 (new)\n"
                         "1 rename error old2 -> clone\n"
                         "1 write ok old2 (old)\n"
                         "1 write ok old3 (new)\n"
                         "1 rename ok old3 -> old2 (old)\n"
                         "1 write ok fifo2 (new)\n"
                         "1 write ok fifo2 (old)\n");
    show_existed = false;
}

/* How often `op` on a path shows up. Making the file is a write as well. */
static void test_every_call(void) {
    static const char *const made_and_written[] = {
        "chmod",    "lchmod",  "fchmodat", "chown",     "lchown", "fchownat",    "chflags",
        "lchflags", "utimes",  "lutimes",  "utimensat", "utime",  "setattrlist"};
    static const char *const made_and_probed[] = {"statfs", "statvfs", "pathconf", "statx"};
    static const char *const written[] = {"creat", "mkfifo", "mknod"};
    char line[100];
    RUN(actor, "every-call");
    for (size_t i = 0; i < sizeof made_and_written / sizeof *made_and_written; i++) {
        snprintf(line, sizeof line, "1 write ok all/%s", made_and_written[i]);
        expect_count(2, line);
    }
    for (size_t i = 0; i < sizeof made_and_probed / sizeof *made_and_probed; i++) {
        snprintf(line, sizeof line, "1 write ok all/%s", made_and_probed[i]);
        expect_count(1, line);
        snprintf(line, sizeof line, "1 probe ok all/%s", made_and_probed[i]);
        expect_count(1, line);
    }
    for (size_t i = 0; i < sizeof written / sizeof *written; i++) {
        snprintf(line, sizeof line, "1 write ok all/%s", written[i]);
        expect_count(1, line);
    }
    /* Not every disk supports this one. */
    size_t protected = count_events("1 write ok all/protected");
    protected += count_events("1 write error all/protected");
    if (protected != 1) fail("open_dprotected_np was seen %zu times", protected);
    expect_count(3, "1 write ok all/setxattr"); /* made, set, removed */
    expect_count(2, "1 probe ok all/setxattr");
    expect_count(1, "1 probe ok all/setattrlist");
    expect_count(1, "1 mkdir ok all/mkdirx");
    expect_count(1, "1 mkdir ok all/mkpath");
    expect_count(1, "1 probe missing all/missing");
}

/* What the actor could call depends on the system, and on the one it was built for. */
static void test_newer_calls(void) {
    RUN(actor, "newer-calls");
    char *called = read_file(work, "plain.out");
    if (!*called) skip("this system has none of them");
    if (strstr(called, "addchdir")) {
        expect_count(1, "2 start 1 /bin/sh | /bin/sh ./inner.sh arg [dir/inner.sh]");
    }
    if (strstr(called, "fchflagsat")) expect_count(1, "1 write ok input.txt");
    free(called);
}

/* Around our functions, but not around libc. */
static void test_syscall(void) {
    RUN(actor, "syscall");
    expect(STARTS | FILES | GAPS, "1 start 0 BIN/actor | BIN/actor syscall\n"
                                  "1 mkdir ok a\n"
                                  "1 write ok a/x\n"
                                  "1 probe ok a\n"
                                  "1 read missing a/y\n"
                                  "1 rename ok a/x -> a/z\n"
                                  "1 rename ok a/z -> x\n"
                                  "1 write ok y\n"
                                  "1 write ok x\n"
                                  "1 write ok y\n"
                                  "1 probe ok x\n"
                                  "1 delete ok x\n"
                                  "1 probe ok dir\n"
                                  "1 list ok dir\n"
                                  "2 start 1 BIN/actor | actor touch one\n"
                                  "2 write ok one\n"
                                  "2 exit 0\n"
                                  "1 gap dropped files BIN/actor\n"
                                  "1 exit 9\n");
}

/* The system does not tell where a directory is if its path is longer than PATH_MAX. */
static void test_deep(void) {
    RUN(actor, "deep");
    expect(GAPS, "1 gap dropped files BIN/actor\n");
}

static void test_load(void) {
    char plugin[PATH_MAX];
    snprintf(plugin, sizeof plugin, "%s/plugin.so", programs);
    RUN(actor, "load", plugin);
    expect(FILES, "1 load ok BIN/plugin.so\n");
}

static void test_load_missing(void) {
    RUN(actor, "load-missing");
    expect(FILES | GAPS, "1 load missing nodir/x.so\n"
                         "1 load error input.txt\n"
                         "1 gap dropped files BIN/actor\n");
}

/* Every file is made and opened for reading. After that it is written once more, or twice. */
static void test_descriptors(void) {
    static const char *const names[] = {"fchmod",  "fchmodx",  "fchown",       "fchflags",
                                        "futimes", "futimens", "fsetattrlist", "acl"};
    char line[100];
    show_existed = true;
    RUN(actor, "descriptors");
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
        snprintf(line, sizeof line, "1 write ok fd/%s (new)", names[i]);
        expect_count(1, line);
        snprintf(line, sizeof line, "1 write ok fd/%s (old)", names[i]);
        expect_count(1, line);
    }
    expect_count(2, "1 write ok fd/xattr (old)");
    expect_count(1, "1 write error fd/xattr");
    expect_count(0, "1 write ok fd/written (old)");
    expect(GAPS, "");
    show_existed = false;
}

static void test_bind(void) {
    show_existed = true;
    RUN(actor, "bind");
    expect(FILES | GAPS, "1 write ok socket (new)\n"
                         "1 write error socket\n"
                         "1 write ok socke (new)\n");
    show_existed = false;
}

/* ---- Programs ---- */

static void test_spawn_open(void) {
    show_existed = true;
    RUN(actor, "spawn-open");
    expect(STARTS | FILES | GAPS,
           "1 start 0 BIN/actor | BIN/actor spawn-open\n"
           "2 start 1 /bin/sh | /bin/sh ./inner.sh x [dir/inner.sh]\n"
           "2 read ok input.txt\n"
           "2 write ok out (new)\n"
           "2 write ok dir/both (new)\n"
           "2 read ok dir/both\n"
           "2 read ok dir/inner.sh\n"
           "2 exit 8\n"
           "1 delete ok dir/both\n"
           "3 start 1 /bin/sh | /bin/sh ./inner.sh x [dir/inner.sh]\n"
           "3 read ok input.txt\n"
           "3 write ok out (old)\n"
           "3 write ok dir/both (new)\n"
           "3 read ok dir/both\n"
           "3 read ok dir/inner.sh\n"
           "3 exit 8\n"
           "1 read ok input.txt\n"
           "1 write ok out (old)\n"
           "1 write error dir/both\n"
           "1 read error dir/both\n"
           "1 delete ok dir/both\n"
           "1 read ok input.txt\n"
           "1 write ok out (old)\n"
           "1 write ok dir/both (new)\n"
           "1 read ok dir/both\n"
           "1 probe missing dir/nosuch\n"
           "1 read missing nodir/x\n"
           "4 start 1 BIN/actor | actor touch one\n"
           "4 write ok one (new)\n"
           "4 exit 0\n"
           "1 exit 0\n");
    show_existed = false;
}

static void test_spawn(void) {
    RUN(actor, "spawn");
    expect(STARTS | FILES | GAPS,
           "1 start 0 BIN/actor | BIN/actor spawn\n"
           "2 start 1 BIN/actor | actor touch one\n"
           "2 write ok one\n"
           "2 exit 0\n"
           "3 start 1 BIN/actor | actor exit 300\n"
           "3 exit 44\n"
           "4 start 1 BIN/actor | actor die\n"
           "4 killed SIGKILL\n"
           "5 start 1 BIN/actor | actor names\n"
           "5 exit 0\n"
           "1 probe missing nosuch\n"
           "1 probe denied input.txt\n"
           "6 start 1 /bin/sh | /bin/sh ./inner.sh arg [dir/inner.sh]\n"
           "6 read ok dir/inner.sh\n"
           "6 exit 8\n"
           "7 start 1 BIN/actor | actor touch one\n"
           "7 write ok one\n"
           "7 exit 0\n"
           "8 start 1 BIN/actor | actor touch one\n"
           "8 write ok one\n"
           "8 exit 0\n"
           "9 start 1 BIN/actor | actor touch one\n"
           "9 write ok one\n"
           "9 exit 0\n"
           "10 start 1 BIN/actor | actor touch one\n"
           "10 write ok one\n"
           "10 exit 0\n"
           "1 exit 0\n");
}

static void test_exec(void) {
    RUN(actor, "exec");
    expect(STARTS | FILES | GAPS,
           "1 start 0 BIN/actor | BIN/actor exec\n"
           "2 start 1 BIN/actor | actor touch one\n"
           "2 write ok one\n"
           "2 exit 0\n"
           "3 start 1 BIN/actor | actor touch two\n"
           "3 write ok two\n"
           "3 exit 0\n"
           "4 start 1 BIN/actor | BIN/actor exec\n"
           "4 write ok before\n"
           "4 start 1 BIN/actor | actor touch three\n"
           "4 write ok three\n"
           "4 exit 0\n"
           "5 start 1 BIN/actor | BIN/actor exec\n"
           "5 probe missing nosuch\n"
           "5 probe denied input.txt\n"
           "5 probe error noshebang\n"
           "5 exit 9\n"
           "6 start 1 BIN/actor | actor touch one\n"
           "6 write ok one\n"
           "6 exit 0\n"
           "7 start 1 BIN/actor | actor touch one\n"
           "7 write ok one\n"
           "7 exit 0\n"
           "1 exit 0\n");
}

static void test_fork(void) {
    RUN(actor, "fork");
    expect(STARTS | FILES | GAPS, "1 start 0 BIN/actor | BIN/actor fork\n"
                                  "2 start 1 BIN/actor | BIN/actor fork\n"
                                  "2 write ok child\n"
                                  "2 exit 4\n"
                                  "3 start 1 BIN/actor | BIN/actor fork\n"
                                  "3 exit 5\n"
                                  "1 write ok parent\n"
                                  "1 exit 6\n");
}

static void test_shell_functions(void) {
    RUN(actor, "shell");
    char want[4 * PATH_MAX];
    snprintf(want, sizeof want,
             "1 start 0 BIN/actor | BIN/actor shell\n"
             "2 start 1 /bin/sh | sh -c '%s' touch one; exit 3\n"
             "3 start 2 BIN/actor | BIN/actor touch one\n"
             "3 exit 0\n"
             "2 exit 3\n"
             "4 start 1 /bin/sh | sh -c '%s' touch two\n"
             "4 start 1 BIN/actor | BIN/actor touch two\n"
             "4 exit 0\n"
             "1 exit 0\n",
             actor, actor);
    expect(STARTS | GAPS, want);
}

static void test_failures(void) {
    const char *missing[] = {"no-such-program", NULL}, *text[] = {"./input.txt", NULL};
    prepare_directory();
    int status = finish(start_observed(missing));
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 127) fail("missing: %x", status);
    prepare_directory();
    status = finish(start_observed(text));
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 126) fail("not executable: %x", status);

    extra_name[0] = '\0';
    RUN("./noshebang");
    expect(STARTS | GAPS, "1 start 0 /bin/sh | sh ./noshebang [noshebang]\n"
                          "1 exit 3\n");
}

/* ---- Shells and env ---- */

static void test_sh(void) {
    RUN("/bin/sh", "-c", "$0 touch a && /bin/echo x > found; exit 5", actor);
    expect_count(1, "1 start 0 /bin/sh | "
                    "/bin/sh -c $0 touch a && /bin/echo x > found; exit 5 BIN/actor");
    expect_count(1, "2 start 1 BIN/actor | BIN/actor touch a");
    expect_count(1, "2 write ok a");
    /* System programs are reported too, although most of them cannot be observed. */
    expect_count(1, "3 start 1 /bin/echo | /bin/echo x");
    expect_count(1, "3 write ok found");
    expect(GAPS, "3 gap protected files,net,children /bin/echo\n");
    expect_count(1, "3 exit 0");
    expect_count(1, "1 exit 5");

    RUN("/bin/sh", "tool", "x"); /* does not exist */
    expect_count(1, "1 read missing tool");
    char text[PATH_MAX + 200];
    snprintf(text, sizeof text, "#!/bin/sh\n'%s' touch made\nexit 5\n", actor);
    script("tool", text);
    RUN("./tool", "a b", "c");
    expect(STARTS | GAPS, "1 start 0 /bin/sh | /bin/sh ./tool a b c [tool]\n"
                          "2 start 1 BIN/actor | BIN/actor touch made\n"
                          "2 exit 0\n"
                          "1 exit 5\n");
    expect_count(1, "1 read ok tool");

    script("tool", "#!./dir/inner.sh\necho deep\n");
    RUN("./tool");
    RUN("/usr/bin/env", "./tool");
    RUN(actor, "run", "./tool");

    script("tool", "#!/no/such/interpreter\n");
    const char *command[] = {"./tool", NULL};
    prepare_directory();
    int status = finish(start_observed(command));
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 126) fail("no interpreter: %x", status);
    extra_name[0] = '\0';
}

/* Where no copy can be made the shell runs all the same, and that is said. */
static void test_no_copies(void) {
    no_copies = true;
    RUN("/bin/sh", "-c", "$0 touch a; echo $SHLVL; exit 5", actor);
    expect(STARTS | GAPS, "1 start 0 /bin/sh | "
                          "/bin/sh -c $0 touch a; echo $SHLVL; exit 5 BIN/actor\n"
                          "1 gap protected files,net,children /bin/sh\n"
                          "1 exit 5\n");
    RUN("/bin/cat", "input.txt");
    expect(FILES | GAPS, "1 gap protected files,net,children /bin/cat\n");
    no_copies = false;
}

static bool has_tried(const char *tool) {
    char trial[PATH_MAX];
    snprintf(trial, sizeof trial, "%s/copies/%s.trial", session_dir, tool);
    return access(trial, F_OK) == 0;
}

/* The directory with the copies of all runs. Those who need tcsh wait here for each other. */
static void use_kept_tcsh(char kept[PATH_MAX]) {
    if (confstr(_CS_DARWIN_USER_CACHE_DIR, kept, PATH_MAX - 16) == 0) die("confstr");
    strlcat(kept, "runtell", PATH_MAX);
    mkdir(kept, 0700);
    int fd = open(kept, O_RDONLY | O_CLOEXEC); /* until the test ends */
    if (fd < 0 || flock(fd, LOCK_EX) != 0) die("flock");
    strlcat(kept, "/tcsh", PATH_MAX);
}

static void run_tcsh(void) {
    RUN("/bin/tcsh", "-f", "-c", "exit 3");
    /* It makes a copy of itself to look something up. */
    expect(STARTS | GAPS, "1 start 0 /bin/tcsh | /bin/tcsh -f -c exit 3\n"
                          "2 start 1 /bin/tcsh | /bin/tcsh -f -c exit 3\n"
                          "2 exit 0\n"
                          "1 exit 3\n");
}

/* macOS looks around there when the program starts. That is not what the command does. */
static void check_hidden(void) {
    for (size_t i = 0; i < record.count; i++) {
        const rt_event *e = &record.events[i];
        if (e->type != RT_EVENT_FILE) continue;
        if (strstr(e->u.file.path, "/C/runtell")) fail("an event about %s", e->u.file.path);
    }
}

/*
 * It has one name, and a session only a link to it. With a second name macOS would sometimes look
 * for it under the one that another session has just deleted, and kill the program.
 */
static void check_kept(const char *kept) {
    char path[PATH_MAX], target[PATH_MAX] = "";
    struct stat st;
    snprintf(path, sizeof path, "%s/copies/tcsh", session_dir);
    if (readlink(path, target, sizeof target - 1) < 0) fail("%s is no link", path);
    if (strcmp(target, kept) != 0) fail("the copy is %s, not %s", target, kept);
    if (lstat(kept, &st) != 0 || !S_ISREG(st.st_mode)) fail("the wrong copy is still there");
    if (st.st_nlink != 1) fail("the copy has %d names", (int)st.st_nlink);
    check_hidden();
}

/* Puts something else in the place of the copy, which keeps a name: somebody can be using it. */
static void replace_kept(const char *kept, const char *other) {
    if (renamex_np(other, kept, RENAME_SWAP) != 0) die("renamex_np");
}

/* A copy that works is there for the next run, but only as long as it is the right one. */
static void test_kept_copies(void) {
    char kept[PATH_MAX], other[PATH_MAX + 8];
    use_kept_tcsh(kept);
    unsetenv("LANG"); /* so that it has to look up more */
    unsetenv("LC_ALL");
    run_tcsh();
    check_kept(kept);
    run_tcsh();
    check_kept(kept);
    if (has_tried("tcsh")) fail("the copy is made again every time");

    snprintf(other, sizeof other, "%s.a%d", kept, (int)getpid());
    int fd = open(other, O_WRONLY | O_CREAT | O_EXCL, 0700);
    if (fd < 0 || write(fd, "#!/bin/sh\nexit 9\n", 17) != 17) die("write");
    close(fd);
    replace_kept(kept, other);
    run_tcsh();
    check_kept(kept);
    if (!has_tried("tcsh")) fail("the wrong copy was taken");
    unlink(other); /* nobody else has used it */

    snprintf(other, sizeof other, "%s.b%d", kept, (int)getpid());
    if (symlink(actor, other) != 0) die("symlink");
    replace_kept(kept, other);
    run_tcsh();
    check_kept(kept);
    unlink(other);
}

/* What scripts do most of the time. One line for each file tool that there is a copy of. */
static void test_file_tools(void) {
    show_existed = true;
    RUN("/bin/sh", "-c",
        "cat input.txt > made && cp made copied && mv copied moved && ln moved hard && "
        "ln -s moved soft && touch touched && chmod 600 touched && mkdir new && rmdir new && "
        "install -m 644 made installed && echo x | tee teed && ls dir && rm moved hard && "
        "t=$(mktemp ./tXXXXXX) && rm $t");
    expect(GAPS, "");
    expect_count(1, "2 read ok input.txt");
    expect_count(1, "3 read ok made");
    expect_count(1, "3 write ok copied (new)");
    expect_count(1, "4 rename ok copied -> moved (new)");
    expect_count(1, "5 write ok hard (new)");
    expect_count(1, "6 write ok soft (new)");
    expect_count(1, "7 write ok touched (new)");
    expect_count(1, "8 write ok touched (old)");
    expect_count(1, "9 mkdir ok new");
    expect_count(1, "10 delete ok new");
    if (!count_events("11 write ok installed (new)") && !count_events("11 write ok installed")) {
        /* Some versions make another file first and rename that. */
        char *files = all_events(FILES);
        if (!strstr(files, "-> installed")) fail("install is missing:\n%s", files);
        free(files);
    }
    expect_count(1, "14 list ok dir");
    expect_count(1, "15 delete ok moved");
    expect_count(1, "15 delete ok hard");
    char *files = all_events(FILES);
    if (!strstr(files, " write ok teed (new)")) fail("tee is missing:\n%s", files);
    if (!strstr(files, " write ok ./t") && !strstr(files, " write ok t")) {
        fail("mktemp is missing:\n%s", files);
    }
    free(files);
    show_existed = false;

    RUN("/bin/rm", "input.txt");
    expect_count(1, "1 start 0 /bin/rm | /bin/rm input.txt");
    expect_count(1, "1 delete ok input.txt");
    RUN("/bin/rm", "missing", "dir");
    if (record.code == 0) fail("rm should have failed");
}

/*
 * The copies must do the same as the originals, down to what is known about the files. The
 * program that looks at the result at the end is not one of them.
 */
static void test_file_tools_same(void) {
#define LOOK                                                                       \
    "; echo \"code $?\"; for f in $(/usr/bin/find . | /usr/bin/sort); do "          \
    "/usr/bin/stat -f '%N %Sp %Sf %z %b %l %SY' $f; /usr/bin/xattr $f 2>&1; done; " \
    "/usr/bin/chflags -R nouchg .; "                                               \
    "/usr/bin/find . -mindepth 1 ! -path './dir*' ! -name noshebang -delete; "     \
    "/usr/bin/printf 'some text\\n' > input.txt"
#define PREPARE                                                                    \
    "/usr/bin/xattr -w color red input.txt; /usr/bin/chflags hidden input.txt; "   \
    "/usr/bin/printf x > fixed; /usr/bin/chflags uchg fixed; "                     \
    "/usr/bin/truncate -s 1M sparse; umask 022; "
    RUN(actor, "each-text", "/bin/sh",
        PREPARE "cp input.txt new" LOOK,
        PREPARE "cp -p input.txt fixed new" LOOK,
        PREPARE "cp -p fixed new" LOOK,
        PREPARE "cp -X input.txt new" LOOK,
        PREPARE "cp -c input.txt new" LOOK,
        PREPARE "cp sparse new" LOOK,
        PREPARE "cp input.txt fixed" LOOK,
        PREPARE "cp missing new" LOOK,
        PREPARE "cp -a dir input.txt no; mkdir copy; cp -a dir input.txt copy" LOOK,
        PREPARE "mv input.txt new; mv fixed new2" LOOK,
        PREPARE "ln input.txt new; ln input.txt new; ln -sfv input.txt new" LOOK,
        PREPARE "rm -v sparse input.txt; rm fixed; rm missing; rm -rf fixed" LOOK,
        PREPARE "mkdir -m 700 a; mkdir a; mkdir -pv b/c; rmdir a b; rmdir -p b/c" LOOK,
        PREPARE "touch -t 202001020304 new; touch -r new input.txt; touch no/file" LOOK,
        PREPARE "chmod 600 input.txt; chmod 600 fixed; chmod nobody input.txt" LOOK,
        PREPARE "chmod +a 'everyone deny delete' sparse; ls -le sparse | cut -c1-11; "
                "rm sparse; chmod -N sparse" LOOK,
        PREPARE "install -m 600 input.txt new; install -d a/b; install -pS sparse new2" LOOK,
        PREPARE "echo x | tee new new2; echo y | tee -a new; echo z | tee fixed" LOOK,
        PREPARE "f=$(mktemp ./tXXX); test -f $f; echo $?; rm $f; mktemp no/fXXX 2>&1 | wc -l" LOOK,
        "cat input.txt - missing < dir/inner.sh; echo $?; cat -n input.txt; cat dir",
        "ls -A; ls missing; ls -d dir; echo $?; ls -1 | cat",
        "cat < input.txt >&-; echo $?",
        "cp; mv; ln; rm; mkdir; rmdir; touch; chmod; install; tee -x; mktemp -x; ls -%",
        "yes | rm -i input.txt; ls");
#undef LOOK
#undef PREPARE
}

/* ---- The developer tools ---- */

static void need_developer_tools(void) {
    /* Without them macOS would ask the user to install some. */
    if (system("/usr/bin/xcode-select -p >/dev/null 2>&1") != 0) skip("no developer tools here");
}

/* If it is not known from before, they ask xcodebuild, which nobody can look into. */
static void expect_no_other_gaps(void) {
    char *gaps = all_events(GAPS);
    for (char *line = strtok(gaps, "\n"); line; line = strtok(NULL, "\n")) {
        const char *name = strrchr(line, '/');
        if (!name || strcmp(name, "/xcodebuild") != 0) fail("unexpected: %s", line);
    }
    free(gaps);
}

static void expect_event(unsigned what, const char *part) {
    char *events = all_events(what);
    if (!strstr(events, part)) fail("%s is missing:\n%s", part, events);
    free(events);
}

/* What is in /usr/bin replaces itself with the real program, and that one can be observed. */
static void test_developer_tools(void) {
    need_developer_tools();
    script("rules", "made: input.txt\n\tcat input.txt > made\n");
    RUN("/usr/bin/make", "-f", "rules");
    expect_no_other_gaps();
    check_hidden();
    expect_count(1, "1 start 0 /usr/bin/make | /usr/bin/make -f rules");
    expect_event(STARTS, "\n1 start 0 /"); /* and then the real one */
    expect_count(1, "1 read ok rules");
    expect_event(FILES, " read ok input.txt\n");
    expect_event(FILES, " write ok made\n");

    RUN("/usr/bin/python3", "-c", "open('made', 'w').close()");
    expect_no_other_gaps();
    check_hidden();
    expect_count(1, "1 start 0 /usr/bin/python3 | /usr/bin/python3 -c open('made', 'w').close()");
    expect_count(1, "1 write ok made");

    script("x.c", "int main(void) { return 3; }\n");
    RUN("/usr/bin/cc", "-o", "x", "x.c");
    expect_no_other_gaps();
    expect_event(FILES, " read ok x.c\n");
    expect_event(FILES, " write ok x\n");
    extra_name[0] = '\0';

    /* All of them at the same moment, and none has been used before. */
    RUN("/bin/sh", "-c", "for i in 1 2 3 4 5 6; do /usr/bin/python3 -c 'print(1)' & done; wait");
    expect_no_other_gaps();

    no_copies = true;
    RUN("/usr/bin/python3", "-c", "print(1)");
    expect(GAPS, "1 gap protected files,net,children /usr/bin/python3\n");
    no_copies = false;
}

/*
 * They find the same program, give it the same variables and fail in the same way. Not tried:
 * a tool or an SDK that does not exist. macOS then opens a window and offers to install it.
 */
static void test_developer_tools_same(void) {
#define SHOW "'import os, sys; print(sys.executable, sys.argv, os.environ)'"
    need_developer_tools();
    RUN(actor, "each-text", "/bin/bash",
        "printf 'all:\\n\\t@/usr/bin/env\\n\\t@echo $(MAKE) $(MAKEFLAGS) $(CURDIR)\\n' > rules; "
        "/usr/bin/make -f rules A=1; A=2 /usr/bin/make -s -j2 -f rules; make -f rules",
        "/usr/bin/python3 -c " SHOW " x 'a b'; cd dir; /usr/bin/python3 -c " SHOW,
        "SDKROOT=/ MANPATH=/x CPATH=/y /usr/bin/python3 -c " SHOW,
        "exec -a other /usr/bin/python3 -c " SHOW,
        "echo 'int main(void) { return 3; }' > x.c; /usr/bin/cc -o x x.c; ./x; echo $?",
        "/usr/bin/clang -c x.c; /usr/bin/ar rcs x.a x.o; /usr/bin/nm x.a; /usr/bin/c++ --version",
        "/usr/bin/cc -v -c x.c; /usr/bin/cc missing.c; echo $?",
        "/usr/bin/make -f missing; echo $?; /usr/bin/python3 -c 'exit(4)'; echo $?",
        "{ /usr/bin/python3 -c 'import os; os.kill(os.getpid(), 9)'; } 2>/dev/null; echo $?",
        "/usr/bin/git init -q r && cd r && /usr/bin/git status; echo $?; /usr/bin/git nosuch",
        "DEVELOPER_DIR=/var/empty /usr/bin/make; echo $?",
        "DEVELOPER_DIR=/no/such/directory /usr/bin/python3; echo $?",
        "/usr/bin/xcrun make -f rules");
#undef SHOW
}

/*
 * A shell must do exactly the same under observation. The program runs each text with
 * the shell, so that all of them need only one copy of it.
 */
static void test_same(const char *shell) {
    if (access(shell, X_OK) != 0) skip("this shell is not here");
    ignore_process_ids = true; /* "line 1: 123 Killed: 9" */
    RUN(actor, "each-text", shell,
        "echo $0 $1 $#; exit 7",
        "echo $0 $BASH $BASH_VERSION $ZSH_NAME $ZSH_EVAL_CONTEXT",
        "nosuch",
        "./input.txt",
        "if",
        "echo (",
        "echo $-; set -u; echo $MISSING; echo after",
        "readonly A=1; A=2; echo after",
        "echo $((1/0)); echo after",
        "echo a; (echo b; exit 3); echo $?",
        "for i in 1 2; do echo $i; done",
        "cat <<END\n$HOME\nEND",
        "echo '$DYLD' \"it's\"",
        "echo $_; /usr/bin/printenv _",
        "A=1 /usr/bin/printenv A",
        ">out /bin/echo x; /bin/cat out",
        "export -p",
        "export -p > saved.env; cat saved.env",
        "set | grep -e DYLD -e RUNTELL -e copies",
        "/usr/bin/env",
        "echo $SHLVL; /bin/sh -c 'echo $SHLVL'; /bin/sh -c /usr/bin/env",
        "echo \"$BASH_EXECUTION_STRING\"",
        "/bin/ps -o ucomm=,command= -p $$",
        "set -e -x; echo traced; false; echo no",
        "trap 'echo returned' RETURN; f() { :; }; f; echo after",
        "trap 'echo bye' EXIT; exit 4",
        "\"$ACTOR\" die; echo $?",
        "/bin/sleep 0.05 & jobs; wait",
        "type cat; command -v cat; umask",
        "exec 3>fd3; echo x >&3; exec 3>&-; cat fd3",
        "cd dir; pwd; echo *",
        "read x < input.txt; echo $x; cat <(echo sub)",
        "dir/inner.sh x; echo $?",
        "/bin/sh dir/inner.sh y",
        "./noshebang; echo $?",
        /* The kernel does not accept a script as the interpreter of a script. */
        "printf '#!./dir/inner.sh\\necho deep\\n' > two; chmod +x two; ./two; echo $?",
        "kill -9 $$",
        "true &\nwait $!; echo $?");
    ignore_process_ids = false;
}

static void test_sh_same(void) {
    test_same("/bin/sh");
}

static void test_bash_same(void) {
    test_same("/bin/bash");
}

/* Runs as it is where it takes part in the policy for scripts, see copy_make.c. */
static void test_zsh_same(void) {
    test_same("/bin/zsh");
}

static void test_dash_same(void) {
    test_same("/bin/dash");
}

static void test_ksh_same(void) {
    test_same("/bin/ksh");
}

static void test_scripts_same(void) {
    char kept[PATH_MAX];
    use_kept_tcsh(kept);
    ignore_process_ids = true;
    RUN(actor, "each-script",
        "#!/bin/bash\nset -u\necho $MISSING\necho after\n",
        "#!/bin/zsh\nset -u\necho $MISSING\necho after\n",
        "#!/bin/sh\nreadonly A=1\nA=2\necho after\n",
        "#!/bin/sh\necho $((1/0))\necho after\n",
        "#!/bin/sh\necho \"{\"; return 3; echo after\n",
        "#!/bin/bash\necho 'echo appended' >> \"$0\"\necho end\n",
        "#!/bin/sh\nexport -p > saved.env\ncat saved.env\n",
        "#!/bin/bash\ndeclare -x\n",
        "#!/bin/bash\nset | grep -v PPID\n",
        "#!/bin/bash\nnosuch\nif\n",
        "#!/bin/bash\n\"$ACTOR\" die\necho $?\n",
        "#!/bin/bash\nset -x\necho a\n",
        "#!/bin/bash\nif (return 0 2>/dev/null); then echo sourced; fi\n",
        "#!/bin/bash\necho ${#BASH_SOURCE[@]} ${BASH_SOURCE[0]} $LINENO $BASH_SUBSHELL\n",
        "#!/bin/bash\n[[ $0 == \"$BASH_SOURCE\" ]] && echo main\n",
        "#!/bin/zsh\necho $0 $ZSH_EVAL_CONTEXT\nzmodload zsh/datetime && echo loaded\n",
        "#!/bin/sh\n[ \"$0\" = ./tool ] && echo main\necho \"$#|$*\"\n",
        "#!/bin/sh -e\n/bin/cat input.txt\nfalse\necho no\n",
        "#!/bin/sh -e # comment\necho $0 $1 $-\n",
        "#!/bin/sh -e#comment\necho $0 $1 $-\n",
        "#! \t/bin/sh\t-e \t\necho $0 $1 $-\n",
        "#!/bin/sh",
        "#!# /bin/sh\necho no\n",
        "#!/bin/dash\necho $0 $1\n",
        "#!/bin/ksh\necho $0 $1 ${.sh.version}\n",
        "#!/bin/csh\necho $0 $1 $shlvl\nsetenv\n",
        "#!/bin/tcsh -f\necho $0 $1 $tcsh\n",
        "#!/usr/bin/env bash\necho $0 $BASH $SHLVL\n",
        "#!/usr/bin/env -S A=1 bash -e\necho $A $-\n",
        "echo no interpreter $0 $1\n");
    ignore_process_ids = false;
}

static void test_startup_files(void) {
    static const char *const names[] = {".profile", ".bash_profile", ".bashrc", ".zshenv",
                                        ".zprofile", ".zshrc", ".zlogin", ".env", ".cshrc"};
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
        char text[100];
        snprintf(text, sizeof text, "echo this is %s\n", names[i]);
        write_file(home, names[i], text, 0644);
    }
    RUN("/bin/sh", "-c",
        "/bin/sh -l -c 'echo 1'; /bin/bash -l -c 'echo 2'; /bin/zsh -l -c 'echo 3'; "
        "ENV=$HOME/.env /bin/sh -i -c 'echo 4'; /bin/bash -i -c 'echo 5'; /bin/zsh -i -c 'echo 6'; "
        "/bin/csh -c 'echo 7'; ENV=$HOME/.env /bin/ksh -i -c 'echo 8'");
}

static void test_shell_options(void) {
    RUN("/bin/sh", "-c",
        "sh -e -c 'false; echo no'; sh -xc 'echo traced'; sh -c; echo $?; "
        "bash -eo pipefail -c 'false | true; echo no'; bash --norc -c 'echo x'; "
        "bash --posix -c 'echo $SHELLOPTS'; bash -n -c 'if'; echo 'echo $0 $1' | sh -s arg");
}

/*
 * A shell replaces itself with the last command. Whoever stops the shell then stops the
 * command, and nothing is left behind. `*` and `$()` need another shell in between.
 */
static void test_signal_to_shell(void) {
    RUN(actor, "stop-shell", "\"$ACTOR\" wait-for-signal");
    RUN(actor, "stop-shell", "\"$ACTOR\" wait-for-signal src/*.{css,ts}");
    RUN(actor, "stop-shell", "\"$ACTOR\" wait-for-signal $(echo x)");
    RUN(actor, "stop-shell", "\"$ACTOR\" wait-for-signal; echo after");
}

static void test_env(void) {
    char text[PATH_MAX + 200];
    RUN("/usr/bin/env", "A=1", actor, "touch", "x");
    expect(STARTS | FILES | GAPS, "1 start 0 /usr/bin/env | /usr/bin/env A=1 BIN/actor touch x\n"
                                  "1 gap protected files,net /usr/bin/env\n"
                                  "1 start 0 BIN/actor | BIN/actor touch x\n"
                                  "1 write ok x\n"
                                  "1 exit 0\n");
    RUN("/usr/bin/env", "-i", "A=1", actor, "names");
    expect_count(1, "1 start 0 BIN/actor | BIN/actor names");
    RUN("/usr/bin/env", "-u", "HOME", "A=1", actor, "names");
    expect_count(1, "1 start 0 BIN/actor | BIN/actor names");
    RUN("/usr/bin/env", "/bin/echo", "x");
    expect(STARTS | GAPS, "1 start 0 /usr/bin/env | /usr/bin/env /bin/echo x\n"
                          "1 start 0 /bin/echo | /bin/echo x\n"
                          "1 gap protected files,net,children /bin/echo\n"
                          "1 exit 0\n");
    RUN("/usr/bin/env", "sh", "-c", "exit 3");
    expect_count(1, "1 start 0 /bin/sh | sh -c exit 3");
    RUN("/usr/bin/env", "./noshebang");
    RUN("/usr/bin/env", "no-such-program");
    RUN("/usr/bin/env", "-i", "A=1");
    RUN("/usr/bin/env", "-S", "A=1 /bin/echo x", "y");
    RUN("/usr/bin/env", "--bad-option");

    RUN("/usr/bin/env", "dir/inner.sh", "x");
    expect(STARTS | GAPS, "1 start 0 /usr/bin/env | /usr/bin/env dir/inner.sh x\n"
                          "1 start 0 /bin/sh | /bin/sh dir/inner.sh x [dir/inner.sh]\n"
                          "1 exit 8\n");
    if (strpbrk(actor, " \t\"'\\$#")) return; /* cannot be written in a script */
    snprintf(text, sizeof text, "#!/usr/bin/env -S A=1 %s touch\n", actor);
    script("tool", text);
    RUN("./tool");
    expect(STARTS | FILES | GAPS,
           "1 start 0 /usr/bin/env | /usr/bin/env -S A=1 BIN/actor touch ./tool [tool]\n"
           "1 start 0 BIN/actor | BIN/actor touch ./tool\n"
           "1 write ok tool\n"
           "1 exit 0\n");
    /* A script like tsc, started by a shell: the most common case with npm. */
    RUN("/bin/sh", "-c", "./tool && echo done");
    expect_count(1, "2 start 1 /usr/bin/env | /usr/bin/env -S A=1 BIN/actor touch ./tool [tool]");
    expect_count(1, "2 start 1 BIN/actor | BIN/actor touch ./tool");
    /* The most common script of all, and one that is started by an env we cannot look into. */
    snprintf(text, sizeof text, "#!/usr/bin/env %s\n", actor);
    script("exit", text);
    RUN("./exit");
    expect(STARTS | GAPS, "1 start 0 /usr/bin/env | /usr/bin/env BIN/actor ./exit [exit]\n"
                          "1 gap protected files,net /usr/bin/env\n"
                          "1 start 0 BIN/actor | BIN/actor ./exit\n"
                          "1 exit 99\n");
    snprintf(text, sizeof text, "#!%s touch\n", actor);
    script("tool", text);
    RUN("/usr/bin/env", "./tool");
    expect(STARTS | GAPS, "1 start 0 /usr/bin/env | /usr/bin/env ./tool\n"
                          "1 gap protected files,net /usr/bin/env\n"
                          "1 start 0 BIN/actor | BIN/actor touch ./tool [tool]\n"
                          "1 exit 0\n");
    snprintf(text, sizeof text, "#!%s names\n", actor); /* prints what it finds */
    script("tool", text);
    RUN("/usr/bin/env", "./tool");
    extra_name[0] = '\0';
}

/* ---- Programs that cannot be observed ---- */

/* `name` is a copy of the actor, signed in a special way. */
static void check_signed(const char *name, const char *gap) {
    char path[PATH_MAX], want[2 * PATH_MAX];
    snprintf(path, sizeof path, "%s/%s", programs, name);
    if (access(path, X_OK) != 0) {
        printf("%s was not built\n", name);
        return;
    }
    RUN(path, "touch", "x");
    if (gap) {
        snprintf(want, sizeof want,
                 "1 start 0 BIN/%s | BIN/%s touch x\n"
                 "1 gap %s BIN/%s\n"
                 "1 exit 0\n",
                 name, name, gap, name);
    } else {
        snprintf(want, sizeof want,
                 "1 start 0 BIN/%s | BIN/%s touch x\n"
                 "1 write ok x\n"
                 "1 exit 0\n",
                 name, name);
    }
    expect(STARTS | FILES | GAPS, want);
}

static void test_signed(void) {
    const char *all = "protected files,net,children";
    check_signed("actor", NULL);
    check_signed("actor-runtime", all);
    check_signed("actor-library-validation", all);
    check_signed("actor-restrict", all);
    check_signed("actor-setuid", all);
    check_signed("actor-entitled", NULL);
}

/* False if this program was not built or does not run on this machine. */
static bool can_run(const char *name, char path[PATH_MAX]) {
    snprintf(path, PATH_MAX, "%s/%s", programs, name);
    if (access(path, X_OK) != 0) return false;
    const char *command[] = {path, "exit", "0", NULL};
    prepare_directory();
    return finish(start(command, "plain.out", "plain.err")) == 0;
}

static void test_arm64e(void) {
    char path[PATH_MAX];
    if (!can_run("actor-arm64e", path)) skip("arm64e programs do not run here");
    check_signed("actor-arm64e", NULL);
    RUN(path, "open");
    expect_count(1, "1 read missing nodir/x");
    expect_count(1, "1 write ok dir/made.txt");
    RUN(path, "list");
    expect_count(3, "1 list ok dir");
    RUN(path, "exec");
    expect_count(1, "4 write ok three");
}

/* They are not observed, but they run as usual, and of a universal program the other half is. */
static void test_intel(void) {
    char path[PATH_MAX];
    if (!can_run("actor-intel", path)) skip("programs for Intel processors do not run here");
    check_signed("actor-intel", "arch files,net,children");
    check_signed("actor-universal", NULL);
    snprintf(path, sizeof path, "%s/actor-universal", programs);
    RUN(actor, "spawn-intel", path);
    expect_count(1, "2 gap inject files,net,children BIN/actor-universal");
    expect_count(0, "2 write ok one");

    /* In a terminal under Rosetta macOS prefers that half, and so do the programs started there. */
    const char *command[] = {"/usr/bin/arch", "-x86_64", "/bin/sh", "-c", "exec \"$@\"", "sh",
                             "/bin/sh", "-c", "\"$0\" touch one; exit 3", path, NULL};
    const char *observed[20];
    size_t n = 0;
    for (size_t i = 0; i < 6; i++) observed[n++] = command[i];
    observed[n++] = observe;
    observed[n++] = library_dir;
    observed[n++] = session_dir;
    observed[n++] = record_path;
    for (size_t i = 6; command[i]; i++) observed[n++] = command[i];
    observed[n] = NULL;
    run_plain(command);
    prepare_directory();
    check_observed(finish(start(observed, "observed.out", "observed.err")));
    expect_count(1, "2 gap inject files,net,children BIN/actor-universal");
    expect_count(1, "1 exit 3");
}

/* The library should have loaded, and nothing else says that it did not. */
static void test_never_ran(void) {
    RUN(actor, "never-ran");
    expect(STARTS | FILES | GAPS, "1 start 0 BIN/actor | BIN/actor never-ran\n"
                                  "2 start 1 BIN/actor | actor touch one\n"
                                  "2 gap inject files,net,children BIN/actor\n"
                                  "2 killed SIGKILL\n"
                                  "1 exit 0\n");
}

/* ---- Trouble ---- */

static void test_sandbox(void) {
    RUN(actor, "sandbox");
    expect(STARTS | GAPS, "1 start 0 BIN/actor | BIN/actor sandbox\n"
                          "2 start 1 BIN/actor | actor exit 5\n"
                          "2 gap inject files,net,children BIN/actor\n"
                          "2 exit 5\n"
                          "1 exit 0\n");
}

static void test_close_all(void) {
    RUN(actor, "close-all");
    expect_count(200, "1 write ok noise");
}

static void test_threads(void) {
    RUN(actor, "threads");
    for (int i = 0; i < 8; i++) {
        char line[100];
        snprintf(line, sizeof line, "1 probe missing thread-%d", i);
        expect_count(4000, line);
    }
    for (int i = 2; i < 7; i++) {
        char line[100];
        snprintf(line, sizeof line, "%d write ok forked", i);
        expect_count(1, line);
        snprintf(line, sizeof line, "%d exit 0", i);
        expect_count(1, line);
    }
    char *gaps = all_events(GAPS);
    if (*gaps) fail("unexpected gaps:\n%s", gaps);
    free(gaps);
}

/* Nobody can say what became of the calls in progress. The record has to admit that. */
static void test_end_busy(void) {
    RUN(actor, "end-busy", "exit");
    expect(STARTS | FILES | GAPS, "1 start 0 BIN/actor | BIN/actor end-busy exit\n"
                                  "1 write ok fifo\n"
                                  "1 gap dropped files BIN/actor\n"
                                  "1 gap dropped files BIN/actor\n"
                                  "1 write ok other\n"
                                  "1 exit 0\n");
    RUN(actor, "end-busy", "kill");
    expect_count(2, "1 gap dropped files BIN/actor");
    expect_count(1, "1 killed SIGKILL");
}

/* A child that was killed and that nobody has waited for. */
static void test_kill_unnoticed(void) {
    RUN(actor, "kill-unnoticed", "child");
    expect(STARTS | GAPS, "1 start 0 BIN/actor | BIN/actor kill-unnoticed child\n"
                          "2 start 1 BIN/actor | actor wait-for-signal\n"
                          "2 killed SIGKILL\n"
                          "1 exit 0\n");
    RUN(actor, "kill-unnoticed", "grandchild");
    expect(STARTS | GAPS, "1 start 0 BIN/actor | BIN/actor kill-unnoticed grandchild\n"
                          "2 start 1 BIN/actor | actor start-and-leave\n"
                          "3 start 2 BIN/actor | actor wait-for-signal\n"
                          "2 exit 0\n"
                          "3 killed SIGKILL\n"
                          "1 exit 0\n");
    /* Its parent was killed as well and could not tell. */
    RUN(actor, "kill-unnoticed", "both");
    expect(STARTS | GAPS, "1 start 0 BIN/actor | BIN/actor kill-unnoticed both\n"
                          "2 start 1 BIN/actor | actor start-and-stay\n"
                          "3 start 2 BIN/actor | actor wait-for-signal\n"
                          "3 gap dropped files,net,children BIN/actor\n"
                          "2 killed SIGKILL\n"
                          "1 exit 0\n");
}

static void test_no_descriptors(void) {
    RUN(actor, "no-descriptors");
    expect(GAPS, "1 gap dropped files,net,children BIN/actor\n");
}

/* The system ends a program that makes a file bigger than its limit. */
static void test_file_limit(void) {
    file_limit = 50 * 1024;
    RUN(actor, "exit", "4");
    expect(STARTS | GAPS, "1 start 0 BIN/actor | BIN/actor exit 4\n"
                          "1 exit 4\n"
                          "1 gap dropped files,net,children BIN/actor\n");
    RUN("/bin/sh", "-c", "exit 4");
    expect(STARTS | GAPS, "1 start 0 /bin/sh | /bin/sh -c exit 4\n"
                          "1 gap protected files,net,children /bin/sh\n"
                          "1 exit 4\n");
    file_limit = 0;

    /* The command sets a limit for what it starts. */
    RUN("/bin/sh", "-c",
        "ulimit -f 1; \"$ACTOR\" touch x; /bin/bash -c 'echo $?; exit 3'; echo $?");
    expect_count(1, "2 start 1 BIN/actor | BIN/actor touch x");
    expect_count(1, "2 gap dropped files,net,children BIN/actor");
    expect_count(1, "3 gap dropped files,net,children /bin/bash");
    expect_count(1, "3 exit 3");
}

/* Threads can have very small stacks, and the program needs some of that itself. */
static void test_small_stack(void) {
    static const char *const names[] = {"actor", "actor-arm64e"};
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
        char path[PATH_MAX];
        snprintf(path, sizeof path, "%s/%s", programs, names[i]);
        const char *command[] = {path, "exit", "0", NULL};
        prepare_directory();
        if (access(path, X_OK) != 0) continue;
        if (finish(start(command, "plain.out", "plain.err")) != 0) continue;
        RUN(path, "small-stack");
        expect_count(1, "1 rename ok a/b -> a/c");
        expect_count(1, "2 start 1 /bin/sh | sh -c exit 3");
        expect_count(1, "3 start 1 /bin/sh | /bin/sh ./inner.sh x [dir/inner.sh]");
    }
}

static void expect_waiting_copy_gone(void) {
    char *text = read_file(run_dir, "waiting");
    pid_t pid = atoi(text);
    free(text);
    if (pid <= 1) fail("no copy was waiting");
    for (int i = 0; pid > 1 && kill(pid, 0) == 0; i++) {
        if (i == 200) {
            fail("the copy still waits");
            return;
        }
        usleep(10000);
    }
}

/* One copy waits, so that the system stays prepared for the others, but never without Runtell. */
static void test_waiting_copy(void) {
    const char *command[] = {
        "/bin/sh", "-c", "for i in 1 2 3 4 5 6 7 8 9; do sleep 0.1; "
        "/usr/bin/pgrep -P $PPID -x bash | /usr/bin/grep -vx $$ > found && break; done; "
        "mv found waiting; until [ -e go ]; do sleep 0.05; done", NULL};
    for (int killed = 0; killed < 2; killed++) {
        prepare_directory();
        pid_t pid = start_observed(command);
        wait_for_file("waiting");
        if (killed) kill(pid, SIGKILL);
        write_file(run_dir, "go", "", 0644);
        finish(pid);
        expect_waiting_copy_gone();
    }
}

/* Programs in the background go on after Runtell has cleaned up. */
static void test_outlive(void) {
    char insert[PATH_MAX + 100], session[PATH_MAX + 100];
    prepare_directory();
    snprintf(insert, sizeof insert, "%s/runtell-observe.dylib", library_dir);
    snprintf(session, sizeof session, "1:1:%s", session_dir);
    setenv("DYLD_INSERT_LIBRARIES", insert, 1);
    setenv("DYLD_RUNTELL", session, 1);
    const char *command[] = {actor, "outlive", NULL};
    pid_t pid = start(command, "observed.out", "observed.err");
    unsetenv("DYLD_INSERT_LIBRARIES");
    unsetenv("DYLD_RUNTELL");
    wait_for_file("ready");
    clear_directory(session_dir);
    write_file(run_dir, "go", "", 0644);
    int status = finish(pid);
    char *out = read_file(work, "observed.out");
    if (status != 0 || !strstr(out, "outlived")) fail("status %x, output: %s", status, out);
    if (strstr(out, "DYLD")) fail("variables of an ended run are still passed on: %s", out);
    free(out);
}

static void test_background(void) {
    prepare_directory();
    const char *command[] = {actor, "background", NULL};
    if (finish(start_observed(command)) != 0) fail("observe failed");
    read_record();
    expect(GAPS, "2 gap running files,net,children BIN/actor\n");

    /* Also if it could not be observed in the first place. */
    prepare_directory();
    const char *text[] = {"/bin/sh", "-c", "sleep 1 >/dev/null 2>&1 & exit 0", NULL};
    if (finish(start_observed(text)) != 0) fail("observe failed");
    read_record();
    expect_count(1, "2 start 1 /bin/sleep | sleep 1");
    expect_count(1, "2 gap running files,net,children /bin/sleep");
}

/* A shell in the background goes on when its file and the session are gone. */
static void test_background_shell(void) {
    prepare_directory();
    const char *command[] = {"/bin/sh", "-c",
                             "(exec >/dev/null 2>&1; while [ ! -e go ]; do sleep 0.05; done; "
                             "/bin/sh -c '/usr/bin/env > variables'; echo $? > done) & exit 0",
                             NULL};
    if (finish(start_observed(command)) != 0) fail("observe failed");
    clear_directory(session_dir);
    write_file(run_dir, "go", "", 0644);
    wait_for_file("done");
    usleep(50000);
    char *code = read_file(run_dir, "done"), *variables = read_file(run_dir, "variables");
    if (strcmp(code, "0\n") != 0) fail("the shell got into trouble: %s", code);
    if (strstr(variables, "DYLD") || !strstr(variables, "PATH=")) fail("got: %s", variables);
    free(code);
    free(variables);
}

/* For failures on machines that nobody can look at later. */
static void show_session(void) {
    char *out = read_file(work, "observed.out");
    fprintf(stderr, "--- output\n%s--- session\n", out);
    free(out);
    DIR *d = opendir(session_dir);
    if (!d) fprintf(stderr, "%s\n", strerror(errno));
    struct dirent *entry;
    while (d && (entry = readdir(d))) {
        struct stat st;
        uint32_t used = 0;
        if (fstatat(dirfd(d), entry->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
        int fd = openat(dirfd(d), entry->d_name, O_RDONLY);
        if (fd >= 0 && S_ISREG(st.st_mode)) pread(fd, &used, sizeof used, 0);
        if (fd >= 0) close(fd);
        fprintf(stderr, "%o %lld %u %s\n", st.st_mode, (long long)st.st_size, used,
                entry->d_name);
    }
    if (d) closedir(d);
}

/*
 * Runtell was killed. What it has started goes on, and nobody answers any more. The next
 * run of Runtell deletes the session.
 */
static void test_killed(void) {
    const char *command[] = {actor, "leftover", NULL};
    prepare_directory();
    pid_t pid = start_observed(command);
    wait_for_file("ready");
    kill(pid, SIGKILL);
    finish(pid);
    write_file(run_dir, "go-1", "", 0644);
    wait_for_file("done-1");
    clear_directory(session_dir);
    write_file(run_dir, "go-2", "", 0644);
    wait_for_file("done-2");
    for (int i = 1; i <= 2; i++) {
        char name[20];
        snprintf(name, sizeof name, "done-%d", i);
        char *text = read_file(run_dir, name);
        if (strcmp(text, "code 5, soon 1\n") != 0) fail("%s: %s", name, text);
        free(text);
    }
}

/* The same if Runtell is only stopped: nobody waits long, and only once for each shell. */
static void test_stopped(void) {
    const char *command[] = {actor, "leftover", NULL};
    prepare_directory();
    pid_t pid = start_observed(command);
    wait_for_file("ready");
    kill(pid, SIGSTOP);
    write_file(run_dir, "go-1", "", 0644);
    wait_for_file("done-1");
    char noted[PATH_MAX];
    snprintf(noted, sizeof noted, "%s/copies/bash.failed", session_dir);
    if (access(noted, F_OK) != 0) fail("the next shell will wait again");
    write_file(run_dir, "go-2", "", 0644);
    wait_for_file("done-2");
    kill(pid, SIGCONT);
    if (finish(pid) != 0) fail("observe failed");
    for (int i = 1; i <= 2; i++) {
        char name[20];
        snprintf(name, sizeof name, "done-%d", i);
        char *text = read_file(run_dir, name);
        if (strcmp(text, "code 5, soon 1\n") != 0) fail("%s: %s", name, text);
        free(text);
    }
    read_record();
    expect(GAPS, "2 gap protected files,net,children /bin/sh\n"
                 "3 gap protected files,net,children /bin/sh\n");
}

/* Once the command has started, nothing may keep Runtell from telling how it ended. */
static void test_wrecked_session(void) {
    prepare_directory();
    const char *command[] = {actor, "wreck", session_dir, NULL};
    if (finish(start_observed(command)) != 0) fail("observe failed");
    read_record();
    if (record.code != 7) fail("the command ended with 7, not %d", (int)record.code);
    expect(GAPS, "1 gap dropped files,net,env,children -\n");
    if (failures) show_session();
}

/* Every signal arrives once, whether it was sent to everybody or to Runtell alone. */
static void test_signals(void) {
    static const int numbers[] = {SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGUSR1, SIGUSR2};
    for (size_t i = 0; i < 2 * sizeof numbers / sizeof *numbers; i++) {
        int number = numbers[i / 2];
        bool group = i % 2;
        char text[24];
        snprintf(text, sizeof text, "%d", number);
        const char *command[] = {actor, "count-signal", text, NULL};
        prepare_directory();
        pid_t pid = start_observed(command);
        wait_for_file("ready");
        kill(group ? -pid : pid, number);
        if (finish(pid) != 0) fail("Runtell did not survive signal %d", number);
        read_record();
        if (record.code != 1) {
            fail("signal %d to %s arrived %d times", number, group ? "the group" : "Runtell",
                 (int)record.code);
        }
    }

    /* Without a handler it ends the command. */
    const char *command[] = {actor, "wait-for-signal", NULL};
    prepare_directory();
    pid_t pid = start_observed(command);
    wait_for_file("ready");
    kill(pid, SIGTERM);
    if (finish(pid) != 0) fail("Runtell did not survive SIGTERM");
    read_record();
    expect(STARTS, "1 start 0 BIN/actor | BIN/actor wait-for-signal\n1 killed SIGTERM\n");
}

/* Scripts look like this whether they are already running. pgrep leaves out its parents. */
static void test_alone(void) {
    RUN("/bin/sh", "-c", "/usr/bin/pgrep -f 'only-on[c]e'; echo $?", "only-once");
}

/* Ctrl+Z, then fg. */
static void test_stop(void) {
    char number[24];
    int status = 0;
    snprintf(number, sizeof number, "%d", SIGTERM);
    const char *command[] = {actor, "count-signal", number, NULL};
    prepare_directory();
    pid_t pid = start_observed(command);
    wait_for_file("ready");
    kill(-pid, SIGTSTP);
    if (waitpid(pid, &status, WUNTRACED) != pid || !WIFSTOPPED(status)) {
        fail("Runtell has not stopped: %x", status);
        return;
    }
    kill(-pid, SIGCONT);
    kill(-pid, SIGTERM);
    if (finish(pid) != 0) fail("Runtell has not finished");
    read_record();
    if (record.code != 1) fail("SIGTERM arrived %d times", (int)record.code);
}

/* A real Ctrl+C must reach the command once, not twice. */
static void test_terminal(void) {
    int master, status;
    prepare_directory();
    pid_t pid = forkpty(&master, NULL, NULL, NULL);
    if (pid < 0) skip("there are no pseudo-terminals here");
    if (pid == 0) {
        if (chdir(run_dir) != 0) _exit(1);
        execl(observe, observe, library_dir, session_dir, record_path, actor, "count-signal",
              "2", (char *)NULL);
        _exit(1);
    }
    wait_for_file("ready");
    if (write(master, "\003", 1) != 1) fail("cannot write to the terminal");
    /* The last process does not end before its output has been read. */
    char echoed[100];
    while (read(master, echoed, sizeof echoed) > 0) continue;
    status = finish(pid);
    close(master);
    if (status != 0) fail("Runtell did not survive Ctrl+C: %x", status);
    read_record();
    if (record.code != 1) fail("SIGINT arrived %d times", (int)record.code);
}

/* ---- Real programs ---- */

/* The command must be visible or the record must admit that it is not. */
static void check_seen(const char *program) {
    char *gaps = all_events(GAPS);
    size_t files = 0;
    for (size_t i = 0; i < record.count; i++) files += record.events[i].type == RT_EVENT_FILE;
    printf("%s: %zu events, %zu about files\n%s", program, record.count, files, gaps);
    if (files < 10 && !*gaps) fail("%s: neither events nor a gap", program);
    free(gaps);
}

static void test_npm(void) {
    if (!installed("npm")) skip("npm is not installed");
    setenv("npm_config_update_notifier", "false", 1);
    script("package.json",
           "{\"name\":\"x\",\"version\":\"1.0.0\",\"scripts\":{"
           "\"build\":\"node -e \\\"require('fs').writeFileSync('made','')\\\" && exit 6\"}}");
    RUN("npm", "--version");
    check_seen("npm --version");
    RUN("npm", "run", "build");
    check_seen("npm run build");
    if (count_events("2 write ok made") + count_events("3 write ok made") != 1) {
        char *starts = all_events(STARTS | GAPS);
        fail("the script's file is missing:\n%s", starts);
        free(starts);
    }
    extra_name[0] = '\0';
}

static void test_git(void) {
    if (!installed("git")) skip("git is not installed");
    setenv("GIT_CONFIG_GLOBAL", "/dev/null", 1);
    RUN("git", "init", "-q", ".");
    check_seen("git init");
    RUN("git", "status");
    check_seen("git status");
}

static void test_python(void) {
    if (!installed("python3")) skip("python3 is not installed");
    RUN("python3", "-c", "import json, subprocess; print(open('input.txt').read()); "
                         "print(subprocess.run(['/bin/echo', 'x']).returncode)");
    check_seen("python3");
}

/* ---- */

const test tests[] = {
    {"open", test_open},
    {"probe", test_probe},
    {"list", test_list},
    {"change", test_change},
    {"copy", test_copy},
    {"existed", test_existed},
    {"every-call", test_every_call},
    {"newer-calls", test_newer_calls},
    {"syscall", test_syscall},
    {"deep", test_deep},
    {"load", test_load},
    {"load-missing", test_load_missing},
    {"descriptors", test_descriptors},
    {"bind", test_bind},
    {"spawn", test_spawn},
    {"spawn-open", test_spawn_open},
    {"exec", test_exec},
    {"fork", test_fork},
    {"shell-functions", test_shell_functions},
    {"failures", test_failures},
    {"sh", test_sh},
    {"no-copies", test_no_copies},
    {"kept-copies", test_kept_copies},
    {"waiting-copy", test_waiting_copy},
    {"file-tools", test_file_tools},
    {"file-tools-same", test_file_tools_same},
    {"developer-tools", test_developer_tools},
    {"developer-tools-same", test_developer_tools_same},
    {"sh-same", test_sh_same},
    {"bash-same", test_bash_same},
    {"zsh-same", test_zsh_same},
    {"dash-same", test_dash_same},
    {"ksh-same", test_ksh_same},
    {"scripts-same", test_scripts_same},
    {"startup-files", test_startup_files},
    {"shell-options", test_shell_options},
    {"signal-to-shell", test_signal_to_shell},
    {"env", test_env},
    {"signed", test_signed},
    {"arm64e", test_arm64e},
    {"intel", test_intel},
    {"never-ran", test_never_ran},
    {"sandbox", test_sandbox},
    {"close-all", test_close_all},
    {"threads", test_threads},
    {"end-busy", test_end_busy},
    {"kill-unnoticed", test_kill_unnoticed},
    {"no-descriptors", test_no_descriptors},
    {"file-limit", test_file_limit},
    {"small-stack", test_small_stack},
    {"outlive", test_outlive},
    {"background", test_background},
    {"background-shell", test_background_shell},
    {"wrecked-session", test_wrecked_session},
    {"killed", test_killed},
    {"stopped", test_stopped},
    {"signals", test_signals},
    {"alone", test_alone},
    {"stop", test_stop},
    {"terminal", test_terminal},
    {"npm", test_npm},
    {"git", test_git},
    {"python", test_python},
    {NULL, NULL},
};
