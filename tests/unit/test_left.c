/*
 * Kills Runtell so that it cannot clean up, and looks what the next run does with the files:
 * it must delete those of dead runs and nothing else.
 *
 * usage: test_left <runtell> <command> <empty directory>
 */
#include "check.h"

#include <stdbool.h>
#include <stdlib.h>

#define LOCK_TEXT "This directory belongs to a Runtell that is running."

static const char *runtell;
static const char *command;
static char temporary[2048];
static char started[2048]; /* the command makes this file */

static bool exists(const char *path);
static void wait_a_moment(void);

/* `name` is relative to the temporary directory. */
static const char *in_temporary(const char *name) {
    static char paths[4][4096];
    static int next;
    char *path = paths[next = (next + 1) % 4];
    snprintf(path, sizeof paths[0], "%s/%s", temporary, name);
    return path;
}

#ifdef _WIN32

#include <windows.h>
#include <sddl.h>

#define END_OF_LINE "\r\n"
#define LEFT "runtell-1a2b-3c4d" /* names a real run could have */
#define LEFT_NUMBERED "runtell-1a2b-%x"
#define NO_LOCK "runtell-1-1"
#define OTHER_LOCK "runtell-1-2"
#define PLAIN_FILE "runtell-1-3"

typedef struct run {
    HANDLE process;
    HANDLE job; /* also the command, which outlives Runtell */
} run;

static bool exists(const char *path) {
    return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
}

static void wait_a_moment(void) {
    Sleep(10);
}

/* Owned by the user, as Runtell makes them. What an administrator makes is not by default. */
static void make_directory(const char *path) {
    union {
        TOKEN_USER user;
        char space[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    } user;
    char rules[512];
    char *sid = NULL;
    HANDLE token;
    DWORD size;
    SECURITY_ATTRIBUTES attributes = {sizeof attributes, NULL, FALSE};
    CHECK(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token));
    CHECK(GetTokenInformation(token, TokenUser, &user, sizeof user, &size));
    CloseHandle(token);
    CHECK(ConvertSidToStringSidA(user.user.User.Sid, &sid));
    snprintf(rules, sizeof rules, "O:%sD:(A;OICI;FA;;;%s)", sid, sid);
    CHECK(ConvertStringSecurityDescriptorToSecurityDescriptorA(
        rules, SDDL_REVISION_1, &attributes.lpSecurityDescriptor, NULL));
    CHECK(CreateDirectoryA(path, &attributes));
    LocalFree(attributes.lpSecurityDescriptor);
    LocalFree(sid);
}

/* Works only for an administrator. */
static bool give_away(const char *path) {
    char line[4200];
    snprintf(line, sizeof line, "icacls \"%s\" /setowner *S-1-5-32-544 >NUL 2>&1", path);
    return system(line) == 0;
}

static run start(const char *what, const char *argument) {
    char line[8192];
    STARTUPINFOA startup = {sizeof startup};
    PROCESS_INFORMATION process;
    run r = {NULL, CreateJobObjectA(NULL, NULL)};
    snprintf(line, sizeof line, "\"%s\" \"%s\" %s \"%s\"", runtell, command, what, argument);
    if (!r.job || !CreateProcessA(NULL, line, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL,
                                  &startup, &process)) {
        fprintf(stderr, "cannot start runtell\n");
        exit(1);
    }
    CHECK(AssignProcessToJobObject(r.job, process.hProcess));
    ResumeThread(process.hThread);
    CloseHandle(process.hThread);
    r.process = process.hProcess;
    return r;
}

static int wait_for(run *r) {
    DWORD code = 1;
    WaitForSingleObject(r->process, 20000);
    GetExitCodeProcess(r->process, &code);
    return (int)code;
}

static void kill_runtell(run *r) {
    TerminateProcess(r->process, 1);
    wait_for(r);
}

static void end_all(run *r) {
    TerminateJobObject(r->job, 1);
    CloseHandle(r->process);
    CloseHandle(r->job);
}

static int count_entries(void) {
    WIN32_FIND_DATAA found;
    int count = 0;
    HANDLE h = FindFirstFileA(in_temporary("*"), &found);
    if (h == INVALID_HANDLE_VALUE) return -1;
    do count++;
    while (FindNextFileA(h, &found));
    FindClose(h);
    return count - 2;
}

static void set_temporary(void) {
    SetEnvironmentVariableA("TMP", temporary);
    SetEnvironmentVariableA("TEMP", temporary);
}

#else

#include <dirent.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define END_OF_LINE "\n"
#define LEFT "runtell-aB3dE6"
#define LEFT_NUMBERED "runtell-left%02d"
#define NO_LOCK "runtell-aaaaaa"
#define OTHER_LOCK "runtell-bbbbbb"
#define PLAIN_FILE "runtell-cccccc"

typedef struct run {
    pid_t process; /* and its process group */
} run;

static bool exists(const char *path) {
    struct stat info;
    return lstat(path, &info) == 0;
}

static void wait_a_moment(void) {
    usleep(10000);
}

static void make_directory(const char *path) {
    CHECK(mkdir(path, 0700) == 0);
}

static run start(const char *what, const char *argument) {
    run r = {fork()};
    if (r.process == 0) {
        setpgid(0, 0);
        if (!freopen("/dev/null", "w", stderr)) _exit(1);
        execl(runtell, runtell, command, what, argument, (char *)NULL);
        _exit(1);
    }
    setpgid(r.process, r.process);
    return r;
}

static int wait_for(run *r) {
    int status = 0;
    waitpid(r->process, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static void kill_runtell(run *r) {
    kill(r->process, SIGKILL);
    wait_for(r);
}

static void end_all(run *r) {
    kill(-r->process, SIGKILL);
    waitpid(r->process, NULL, 0);
}

static int count_entries(void) {
    DIR *d = opendir(temporary);
    int count = 0;
    if (!d) return -1;
    while (readdir(d)) count++;
    closedir(d);
    return count - 2;
}

static void set_temporary(void) {
    setenv("TMPDIR", temporary, 1);
}

#endif

static void make_file(const char *path, const char *contents) {
    FILE *f = fopen(path, "wb");
    if (!f || fputs(contents, f) < 0 || fclose(f) != 0) {
        perror(path);
        exit(1);
    }
}

/* What a run leaves when it is killed, only that it is not one. */
static void make_session(const char *name, const char *lock) {
    char path[4096];
    make_directory(in_temporary(name));
    snprintf(path, sizeof path, "%s/session", in_temporary(name));
    make_directory(path);
    snprintf(path, sizeof path, "%s/session/keep", in_temporary(name));
    make_file(path, "x");
    snprintf(path, sizeof path, "%s/runtell.lock", in_temporary(name));
    if (lock) make_file(path, lock);
}

static bool is_whole(const char *name) {
    char path[4096];
    snprintf(path, sizeof path, "%s/session/keep", in_temporary(name));
    return exists(path);
}

static run start_waiting(void) {
    remove(started);
    run r = start("wait", started);
    for (int i = 0; i < 1000 && !exists(started); i++) wait_a_moment();
    CHECK(exists(started));
    return r;
}

static void run_once(void) {
    run r = start("exit", "0");
    CHECK(wait_for(&r) == 0);
    end_all(&r);
}

static void test_killed_and_living(void) {
    CHECK(count_entries() == 0);
    run dead = start_waiting();
    kill_runtell(&dead);
    CHECK(count_entries() == 1);
    run living = start_waiting(); /* cleans up what the first one left */
    CHECK(count_entries() == 1);
    run_once();
    CHECK(count_entries() == 1);
    kill_runtell(&living);
    CHECK(count_entries() == 1);
    run_once();
    CHECK(count_entries() == 0);
    end_all(&living);
    end_all(&dead);
}

static void test_foreign(void) {
    make_session(LEFT, LOCK_TEXT END_OF_LINE); /* to see that the others are nearly right */
    make_session(NO_LOCK, NULL);
    make_session(OTHER_LOCK, "This directory belongs to a program that is running!" END_OF_LINE);
#ifdef _WIN32
    /* Somebody else's, here the administrators'. */
    make_session("runtell-1-4", LOCK_TEXT END_OF_LINE);
    bool foreign = give_away(in_temporary("runtell-1-4"));
#endif
    make_session("runtell-x", LOCK_TEXT END_OF_LINE);
    make_session("runtell-aB3dE67", LOCK_TEXT END_OF_LINE);
    make_session("other-aB3dE6", LOCK_TEXT END_OF_LINE);
    make_file(in_temporary(PLAIN_FILE), LOCK_TEXT END_OF_LINE);
#ifndef _WIN32
    make_session("elsewhere", LOCK_TEXT END_OF_LINE);
    CHECK(symlink("elsewhere", in_temporary("runtell-dddddd")) == 0);
    make_session("runtell-eeeeee", LOCK_TEXT END_OF_LINE); /* others can look into it */
    CHECK(chmod(in_temporary("runtell-eeeeee"), 0755) == 0);
    make_session("runtell-ffffff", NULL); /* the lock is a link or a pipe */
    CHECK(symlink("../elsewhere/runtell.lock", in_temporary("runtell-ffffff/runtell.lock")) == 0);
    make_session("runtell-gggggg", NULL);
    CHECK(mkfifo(in_temporary("runtell-gggggg/runtell.lock"), 0600) == 0);
#endif
    int before = count_entries();
    run_once();
    run_once();
    CHECK(!exists(in_temporary(LEFT)));
#ifdef _WIN32
    CHECK(is_whole("runtell-1-4") == foreign);
    if (!foreign) before--;
#endif
    CHECK(count_entries() == before - 1);
    CHECK(is_whole(NO_LOCK));
    CHECK(is_whole(OTHER_LOCK));
    CHECK(is_whole("runtell-x"));
    CHECK(is_whole("runtell-aB3dE67"));
    CHECK(is_whole("other-aB3dE6"));
#ifndef _WIN32
    CHECK(is_whole("elsewhere"));
    CHECK(is_whole("runtell-eeeeee"));
    CHECK(is_whole("runtell-ffffff"));
    CHECK(is_whole("runtell-gggggg"));
#endif
}

#ifndef _WIN32
/* A run in a directory that others can change must leave everything there alone. */
static void expect_untouched(void) {
    int before = count_entries();
    run_once();
    CHECK(is_whole(LEFT));
    CHECK(count_entries() == before);
}

static void test_unsafe(void) {
    char base[2048];
    snprintf(base, sizeof base, "%s", temporary);
    make_session(LEFT, LOCK_TEXT END_OF_LINE);
    CHECK(chmod(base, 0777) == 0);
    expect_untouched();

    /* The same for the directory above it. */
    CHECK(chmod(base, 0700) == 0);
    CHECK(strlen(base) + strlen("/inner") < sizeof temporary);
    strcat(temporary, "/inner");
    make_directory(temporary);
    set_temporary();
    make_session(LEFT, LOCK_TEXT END_OF_LINE);
    CHECK(chmod(base, 0777) == 0);
    expect_untouched();
    CHECK(chmod(base, 0700) == 0);

    /* After `su` or `sudo -E` it can be the directory of somebody else. */
    if (geteuid() == 0) {
        CHECK(chown(temporary, 12345, 12345) == 0);
        expect_untouched();
        CHECK(chown(temporary, 0, 0) == 0);
    }

    /* Like /tmp: others can only add files. */
    CHECK(chmod(base, 01777) == 0);
    run_once();
    CHECK(count_entries() == 0);
    CHECK(rmdir(temporary) == 0);
    snprintf(temporary, sizeof temporary, "%s", base);
    set_temporary();
    run_once();
    CHECK(!exists(in_temporary(LEFT)));
    CHECK(chmod(base, 0700) == 0);
}
#endif

/* Many start at once and all want to clean up the same. */
static void test_crowd(void) {
    enum { RUNS = 16, SESSIONS = 20 };
    run runs[RUNS];
    int before = count_entries();
    for (int i = 0; i < SESSIONS; i++) {
        char name[32];
        snprintf(name, sizeof name, LEFT_NUMBERED, i);
        make_session(name, LOCK_TEXT END_OF_LINE);
    }
    for (int i = 0; i < RUNS; i++) runs[i] = start("exit", "0");
    for (int i = 0; i < RUNS; i++) {
        CHECK(wait_for(&runs[i]) == 0);
        end_all(&runs[i]);
    }
    /* On a slow machine the time for cleaning is over before everything is gone. */
    for (int i = 0; i < 20 && count_entries() != before; i++) run_once();
    CHECK(count_entries() == before);
}

int main(int argc, char **argv) {
    if (argc != 4) {
        fprintf(stderr, "usage: test_left <runtell> <command> <empty directory>\n");
        return 2;
    }
    runtell = argv[1];
    command = argv[2];
    snprintf(temporary, sizeof temporary, "%s/tmp", argv[3]);
    snprintf(started, sizeof started, "%s/started", argv[3]);
    make_directory(temporary);
    set_temporary();
    test_killed_and_living();
    test_foreign();
    test_crowd();
#ifndef _WIN32
    test_unsafe();
#endif
    return failures ? 1 : 0;
}
