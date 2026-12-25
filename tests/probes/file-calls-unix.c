/* Uses files through the many calls that Unix has for the same things. */
#include "probe.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef __APPLE__
#include <copyfile.h>
#endif

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) broken(#condition);                                                      \
    } while (0)

/* Opens, and closes again. */
static bool opens(int fd) {
    return fd >= 0 && close(fd) == 0;
}

static int count(const struct dirent *entry) {
    (void)entry;
    return 1;
}

int main(void) {
    struct stat info;
    struct dirent **entries;
    char path[4096];

    CHECK(opens(open("open-read.txt", O_RDONLY)));
    CHECK(opens(open("open-write.txt", O_WRONLY | O_CREAT | O_EXCL, 0666)));
    CHECK(opens(open("open-both.txt", O_RDWR | O_CREAT, 0666)));
    CHECK(opens(creat("creat.txt", 0666)));
    CHECK(freopen("freopen.txt", "r", stdin) != NULL);

    int directory = open("sub", O_RDONLY | O_DIRECTORY);
    CHECK(directory >= 0);
    CHECK(opens(openat(directory, "openat-read.txt", O_RDONLY)));
    CHECK(opens(openat(directory, "openat-write.txt", O_WRONLY | O_CREAT, 0666)));
    CHECK(opens(openat(directory, "../openat-up.txt", O_RDONLY)));
    CHECK(fstatat(directory, "fstatat.txt", &info, 0) == 0);
    CHECK(faccessat(directory, "faccessat.txt", R_OK, 0) == 0);
    CHECK(mkdirat(directory, "mkdirat", 0777) == 0);
    CHECK(renameat(directory, "renameat.txt", AT_FDCWD, "renamed-at.txt") == 0);
    CHECK(unlinkat(directory, "unlinkat.txt", 0) == 0);
    CHECK(unlinkat(directory, "mkdirat", AT_REMOVEDIR) == 0);
    close(directory);

    CHECK(lstat("lstat.txt", &info) == 0);
    CHECK(access("access.txt", F_OK) == 0);
    CHECK(access("access-missing.txt", F_OK) != 0);
    CHECK(remove("remove.txt") == 0);
    CHECK(link("link-from.txt", "link-to.txt") == 0);
    CHECK(scandir("scandir", &entries, count, alphasort) == 2);
    free(entries[0]);
    free(entries[1]);
    free(entries);

    /* A path that is absolute and written in a roundabout way. */
    CHECK(getcwd(path, sizeof path - 32) != NULL);
    strcat(path, "//sub/./roundabout.txt");
    CHECK(opens(open(path, O_RDONLY)));

    CHECK(getenv("TMPDIR") != NULL);
    snprintf(path, sizeof path, "%s/probe-XXXXXX", getenv("TMPDIR"));
    CHECK(opens(mkstemp(path)));
    CHECK(unlink(path) == 0);

#ifdef __APPLE__
    CHECK(copyfile("copy-from.txt", "copy-to.txt", NULL, COPYFILE_DATA) == 0);
#endif
    return 0;
}
