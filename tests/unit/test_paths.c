#include "check.h"
#include "paths.h"

typedef void clean_function(const rt_paths *paths, const char *path, rt_text *out);

static void expect(int line, clean_function *clean, const rt_paths *paths, const char *path,
                   const char *expected) {
    rt_text got = {0};
    clean(paths, path, &got);
    check_text(line, path, rt_text_string(&got), expected);
    rt_text_free(&got);
}

#define PATH(path, expected) expect(__LINE__, rt_paths_clean, &p, path, expected)
#define ARGUMENT(argument, expected)                                                               \
    expect(__LINE__, rt_paths_clean_argument, &p, argument, expected)

static void test_linux(void) {
    rt_paths p = {RT_PATHS_LINUX, 0, {{0}}};
    rt_paths_add(&p, RT_PLACE_HOME, "/home/me");
    rt_paths_add(&p, RT_PLACE_PROJECT, "/home/me/code/app/");
    rt_paths_add(&p, RT_PLACE_PROJECT, "/srv/app"); /* the same with symlinks resolved */
    rt_paths_add(&p, RT_PLACE_TMP, "/tmp");
    rt_paths_add(&p, RT_PLACE_TMP, NULL);
    rt_paths_add(&p, RT_PLACE_TMP, "");
    rt_paths_add(&p, RT_PLACE_TMP, "relative");

    PATH("/home/me", "~");
    PATH("/home/me/.npmrc", "~/.npmrc");
    PATH("/home/me/code", "~/code");
    PATH("/home/me/code/app", "$PROJECT");
    PATH("/home/me/code/app/x/y", "$PROJECT/x/y");
    PATH("/srv/app/x", "$PROJECT/x");
    PATH("/tmp/x", "$TMP/x");
    /* Only whole names count. */
    PATH("/home/me2/x", "/home/me2/x");
    PATH("/home/me/code/app-old/x", "~/code/app-old/x");
    PATH("/mnt/home/me/x", "/mnt/home/me/x");
    /* Paths are tidied first. */
    PATH("//home//me/./x/", "~/x");
    PATH("/home/me/code/app/../lib/x", "~/code/lib/x");
    PATH("/../..", "/");
    PATH("/", "/");
    PATH("/usr/lib/..", "/usr");
    PATH("/usr/..x/.y", "/usr/..x/.y");
    PATH("/private/tmp/x", "/private/tmp/x");
    PATH("/a\\b", "/a\\b");
    PATH("node", "node");
    PATH("", "");

    ARGUMENT("/home/me/x", "~/x");
    ARGUMENT("--prefix=/home/me/code/app", "--prefix=$PROJECT");
    ARGUMENT("-I/home/me/include", "-I~/include");
    ARGUMENT("/home/me/code/app:/app:ro", "$PROJECT:/app:ro");
    ARGUMENT("cd \"/home/me/x\" && ls /tmp", "cd \"~/x\" && ls $TMP");
    ARGUMENT("@/tmp/x,/tmp/y", "@$TMP/x,$TMP/y");
    ARGUMENT("/mnt/home/me/x", "/mnt/home/me/x");
    ARGUMENT("/home/me2", "/home/me2");
    ARGUMENT("cc -I/home/me/inc -isystem/home/me/sys -Wl,-L/home/me",
             "cc -I~/inc -isystem~/sys -Wl,-L~");
    ARGUMENT("file:///home/me/x [/home/me/y] {/home/me}", "file://~/x [~/y] {~}");
    ARGUMENT("{\"a\":\"b\\n/home/me/x\\n\",\"c\":\"\\/home\\/me\\/y\"}",
             "{\"a\":\"b\\n~/x\\n\",\"c\":\"~\\/y\"}");
    ARGUMENT("I live in /home/me.", "I live in ~.");
    ARGUMENT("/home//me/x //home/me $/home/me#a", "~/x ~ $/home/me#a");
    ARGUMENT("/home/me-old /home/me.old /home/me_2 /home/me\xc3\xa9 x-I/home/me/x a/home/me/x",
             "/home/me-old /home/me.old /home/me_2 /home/me\xc3\xa9 x-I/home/me/x a/home/me/x");
    ARGUMENT("${PREFIX}/home/me/x https://example.org/home/me/x",
             "${PREFIX}/home/me/x https://example.org/home/me/x");
    PATH("/srv/app/file:/home/me/x", "$PROJECT/file:~/x");
    ARGUMENT("a//b/../c", "a//b/../c");
    ARGUMENT("", "");
    rt_paths_free(&p);
}

/* In a container home, project and temporary directory can all be the same or "/". */
static void test_same_places(void) {
    rt_paths p = {RT_PATHS_LINUX, 0, {{0}}};
    rt_paths_add(&p, RT_PLACE_HOME, "/");
    PATH("/usr/x", "/usr/x");
    rt_paths_add(&p, RT_PLACE_TMP, "/work");
    rt_paths_add(&p, RT_PLACE_HOME, "/work");
    PATH("/work/x", "~/x");
    rt_paths_add(&p, RT_PLACE_PROJECT, "/work");
    PATH("/work/x", "$PROJECT/x");
    PATH("/work", "$PROJECT");
    rt_paths_free(&p);
}

static void test_macos(void) {
    rt_paths p = {RT_PATHS_MACOS, 0, {{0}}};
    rt_paths_add(&p, RT_PLACE_TMP, "/var/folders/ab/cd/T/");
    rt_paths_add(&p, RT_PLACE_TMP, "/private/tmp");
    PATH("/var/folders/ab/cd/T/x", "$TMP/x");
    PATH("/private/var/folders/ab/cd/T/x", "$TMP/x");
    PATH("/tmp/x", "$TMP/x");
    PATH("/private/tmp/x", "$TMP/x");
    PATH("/private/tmp", "$TMP");
    PATH("/private/etc/hosts", "/etc/hosts");
    PATH("/private/var/folders/ab/cd/C/x", "/var/folders/ab/cd/C/x");
    PATH("/private/other", "/private/other");
    PATH("/private/tmpx", "/private/tmpx");
    ARGUMENT("--out=/private/tmp/x", "--out=$TMP/x");
    ARGUMENT("--out=/private/etc/x", "--out=/private/etc/x");
    rt_paths_free(&p);
}

static void test_windows(void) {
    rt_paths p = {RT_PATHS_WINDOWS, 0, {{0}}};
    rt_paths_add(&p, RT_PLACE_HOME, "C:\\Users\\Me");
    rt_paths_add(&p, RT_PLACE_PROJECT, "\\\\?\\D:\\a\\app");
    rt_paths_add(&p, RT_PLACE_TMP, "C:\\Users\\ME~1\\AppData\\Local\\Temp\\");
    rt_paths_add(&p, RT_PLACE_TMP, "C:\\Users\\Me\\AppData\\Local\\Temp\\");
    rt_paths_add(&p, RT_PLACE_TMP, "C:\\");
    PATH("C:\\Users\\Me\\.npmrc", "~/.npmrc");
    PATH("c:\\users\\me\\.npmrc", "~/.npmrc");
    PATH("c:/users/ME", "~");
    PATH("C:\\Users\\Me2\\x", "C:/Users/Me2/x");
    PATH("d:\\a\\app\\src\\..\\x.js", "$PROJECT/x.js");
    PATH("C:\\Users\\me~1\\AppData\\Local\\Temp\\x", "$TMP/x");
    PATH("C:\\Users\\Me\\AppData\\Local\\Temp\\x", "$TMP/x");
    PATH("c:\\windows\\system32", "C:/windows/system32");
    PATH("c:\\", "C:/");
    PATH("C:\\..\\x", "C:/x");
    PATH("\\\\?\\C:\\Windows", "C:/Windows");
    PATH("\\?\?\\C:\\Windows", "C:/Windows");
    PATH("\\\\?\\UNC\\server\\share\\x", "//server/share/x");
    PATH("\\\\server\\share\\x", "//server/share/x");
    PATH("\\\\.\\pipe\\x", "//./pipe/x");
    PATH("NUL", "NUL");
    ARGUMENT("/out:C:\\Users\\Me\\a\\b.exe", "/out:~/a/b.exe");
    ARGUMENT("\"D:\\a\\app\\x\" \\d", "\"$PROJECT/x\" \\d");
    ARGUMENT("^\\d+$", "^\\d+$");
    rt_paths_add(&p, RT_PLACE_HOME, "\\\\server\\home\\me");
    ARGUMENT("x=\\\\server\\home\\me\\y \\\\server\\home\\me2", "x=~/y \\\\server\\home\\me2");
    ARGUMENT("{\"a\":\"C:\\\\Users\\\\Me\\\\b c\",\"d\":\"x\\nC:/Users/Me\"}",
             "{\"a\":\"~/b c\",\"d\":\"x\\n~\"}");
    ARGUMENT("/c/Users/me/x /mnt/c/Users/Me -I/c/Users/Me/y /cygdrive/c/users/me",
             "~/x ~ -I~/y ~");
    ARGUMENT("file:///C:/Users/Me/x \\\\?\\C:\\Users\\Me\\x /IC:\\Users\\Me\\y",
             "file:///~/x \\\\?\\~/x /I~/y");
    ARGUMENT("C:\\Users\\Me2 C:\\\\Users\\\\Meg /d/Users/Me /x/c/Users/Me",
             "C:\\Users\\Me2 C:\\\\Users\\\\Meg /d/Users/Me /x/c/Users/Me");
    rt_paths_free(&p);
}

int main(void) {
    test_linux();
    test_same_places();
    test_macos();
    test_windows();
    return failures ? 1 : 0;
}
