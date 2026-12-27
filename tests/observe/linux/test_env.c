/*
 * Variables, and the library in the programs: runs the scenes of env_actor.c under the
 * observer. usage: test_env <observe> <directory with the actors> <test>
 */
#include "harness.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define SECRET "correct-horse-battery-staple"

/* Runs a command with only these variables. */
static const char *const *variables;

static void use_variables(void) {
    clearenv();
    for (size_t i = 0; variables && variables[i]; i++) putenv((char *)variables[i]);
}

#define VARIABLES(...) ((const char *const[]){__VA_ARGS__, NULL})

static const char *const usual[] = {"TEST_SET=hidden value", "TEST_EMPTY=", "NODE_ENV=yes",
                                    "PATH=/usr/bin:/bin", NULL};

/* Some tests are made with several builds of the same actor. */
static const char *program = "env_actor";

static void run_scene(const char *const *with, const char *name, const char *more) {
    variables = with;
    int code = run(use_variables, COMMAND(actor, name, scene, more));
    if (code != 0) fail("observe returned %d", code);
    show();
    if (record.code != 0 || record.signal) {
        fail("%s ended with %d:\n%s", name, (int)record.code, out);
    }
}

/* `%s` stands for the name of the program. */
static void expect_with_name(const char *expected) {
    static char all[1 << 16];
    const char *name = strrchr(actor, '/') + 1;
    size_t n = 0;
    for (const char *p = expected; *p && n + 100 < sizeof all;) {
        if (strncmp(p, "%s", 2) == 0) {
            n += (size_t)snprintf(all + n, sizeof all - n, "%s", name);
            p += 2;
        } else {
            all[n++] = *p++;
        }
    }
    all[n] = '\0';
    if (strcmp(out, all) != 0) fail("expected:\n%s\ngot:\n%s", all, out);
}

/* ---- Looking up ---- */

static void test_asks(void) {
    use_actor(program);
    run_scene(usual, "asks", NULL);
    expect_with_name("1 start %s by 0: %s asks @ TEST_SET TEST_EMPTY NODE_ENV=yes\n"
                     "1 env TEST_SET=\n"
                     "1 env TEST_NOT unset\n"
                     "1 env TEST_ unset\n"
                     "1 env TEST_SE unset\n"
                     "1 env TEST_SET_NOT unset\n"
                     "1 env NODE_ENV=yes\n"
                     "1 env TEST_EMPTY=\n"
                     "1 env TEST_NOT=\n"
                     "1 env TEST_PUT=\n"
                     "1 env TEST_SET unset\n"
                     "1 env TEST_PUT unset\n"
                     "1 env TEST_EMPTY unset\n"
                     "1 exit 0\n");
}

static void test_env_threads(void) {
    use_actor("env_actor");
    run_scene(usual, "threads", NULL);
    if (count_lines("1 env TEST_SET=\n") != 1 || count_lines("1 env TEST_NOT unset\n") != 1 ||
        count_lines("\n") != 4) {
        fail("got:\n%s", out);
    }
    run(use_variables, COMMAND(actor, "races", scene));
    show();
    if (record.code == 77) printf("cannot be tested here: getenv while variables change\n");
    else expect_code(0, 0);
}

static void test_many_names(void) {
    use_actor("env_actor");
    run_scene(usual, "many", NULL);
    int found = count_lines("1 env TEST_");
    if (found < 500 || found > 1024) fail("%d names", found);
    for (int i = 0; i < 3000; i++) {
        char line[64];
        snprintf(line, sizeof line, "1 env TEST_%d unset\n", i);
        if (count_lines(line) > 1) fail("%s is there twice", line);
    }
}

static void test_own_getenv(void) {
    use_actor("own_actor");
    run_scene(usual, "own", NULL);
    if (count_lines("1 env TEST_OWN=\n") != 1 || count_lines("1 env TEST_SET=\n") != 1) {
        fail("got:\n%s", out);
    }
}

static void test_asking_forks(void) {
    use_actor("env_actor");
    run_scene(usual, "forks", NULL);
    expect_with_name("1 start %s by 0: %s forks @ TEST_SET TEST_EMPTY NODE_ENV=yes\n"
                     "1 env TEST_SET=\n"
                     "1 env TEST_NOT unset\n"
                     "2 start %s by 1: %s nothing . TEST_SET TEST_EMPTY NODE_ENV=yes\n"
                     "2 exit 0\n"
                     "3 start %s by 1: %s nothing . TEST_SET TEST_EMPTY NODE_ENV=yes\n"
                     "3 exit 0\n"
                     "4 start %s by 1: %s nothing . TEST_SET TEST_EMPTY NODE_ENV=yes\n"
                     "4 exit 0\n"
                     "1 exit 0\n");
}

/* ---- Passing on ---- */

static void test_levels(void) {
    static char lines[1 << 16];
    size_t n = 0;
    use_actor(program);
    run_scene(usual, "levels", NULL);
    /* A static program has no library, but everything else is the same. */
    for (const char *p = out, *end; *p; p = end) {
        end = strchr(p, '\n') + 1;
        const char *lookup = strstr(p, " env ");
        if (lookup && lookup < end) continue;
        memcpy(lines + n, p, (size_t)(end - p));
        n += (size_t)(end - p);
    }
    lines[n] = '\0';
    strcpy(out, lines);
    expect_with_name("1 start %s by 0: %s levels @ TEST_SET TEST_EMPTY NODE_ENV=yes\n"
                     "2 start %s by 1: env_actor nothing . TEST_SET TEST_EMPTY NODE_ENV=yes"
                     " TEST_MORE\n"
                     "2 exit 0\n"
                     "3 start %s by 1: env_actor second . NODE_ENV=other TEST_B\n"
                     "4 start %s by 3: env_actor nothing . NODE_ENV=other TEST_B\n"
                     "4 exit 0\n"
                     "3 exit 0\n"
                     "5 start %s by 1: env_actor nothing .\n"
                     "5 exit 0\n"
                     "1 start %s by 0: env_actor waits . NODE_ENV=other TEST_B\n"
                     "6 start %s by 1: %s levels @ TEST_SET TEST_EMPTY NODE_ENV=yes\n"
                     "6 probe missing @/x\n"
                     "6 exit 0\n"
                     "1 exit 0\n");
}

static void test_static_levels(void) {
    program = "env_actor_static";
    use_actor(program);
    if (access(actor, X_OK) != 0) skip("no static C library");
    test_levels();
}

/* The script is told, and so is what runs it. */
static void write_script(const char *name, const char *text) {
    char path[256];
    in_scene(path, sizeof path, name);
    FILE *f = fopen(path, "w");
    check(f != NULL, path);
    fputs(text, f);
    fclose(f);
    check(chmod(path, 0755) == 0, path);
}

static void test_scripts(void) {
    char path[256], line[600];
    in_scene(path, sizeof path, "outer");
    snprintf(line, sizeof line, "#!%s/inner x\n", scene);
    write_script("outer", line);
    write_script("inner", "#!/bin/sh\n[ $# = 3 ] || exit 1\n\"$(dirname \"$0\")/bare\"\n"
                          "(: >\"$2.x\")\n");
    write_script("bare", "exit 0\n");
    variables = usual;
    run(use_variables, COMMAND(path, "a"));
    show();
    expect_code(0, 0);
    /*
     * The first one is what the system was asked to run. The shell runs the last one by itself.
     * The process that it forks for its last line has the same script.
     */
    if (!strstr(out, " by 0: sh @/inner x @/outer a script @/outer TEST_SET") ||
        count_lines(" by 1: sh @/inner x @/outer a script @/outer\n") < 1 ||
        count_lines(" script @/bare") != 0) {
        fail("got:\n%s", out);
    }
}

/* ---- Secrets ---- */

static void look_for_secret(const char *path) {
    static char text[1 << 20];
    FILE *f = fopen(path, "rb");
    check(f != NULL, path);
    size_t n = fread(text, 1, sizeof text, f), size = strlen(SECRET);
    fclose(f);
    for (size_t i = 0; i + size <= n; i++) {
        if (memcmp(text + i, SECRET, size) == 0) fail("the secret is in %s", path);
    }
    if (n == sizeof text) fail("%s is too large for this test", path);
}

/* A tree of programs with a secret that all of them ask for. */
static void test_secret(void) {
    char path[512], files[512];
    use_actor("env_actor");
    variables = VARIABLES("TEST_SET=" SECRET, "TEST_PASSWORD=" SECRET, "NODE_ENV=yes",
                          "PATH=/usr/bin:/bin", "LD_PRELOAD=");
    snprintf(files, sizeof files, "ls -A '%s' >'%s/files'; for i in 1 2; do env >/dev/null; "
             "sh -c 'env | grep TEST_SET >/dev/null; exit 0'; done", session, scene);
    run(use_variables, COMMAND("sh", "-c", files));
    show();
    expect_code(0, 0);
    if (count_lines(" TEST_SET TEST_PASSWORD") < 5) fail("got:\n%s", out);
    look_for_secret(record_path);
    DIR *d = opendir(session);
    check(d != NULL, session);
    for (struct dirent *e; (e = readdir(d));) {
        if (e->d_name[0] == '.') continue;
        snprintf(path, sizeof path, "%s/%s", session, e->d_name);
        look_for_secret(path);
    }
    closedir(d);
    in_scene(path, sizeof path, "files");
    struct stat st;
    check(stat(path, &st) == 0, path);
    if (st.st_size) fail("the observer has made files");
}

/* ---- Not being noticed ---- */

static void test_clean(void) {
    char plugin[4200], preload[4300];
    snprintf(plugin, sizeof plugin, "%s/plugin.so", actors);
    snprintf(preload, sizeof preload, "LD_PRELOAD=%s", plugin);
    use_actor(program);
    run_scene(usual, "clean", NULL);
    if (count_lines("1 env ") != 0) fail("got:\n%s", out);
    run_scene(NULL, "clean", NULL); /* with no variables at all */
    /* A library of the user comes first, and stays in the environment. */
    run(use_variables, COMMAND("/usr/bin/env", preload, actor, "clean", scene, plugin));
    show();
    expect_code(0, 0);
    bool loaded = false, asked = false;
    for (size_t k = 0; k < record.count; k++) {
        const rt_event *e = &record.events[k];
        loaded |= e->type == RT_EVENT_FILE && e->u.file.op == RT_FILE_LOAD &&
                  strcmp(e->u.file.path, plugin) == 0;
        asked |= e->type == RT_EVENT_ENV && strcmp(e->u.env.name, "LD_PRELOAD") == 0 &&
                 e->u.env.is_set;
        if (e->type == RT_EVENT_FILE && strstr(e->u.file.path, "runtell-observe.so")) {
            fail("our library was reported");
        }
    }
    if (!loaded) fail("the library of the user was not loaded");
    if (!asked) fail("our library was not loaded");
    run_scene(VARIABLES("LD_PRELOAD=", "TEST_B=2"), "clean", "");
}

static char captured[8192];

/* Runs a command with and without the observer. It must not make a difference. */
static void compare(const char *command) {
    static char alone[sizeof captured];
    for (int watched = 0; watched < 2; watched++) {
        int output[2];
        check(pipe(output) == 0, "pipe");
        pid_t pid = fork();
        if (pid == 0) {
            dup2(output[1], 1);
            dup2(output[1], 2);
            close(output[0]);
            close(output[1]);
            const char *const *argv = COMMAND("sh", "-c", command);
            if (watched) _exit(run(use_variables, argv));
            use_variables();
            execvp(argv[0], (char *const *)argv);
            _exit(1);
        }
        close(output[1]);
        size_t n = 0;
        for (ssize_t more; n < sizeof captured - 1 &&
                           (more = read(output[0], captured + n, sizeof captured - 1 - n)) > 0;) {
            n += (size_t)more;
        }
        captured[n] = '\0';
        close(output[0]);
        int status = wait_for(pid);
        if (!WIFEXITED(status) || (watched && WEXITSTATUS(status) != 0)) fail("%s", command);
        if (!watched) strcpy(alone, captured);
    }
    if (strcmp(alone, captured) != 0) {
        fail("%s\nalone:\n%s\nwatched:\n%s", command, alone, captured);
    }
}

static void test_same(void) {
    char command[5000];
    variables = usual;
    compare("env; cat /proc/self/environ");
    /* The loader prints what it does. */
    snprintf(command, sizeof command, "LD_TRACE_LOADED_OBJECTS=1 %s/actor | sed 's/ (.*//'",
             actors);
    compare(command);
#ifdef __GLIBC__ /* the loader of musl does not know this variable */
    if (!strstr(captured, "libc.so")) fail("the loader has printed nothing");
#endif
    /* It complains about others, but not about us. */
    compare("LD_PRELOAD=/nonexistent/a.so env | sort");
    if (!strstr(captured, "/nonexistent/a.so")) fail("the loader has not complained");
    snprintf(command, sizeof command, "%s/early_actor nothing .", actors);
    compare(command);
    if (!strstr(captured, "preload:")) fail("the early library was not there");
}

static void test_early(void) {
    use_actor("early_actor");
    run_scene(usual, "clean-later", NULL);
    /* What it has started got our variable, but it was not the user who set it. */
    for (size_t i = 0; i < record.count; i++) {
        const rt_event *e = &record.events[i];
        for (size_t k = 0; e->type == RT_EVENT_PROCESS && e->u.process.env &&
                           e->u.process.env[k]; k++) {
            if (strncmp(e->u.process.env[k], "LD_PRELOAD", 10) == 0) fail("LD_PRELOAD is there");
        }
    }
    if (count_lines("TEST_EARLY") < 2) fail("got:\n%s", out);
    /* Others come after our library, unless the one for threads wants to be the first. */
    use_actor("copying_actor");
#if defined __GLIBC__ && __GLIBC__ == 2 && __GLIBC_MINOR__ < 34
    run_scene(usual, "clean-later", NULL);
#else
    run_scene(usual, "clean-before", NULL);
#endif
}

static void test_filters(void) {
    use_actor(program);
    run_scene(usual, "filters", NULL);
    expect_with_name("1 start %s by 0: %s filters @ TEST_SET TEST_EMPTY NODE_ENV=yes\n"
                     "1 env TEST_SET=\n"
                     "2 start %s by 1: env_actor asks-more . TEST_SET TEST_EMPTY NODE_ENV=yes\n"
                     "2 exit 0\n"
                     "1 exit 0\n");
}

static void test_vforks(void) {
    use_actor(program);
    run_scene(usual, "vforks", NULL);
    for (int i = 0; i < 4; i++) {
        char line[64];
        snprintf(line, sizeof line, "1 env TEST_%d unset\n", i);
        if (count_lines(line) != 1) fail("got:\n%s", out);
    }
    if (count_lines("TEST_NOT") != 0) fail("the child was not quiet:\n%s", out);
}

static void test_restricted(void) {
    char command[9000];
    variables = usual;
    snprintf(command, sizeof command, "%s/env_actor restricts . /usr /lib /lib64 /etc %s", actors,
             actors);
    compare(command);
    show();
    if (record.code == 77) {
        printf("cannot be tested here: landlock_restrict_self\n");
        skip("no Landlock");
    }
    expect_code(0, 0);
    if (count_lines("env TEST_NOT") != 1 || count_lines("env TEST_SET") != 0) {
        fail("got:\n%s", out);
    }
}

/* It insists on being the first library, and ends the program otherwise. */
static void test_sanitizer(void) {
    use_actor("env_actor_asan");
    if (access(actor, X_OK) != 0) skip("no AddressSanitizer");
    run_scene(VARIABLES("TEST_SET=hidden value", "ASAN_OPTIONS=detect_leaks=0"), "asks-more", NULL);
}

/* Another C library, and another loader. */
static void test_musl(void) {
    program = "env_actor_musl";
    use_actor(program);
    if (access(actor, X_OK) != 0) skip("no musl-gcc");
    test_asks();
    test_levels();
    test_clean();
    test_filters();
    test_vforks();
}

/* ---- Places where the library cannot be read ---- */

static char private_libraries[256];

static void copy_library(mode_t mode) {
    char command[1024];
    in_scene(private_libraries, sizeof private_libraries, "libraries");
    snprintf(command, sizeof command, "mkdir -p %s && cp %s/runtell-observe.so %s",
             private_libraries, RUNTELL_LIBRARIES, private_libraries);
    check(system(command) == 0, command);
    check(chmod(private_libraries, mode) == 0, "chmod");
    libraries = private_libraries;
}

static void test_private(void) {
    char command[5000];
    need_root();
    copy_library(0700);
    variables = usual;
    /* Another user cannot load it, and the loader would complain. */
    snprintf(command, sizeof command, "exec setpriv --reuid=65534 --regid=65534 --clear-groups "
             "%s/env_actor asks-more .", actors);
    if (system("setpriv --version >/dev/null 2>&1") != 0) skip("no setpriv");
    compare(command);
    show();
    if (!strstr(out, " start env_actor by 0: ") || count_lines("env TEST_SET") != 0) {
        fail("got:\n%s", out);
    }
    /* As root it works. */
    use_actor("env_actor");
    run_scene(usual, "asks-more", NULL);
    if (count_lines("env TEST_SET") != 1) fail("got:\n%s", out);
}

/* The next run wants to make its own. */
static void remove_copy(void) {
    char path[512];
    snprintf(path, sizeof path, "%s/runtell-observe.so", session);
    check(unlink(path) == 0, path);
}

/* The library itself cannot be loaded, but a copy in the session directory can. */
static void expect_copy(preparation prepare) {
    variables = usual;
    int code = run(prepare, COMMAND(actor, "asks-more", scene));
    if (code != 0) fail("observe returned %d", code);
    show();
    expect_code(0, 0);
    if (count_lines("env TEST_SET") != 1 || strstr(out, " gap ")) fail("got:\n%s", out);
    remove_copy();
}

/* No program can load a copy either, and that is said once. */
static void expect_unusable(preparation prepare) {
    char path[512];
    size_t gaps = 0;
    variables = usual;
    int code = run(prepare, COMMAND("/bin/sh", "-c", "env >/dev/null; exec env >/dev/null"));
    if (code != 0) fail("observe returned %d", code);
    show();
    expect_code(0, 0);
    snprintf(path, sizeof path, "%s/runtell-observe.so", private_libraries);
    for (size_t i = 0; i < record.count; i++) {
        const rt_event *e = &record.events[i];
        if (e->type != RT_EVENT_GAP) continue;
        gaps++;
        if (e->u.gap.reason != RT_GAP_INJECT || e->u.gap.lost != RT_LOST_NET ||
            strcmp(e->u.gap.what, path) != 0 || e->proc != record.events[0].proc) {
            fail("another gap:\n%s", out);
        }
    }
    if (gaps != 1) fail("%zu gaps:\n%s", gaps, out);
}

/* The files in it are there, but may not be used by any program. */
static void forbid_programs(const char *where) {
    if (mount(where, where, NULL, MS_BIND, NULL) != 0 ||
        mount("none", where, NULL, MS_REMOUNT | MS_BIND | MS_NOEXEC, NULL) != 0) {
        _exit(124);
    }
}

static void mount_without_right(void) {
    if (unshare(CLONE_NEWNS) != 0 || mount("none", "/", NULL, MS_REC | MS_PRIVATE, NULL) != 0) {
        _exit(124);
    }
    forbid_programs(private_libraries);
    use_variables();
}

static void mount_both_without_right(void) {
    mount_without_right();
    forbid_programs(session);
}

/* In a root directory of its own there may be no such file, or no right to run it. */
static void test_mounts(void) {
    char command[5000];
    need_root();
    variables = usual;
    if (system("unshare -m true") != 0) skip("not allowed to mount");
    copy_library(0755);
    snprintf(command, sizeof command, "unshare -m sh -c '%s/env_actor asks-more .'", actors);
    compare(command);
    show();
    if (count_lines("env TEST_SET") != 1) fail("got:\n%s", out);
    snprintf(command, sizeof command, "unshare -m sh -c 'mount -t tmpfs none %s && "
             "%s/env_actor asks-more .'", private_libraries, actors);
    compare(command);
    show();
    if (count_lines("env TEST_SET") != 0) fail("got:\n%s", out);
    snprintf(command, sizeof command, "unshare -m sh -c 'mount --bind %s %s && mount -o "
             "remount,bind,noexec %s && %s/env_actor asks-more .'", private_libraries,
             private_libraries, private_libraries, actors);
    compare(command);
    show();
    if (count_lines("env TEST_SET") != 0) fail("got:\n%s", out);
    use_actor("env_actor");
    expect_copy(mount_without_right);
    expect_unusable(mount_both_without_right);
}

static void use_libraries_in(const char *name) {
    char command[1024];
    in_scene(private_libraries, sizeof private_libraries, name);
    snprintf(command, sizeof command, "mkdir '%s' && cp '%s/runtell-observe.so' '%s'",
             private_libraries, RUNTELL_LIBRARIES, private_libraries);
    check(system(command) == 0, command);
    libraries = private_libraries;
}

/* The path means something else to the loader. */
static void test_odd_directory(void) {
    static const char *const names[] = {"two words", "tab\t", "a:b", "$a", NULL};
    char usual_session[sizeof session];
    strcpy(usual_session, session);
    use_actor("env_actor");
    for (size_t i = 0; names[i]; i++) {
        use_libraries_in(names[i]);
        strcpy(session, usual_session);
        expect_copy(use_variables);
        check((size_t)snprintf(session, sizeof session, "%s/%s", work, names[i]) < sizeof session &&
              mkdir(session, 0700) == 0, session);
        variables = usual;
        compare("env");
        remove_copy();
        expect_unusable(use_variables);
    }
}

/*
 * The loader waits for the first library, a pipe, while the command ends. The copy of ours has to
 * be there until the loader comes to it.
 */
static void test_late_loader(void) {
    char said[256], line[1024];
    use_libraries_in("two words");
    variables = usual;
    in_scene(said, sizeof said, "said");
    snprintf(line, sizeof line, "cd %s && mkfifo pipe && { (LD_PRELOAD=$PWD/pipe sleep 0 2>said; "
             ": >done) & (sleep 0.6; echo >pipe) & } >/dev/null", scene);
    check(run(use_variables, COMMAND("/bin/sh", "-c", line)) == 0, "observe");
    remove_copy();
    await("done");
    FILE *f = fopen(said, "r");
    check(f != NULL, said);
    while (fgets(line, sizeof line, f)) {
        if (strstr(line, "runtell-observe")) fail("the loader said: %s", line);
    }
    fclose(f);
}

static const test tests[] = {
    {"asks", test_asks},
    {"threads", test_env_threads},
    {"many-names", test_many_names},
    {"own-getenv", test_own_getenv},
    {"forks", test_asking_forks},
    {"levels", test_levels},
    {"levels-static", test_static_levels},
    {"scripts", test_scripts},
    {"secret", test_secret},
    {"clean", test_clean},
    {"same", test_same},
    {"early", test_early},
    {"filters", test_filters},
    {"vforks", test_vforks},
    {"restricted", test_restricted},
    {"sanitizer", test_sanitizer},
    {"musl", test_musl},
    {"private", test_private},
    {"mounts", test_mounts},
    {"odd-directory", test_odd_directory},
    {"late-loader", test_late_loader},
    {NULL, NULL},
};

int main(int argc, char **argv) {
    return run_test(argc, argv, tests);
}
