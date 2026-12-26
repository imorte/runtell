/* Running programs under the Windows observer and looking at the events. */
#ifndef RUN_H
#define RUN_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "runtell/record.h"
#include "text.h"

#include <stdbool.h>
#include <stdio.h>

#define COUNT(a) (sizeof(a) / sizeof *(a))
#define MOST_ARGUMENTS 32

extern const wchar_t *observe, *library_dir;
extern wchar_t probe64[MAX_PATH], probe32[MAX_PATH];
extern wchar_t base[MAX_PATH]; /* the directory of the test */
extern wchar_t home[MAX_PATH]; /* where its commands run */
extern char home_utf8[MAX_PATH * 3];
extern const char *secret; /* if this is set, it must not be in any file of Runtell */
extern int failures;

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) {                                                                        \
            printf("%s:%d: failed: %s\n", __FILE__, __LINE__, #condition);                         \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

__declspec(noreturn) void die(const char *what);

/* ---- Files ---- */

const wchar_t *join(const wchar_t *directory, const wchar_t *name);
const wchar_t *in_home(const wchar_t *name);
void save(const wchar_t *name, const char *text); /* in `home` */
char *load(const wchar_t *path);
int remove_tree(const wchar_t *path); /* returns how much is left */

/* ---- Running ---- */

typedef struct outcome {
    DWORD tool_code; /* of `observe` itself: 0 if the command was started */
    char *output;
    rt_record record;
    double ms;
    int left; /* files that could not be deleted afterwards */
    unsigned long long disk; /* bytes that the session directory took in the end */
} outcome;

void quote(wchar_t *line, const wchar_t *text);
void quote_all(wchar_t *line, const wchar_t *const *argv);
DWORD run_line(wchar_t *line, const wchar_t *output, HANDLE token, double *ms);
outcome run_typed(HANDLE token, const wchar_t *command);
outcome run_as(HANDLE token, const wchar_t *const *argv);
outcome run_list(const wchar_t *first, ...);
#define RUN(...) run_list(__VA_ARGS__, NULL)
void release(outcome *o);

/* ---- Looking at events ---- */

void print_event(const rt_event *e);
void dump(const outcome *o, size_t most);
char *own_files(const outcome *o, bool once);
void compare_files(const outcome *o, bool once, const char *expected);
void check_files(const outcome *o, const char *expected);
size_t count_type(const outcome *o, rt_event_type type);
char *tree(const outcome *o);
void check_tree(const outcome *o, const char *expected);
size_t count_file(const outcome *o, rt_file_op op, rt_result result, const char *path);

/* ---- Tests in files of their own ---- */

void test_addresses(void);
void test_network(void);
void test_network32(void);
void test_programs(void);
void test_variables(void);
void test_scripts(void);
void test_secret(void);

#endif
