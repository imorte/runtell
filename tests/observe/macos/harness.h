/*
 * Runs commands with and without the observer in the same fresh directory, compares
 * what they print and return, and checks the recorded events.
 *
 * usage: <test program> <observe> <library dir> <programs dir> <work dir> <test>
 *
 * Events are compared as text, one per line:
 *
 *   1 start 0 BIN/actor | actor touch one
 *   1 write ok one
 *   1 gap protected files,net /bin/sh
 *   1 exit 0
 *   1 connect refused tcp 127.0.0.1 1
 *   1 env NODE_ENV=test
 *
 * Processes are numbered in order of appearance. Files outside of the directory and
 * of the programs are left out. After a script's interpreter and arguments comes the path of
 * the script in brackets. Some tests also look whether a file was there before, which adds
 * " (new)" or " (old)". Ports that the system has chosen are PORT.
 */
#ifndef RUNTELL_TEST_MACOS_HARNESS_H
#define RUNTELL_TEST_MACOS_HARNESS_H

#include "runtell/record.h"

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <sys/resource.h>
#include <sys/types.h>

/* Every test program has this list; it ends with a name that is NULL. */
typedef struct test {
    const char *name;
    void (*run)(void);
} test;
extern const test tests[];

extern const char *observe, *library_dir, *programs;
extern char work[PATH_MAX]; /* new for every test, with the next three in it */
void use_work(const char *name); /* another one below it, for several commands at once */
extern char home[PATH_MAX], run_dir[PATH_MAX], session_dir[PATH_MAX];
extern char record_path[PATH_MAX], actor[PATH_MAX];
extern int failures;

/* What the next runs find. */
extern char extra_name[100], extra_text[2000]; /* one more file, executable */
void script(const char *name, const char *text); /* sets both */
extern bool no_copies;    /* as if copies of system tools did not work here */
extern rlim_t file_limit; /* 0 for none */

void fail(const char *format, ...) __attribute__((format(printf, 1, 2)));
void die(const char *what) __attribute__((noreturn));
void skip(const char *why) __attribute__((noreturn));

bool installed(const char *name); /* only for tests that keep PATH, see main */

void write_file(const char *directory, const char *name, const char *text, mode_t mode);
char *read_file(const char *directory, const char *name); /* up to a limit; to be freed */
void clear_directory(const char *path);
void prepare_directory(void);
void wait_for_file(const char *name); /* in the directory of the command, for a while */

/* The heart of it: nothing may change when we watch. Leaves the events in `record`. */
#define RUN(...) run_both((const char *const[]){__VA_ARGS__, NULL})
void run_both(const char *const *command);
void run_plain(const char *const *command); /* the first half */
void run_observed(const char *const *command); /* the second, any number of times */
void check_observed(int status); /* its end, for a command that was started with start_observed */
void compare_outputs(void);
extern bool ignore_process_ids; /* in messages of shells */
extern rt_record record;

/* One by one, for tests that do something while the command runs. */
pid_t start(const char *const *argv, const char *out, const char *err);
pid_t start_observed(const char *const *command);
int finish(pid_t pid);
void read_record(void);

/* Which events a test looks at. */
enum { STARTS = 1, FILES = 2, GAPS = 4, NET = 8, ENV = 16 };
extern bool show_existed;
char *all_events(unsigned what); /* to be freed */
void expect(unsigned what, const char *want);
size_t count_events(const char *line);
void expect_count(size_t want, const char *line);

#endif
