/* Runtell's side of copy.h. */
#include "copy.h"
#include "channel.h"
#include "segment.h"

#include <CommonCrypto/CommonDigest.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <libkern/OSByteOrder.h>
#include <mach-o/fat.h>
#include <mach-o/loader.h>
#include <removefile.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* The successor of posix_spawn_file_actions_addchdir_np is too new. */
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

#define SIGNATURE_MAGIC 0xfade0cc0u
#define DIRECTORY_MAGIC 0xfade0c02u
#define ENTITLEMENTS_MAGIC 0xfade7171u
#define SLOT_CERTIFICATE 0x10000u
#define FLAG_AD_HOC 0x2u
#define HASH_SHA256 2
#define HASH_SHA256_SHORT 3

/* Where to find it in a code directory, see also program.c. */
#define FLAGS_AT 12
#define HASHES_AT 16
#define PAGES_AT 28
#define LIMIT_AT 32
#define HASH_SIZE_AT 36
#define HASH_TYPE_AT 37
#define PLATFORM_AT 38
#define PAGE_BITS_AT 39

#define MAX_TOOL ((off_t)64 * 1024 * 1024)
#define TRIAL_TIMEOUT_US 5000000
#define TRIAL_STEP_US 500
#define A_DAY (24 * 60 * 60)

/* ---- Changing the signature ---- */

typedef struct image {
    unsigned char *data;
    size_t size;
} image;

static bool inside(const image *im, size_t at, size_t size) {
    return at <= im->size && size <= im->size - at;
}

static uint32_t get32(const image *im, size_t at) {
    uint32_t v;
    memcpy(&v, im->data + at, sizeof v);
    return OSSwapBigToHostInt32(v);
}

static void set32(image *im, size_t at, uint32_t v) {
    v = OSSwapHostToBigInt32(v);
    memcpy(im->data + at, &v, sizeof v);
}

/* `slice` is the program for one processor, and its first page has the header. */
static bool renew_first_hash(image *im, size_t slice, size_t directory) {
    unsigned char hash[CC_SHA256_DIGEST_LENGTH];
    const unsigned char *d = im->data + directory;
    size_t size = d[HASH_SIZE_AT], page = get32(im, directory + LIMIT_AT);
    size_t at = directory + get32(im, directory + HASHES_AT);
    if (d[PAGE_BITS_AT] && d[PAGE_BITS_AT] < 32 && page >> d[PAGE_BITS_AT]) {
        page = (size_t)1 << d[PAGE_BITS_AT];
    }
    if ((d[HASH_TYPE_AT] != HASH_SHA256 && d[HASH_TYPE_AT] != HASH_SHA256_SHORT) ||
        size > sizeof hash || get32(im, directory + PAGES_AT) == 0 || !inside(im, slice, page) ||
        !inside(im, at, size)) {
        return false;
    }
    CC_SHA256(im->data + slice, (CC_LONG)page, hash);
    memcpy(im->data + at, hash, size);
    return true;
}

/*
 * The signature lists the hashes of all pages. All but the first stay as they are, so their
 * hashes stay valid: it is enough to say that nobody vouches for them, and that this is not a
 * part of macOS.
 */
static bool make_ad_hoc(image *im, size_t slice, size_t base) {
    if (!inside(im, base, 12) || get32(im, base) != SIGNATURE_MAGIC) return false;
    uint32_t count = get32(im, base + 8), kept = 0;
    bool found = false;
    if (count > 64 || !inside(im, base + 12, count * (size_t)8)) return false;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t slot = get32(im, base + 12 + i * (size_t)8);
        uint32_t offset = get32(im, base + 16 + i * (size_t)8);
        if (slot == SLOT_CERTIFICATE) continue;
        if (!inside(im, base + offset, 44)) return false;
        uint32_t magic = get32(im, base + offset);
        if (magic == ENTITLEMENTS_MAGIC) return false; /* a copy would lose special rights */
        if (magic == DIRECTORY_MAGIC) {
            set32(im, base + offset + FLAGS_AT, get32(im, base + offset + FLAGS_AT) | FLAG_AD_HOC);
            im->data[base + offset + PLATFORM_AT] = 0;
            if (!renew_first_hash(im, slice, base + offset)) return false;
            found = true;
        }
        set32(im, base + 12 + kept * (size_t)8, slot);
        set32(im, base + 16 + kept * (size_t)8, offset);
        kept++;
    }
    set32(im, base + 8, kept);
    return found;
}

static bool is_arm64e(uint32_t type, uint32_t subtype) {
    return type == (uint32_t)CPU_TYPE_ARM64 &&
           (subtype & ~(uint32_t)CPU_SUBTYPE_MASK) == CPU_SUBTYPE_ARM64E;
}

/*
 * The tools of macOS are arm64e programs. Before macOS 26 the kernel starts those only if Apple
 * has signed them, but it starts them as arm64: their code is the same, and what arm64e adds,
 * signed pointers, is switched off for such a process.
 */
static bool change_slice(image *im, size_t base) {
    struct mach_header_64 h;
    size_t at = base + sizeof h;
    if (!inside(im, base, sizeof h)) return false;
    memcpy(&h, im->data + base, sizeof h);
    if (h.magic != MH_MAGIC_64) return false;
    if (is_arm64e((uint32_t)h.cputype, (uint32_t)h.cpusubtype)) {
        h.cpusubtype = CPU_SUBTYPE_ARM64_ALL;
        memcpy(im->data + base, &h, sizeof h);
    }
    for (uint32_t i = 0; i < h.ncmds; i++) {
        struct linkedit_data_command c;
        if (!inside(im, at, sizeof c)) return false;
        memcpy(&c, im->data + at, sizeof c);
        if (c.cmd == LC_CODE_SIGNATURE) return make_ad_hoc(im, base, base + c.dataoff);
        if (c.cmdsize < sizeof(struct load_command)) return false;
        at += c.cmdsize;
    }
    return false;
}

static bool library_has(uint32_t type, uint32_t subtype) {
#ifdef RT_LIBRARY_X86_64
    if (type == (uint32_t)CPU_TYPE_X86_64) return true;
#endif
    return type == (uint32_t)CPU_TYPE_ARM64 && subtype == CPU_SUBTYPE_ARM64_ALL;
}

/*
 * Leaves the slices out that our library has no counterpart for. The others keep their
 * places, so the system chooses between them as it would in the original: under Rosetta
 * shells run as x86_64 too.
 */
static bool change_tool(image *im) {
    if (!inside(im, 0, sizeof(struct fat_header))) return false;
    if (get32(im, 0) != FAT_MAGIC) return change_slice(im, 0);
    uint32_t count = get32(im, 4), kept = 0;
    size_t first = sizeof(struct fat_header), size = sizeof(struct fat_arch);
    if (count > 32 || !inside(im, first, count * size)) return false;
    for (uint32_t i = 0; i < count; i++) {
        size_t at = first + i * size;
        if (is_arm64e(get32(im, at), get32(im, at + 4))) set32(im, at + 4, CPU_SUBTYPE_ARM64_ALL);
        uint32_t subtype = get32(im, at + 4) & ~(uint32_t)CPU_SUBTYPE_MASK;
        if (!library_has(get32(im, at), subtype)) continue;
        if (!change_slice(im, get32(im, at + 8))) return false;
        memmove(im->data + first + kept++ * size, im->data + at, size);
    }
    set32(im, 4, kept);
    memset(im->data + first + kept * size, 0, (count - kept) * size);
    return kept > 0;
}

/*
 * Before zsh runs a file without #!, it asks macOS whether the policy for scripts allows
 * that, and macOS only answers programs of its own. A copy would refuse to run the file.
 * That is for the system to decide, so such a tool runs as it is, unobserved.
 */
static bool asks_for_policy(const image *im) {
    static const char framework[] = "SystemPolicy.framework";
    return memmem(im->data, im->size, framework, sizeof framework - 1) != NULL;
}

/* ---- Making a file ---- */

static bool write_all(const char *path, const image *im) {
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0700);
    if (fd < 0) return false;
    size_t done = 0;
    while (done < im->size) {
        ssize_t n = write(fd, im->data + done, im->size - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        done += (size_t)n;
    }
    return close(fd) == 0 && done == im->size;
}

/* What a copy of this tool has to be, byte for byte. Unmapped by the caller. */
static bool make_image(const char *from, image *im) {
    struct stat st;
    int fd = open(from, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 &&
              st.st_size <= MAX_TOOL && !(st.st_mode & (S_ISUID | S_ISGID));
    im->size = ok ? (size_t)st.st_size : 0;
    if (ok) im->data = mmap(NULL, im->size, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
    close(fd);
    if (!ok || im->data == MAP_FAILED) return false;
    if (!asks_for_policy(im) && change_tool(im)) return true;
    munmap(im->data, im->size);
    return false;
}

/* ---- Copies that are kept ---- */

/*
 * The system examines every new program when it is first started. That takes longer than all the
 * rest, and while it is under way nothing may happen to the program: if it is killed then, no new
 * program at all starts for about a minute. So a copy that works is kept for the next runs, in
 * the directory that macOS has for such files of each user. TMPDIR and HOME do not change where
 * that is, and nobody else can write to it.
 *
 * The system finds a program by its name, also later, and kills it if there is nothing under that
 * name any more. So a copy has only one name that all sessions use, and it is never taken away
 * from a copy that works: a session has a symbolic link and no name of its own.
 *
 * Somebody else can empty the directory at any time. Then the link leads nowhere until this
 * session or another one has made the copy again.
 */
static bool kept_path(char out[RT_PATH_SIZE], const char *name, const char *suffix) {
    struct stat st;
    size_t size = confstr(_CS_DARWIN_USER_CACHE_DIR, out, RT_PATH_SIZE);
    if (size == 0 || size > PATH_MAX || out[0] != '/' || geteuid() != getuid()) return false;
    strlcat(out, out[strlen(out) - 1] == '/' ? "runtell" : "/runtell", RT_PATH_SIZE);
    mkdir(out, 0700);
    if (lstat(out, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != geteuid() ||
        (st.st_mode & (S_IWGRP | S_IWOTH)) || access(out, W_OK) != 0) {
        return false;
    }
    strlcat(out, "/", RT_PATH_SIZE);
    strlcat(out, name, RT_PATH_SIZE);
    return strlcat(out, suffix, RT_PATH_SIZE) < RT_PATH_SIZE;
}

/* After an update of macOS, or if somebody has changed it, it is not the same any more. */
static bool is_same(const char *path, const image *im) {
    struct stat st;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return false;
    bool same = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == geteuid() &&
                (st.st_mode & S_IXUSR) && (uint64_t)st.st_size == im->size;
    if (same) {
        void *data = mmap(NULL, im->size, PROT_READ, MAP_PRIVATE, fd, 0);
        same = data != MAP_FAILED && memcmp(data, im->data, im->size) == 0;
        if (data != MAP_FAILED) munmap(data, im->size);
    }
    close(fd);
    return same;
}

static bool link_to(const char *kept, const char *path) {
    return symlink(kept, path) == 0 || (errno == EEXIST && access(path, X_OK) == 0);
}

static bool take_kept(const char *name, const image *im, const char *to) {
    char path[RT_PATH_SIZE];
    return kept_path(path, name, "") && is_same(path, im) && link_to(path, to);
}

/* Where a new copy is made: at once where it stays, unless there is no such place. */
static void new_path(char out[RT_PATH_SIZE], const char *session_dir, const char *name) {
    char suffix[24];
    snprintf(suffix, sizeof suffix, ".%d", (int)getpid());
    if (kept_path(out, name, suffix)) return;
    rt_path_join(out, session_dir, "/" RT_COPY_DIRECTORY "/", name);
    strlcat(out, ".new", RT_PATH_SIZE);
}

/*
 * Gives a copy that works its name for good. Another Runtell can do the same at this moment. If
 * its copy was there first, that one stays; if it is replaced nevertheless, it keeps a name until
 * nobody can need it any more.
 */
static bool keep(const char *source, const char *new, const char *path) {
    image im;
    if (renamex_np(new, path, RENAME_EXCL) == 0) return true;
    if (!make_image(source, &im)) return false;
    bool kept = is_same(path, &im), replaced = false;
    if (!kept) kept = replaced = renamex_np(new, path, RENAME_SWAP) == 0;
    if (!replaced || !is_same(new, &im)) unlink(new);
    munmap(im.data, im.size);
    return kept;
}

/* Those of runs that were killed, or that have replaced each other's copies. */
static void remove_old(void) {
    char directory[RT_PATH_SIZE];
    struct dirent *entry;
    struct stat st;
    DIR *d = kept_path(directory, "", "") ? opendir(directory) : NULL;
    while (d && (entry = readdir(d))) {
        if (entry->d_name[0] == '.' || !strchr(entry->d_name, '.')) continue;
        if (fstatat(dirfd(d), entry->d_name, &st, AT_SYMLINK_NOFOLLOW) == 0 &&
            time(NULL) - st.st_ctime > A_DAY) {
            unlinkat(dirfd(d), entry->d_name, 0);
        }
    }
    if (d) closedir(d);
}

/* ---- Trying it out ---- */

/* If the system does not get on with one of them, it will not with the others. */
static bool is_stuck;

static bool wait_for_trial(pid_t pid) {
    uint64_t limit = rt_clock_us() + (is_stuck ? 0 : TRIAL_TIMEOUT_US);
    int status;
    for (;;) {
        pid_t ended = waitpid(pid, &status, WNOHANG);
        if (ended == pid) return WIFEXITED(status);
        if (ended < 0 && errno != EINTR) return errno == ECHILD; /* SIGCHLD is ignored */
        if (rt_clock_us() > limit) { /* it is left alone, see kept_path */
            is_stuck = true;
            return false;
        }
        usleep(TRIAL_STEP_US);
    }
}

static bool has_segment(const char *directory) {
    DIR *d = opendir(directory);
    struct dirent *entry;
    bool found = false;
    while (d && !found && (entry = readdir(d))) {
        const char *suffix = strrchr(entry->d_name, '.');
        found = suffix && strcmp(suffix, RT_SEGMENT_SUFFIX) == 0;
    }
    if (d) closedir(d);
    return found;
}

/* `suffix` follows the name of the copy. */
static void copy_path(char out[RT_PATH_SIZE], const char *session_dir, size_t tool,
                      const char *suffix) {
    rt_path_join(out, session_dir, "/" RT_COPY_DIRECTORY "/", rt_copy_name(rt_copy_sources[tool]));
    strlcat(out, suffix, RT_PATH_SIZE);
}

/*
 * Starts a copy that reads `input`, or nothing if it is -1, and whose output nobody sees. It has a
 * process group of its own, because Ctrl+C must not kill it while the system examines it.
 */
static bool start(const char *copy, const char *directory, int input, const char *const *argv,
                  const char *const *env, pid_t *pid) {
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attributes;
    if (posix_spawn_file_actions_init(&actions) != 0) return false;
    if (posix_spawnattr_init(&attributes) != 0) {
        posix_spawn_file_actions_destroy(&actions);
        return false;
    }
    bool ok = posix_spawnattr_setpgroup(&attributes, 0) == 0 &&
              posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP) == 0 &&
              (input < 0 ? posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDWR, 0)
                         : posix_spawn_file_actions_adddup2(&actions, input, 0)) == 0 &&
              posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_RDWR, 0) == 0 &&
              posix_spawn_file_actions_adddup2(&actions, 1, 2) == 0 &&
              posix_spawn_file_actions_addchdir_np(&actions, directory) == 0 &&
              posix_spawn(pid, copy, &actions, &attributes, (char *const *)(uintptr_t)argv,
                          (char *const *)(uintptr_t)env) == 0;
    posix_spawnattr_destroy(&attributes);
    posix_spawn_file_actions_destroy(&actions);
    return ok;
}

/*
 * Starts the copy with our library, to look later whether the library reports. For
 * --version no tool in the list does more than to print something, not even read start-up
 * files. If one took it for a file, it would find it in the directory of the trial.
 *
 * `make` would look for the developer tools, and macOS offers to install them if there are none.
 * With a directory that has none it only prints an error.
 */
static bool start_trial(const char *copy, const char *trial, const char *library,
                        const char *name, pid_t *pid) {
    char insert[RT_PATH_SIZE + 32], session[RT_PATH_SIZE + 32];
    snprintf(insert, sizeof insert, RT_ENV_INSERT "=%s", library);
    snprintf(session, sizeof session, RT_ENV_SESSION "=0:0:%s", trial);
    const char *argv[] = {name, "--version", NULL};
    const char *env[] = {insert, session, "DEVELOPER_DIR=/var/empty", NULL};
    return start(copy, trial, -1, argv, env, pid);
}

/* ---- From the original to a copy that works ---- */

/* The processes that try a copy, by tool. There is one Runtell and it watches one command. */
static pid_t trials[RT_COPY_SOURCES];
static bool has_copies;

/* Whether we know if the copy works. */
static bool is_settled(const char *session_dir, size_t tool, bool *works) {
    char path[RT_PATH_SIZE];
    copy_path(path, session_dir, tool, "");
    *works = access(path, X_OK) == 0;
    strlcat(path, RT_COPY_FAILED, RT_PATH_SIZE);
    return *works || access(path, F_OK) == 0;
}

/* True if there is nothing to wait for. */
static bool begin(const char *session_dir, const char *library, size_t tool) {
    char path[RT_PATH_SIZE], new[RT_PATH_SIZE], trial[RT_PATH_SIZE];
    const char *source = rt_copy_sources[tool], *name = rt_copy_name(source);
    image im = {NULL, 0};
    bool works;
    if (is_settled(session_dir, tool, &works)) return true;
    if (trials[tool] || !make_image(source, &im)) return false;
    copy_path(path, session_dir, tool, "");
    copy_path(trial, session_dir, tool, ".trial");
    /* Without this check it would matter whether there has been a run before. */
    bool possible = rt_may_write(im.size), kept = possible && take_kept(name, &im, path);
    if (possible && !kept) {
        new_path(new, session_dir, name);
        unlink(new); /* of a Runtell with the same number that was killed */
        removefile(trial, NULL, REMOVEFILE_RECURSIVE); /* of a copy that somebody has deleted */
        if (mkdir(trial, 0700) != 0 || !write_all(new, &im) ||
            !start_trial(new, trial, library, name, &trials[tool])) {
            unlink(new);
            trials[tool] = 0;
        }
    }
    munmap(im.data, im.size);
    return kept;
}

static bool finish(const char *session_dir, size_t tool) {
    char path[RT_PATH_SIZE], new[RT_PATH_SIZE], kept[RT_PATH_SIZE];
    const char *source = rt_copy_sources[tool], *name = rt_copy_name(source);
    bool works;
    if (!trials[tool] && is_settled(session_dir, tool, &works)) return works;
    copy_path(path, session_dir, tool, ".trial");
    bool ended = trials[tool] && wait_for_trial(trials[tool]);
    works = ended && has_segment(path);
    trials[tool] = 0;
    new_path(new, session_dir, name);
    copy_path(path, session_dir, tool, "");
    /* The system examines a new program when it is first started, not when it is renamed. */
    if (works && kept_path(kept, name, "")) {
        works = keep(source, new, kept) && link_to(kept, path);
    } else if (works) {
        works = rename(new, path) == 0;
    } else if (ended) {
        unlink(new);
    }
    if (works) return true;
    strlcat(path, RT_COPY_FAILED, RT_PATH_SIZE);
    mkdir(path, 0700);
    return false;
}

static size_t find_tool(const char *source) {
    size_t tool = 0;
    while (strcmp(rt_copy_sources[tool], source) != 0) tool++;
    return tool;
}

bool rt_copy_make(const char *session_dir, const char *library, const char *source) {
    size_t tool = find_tool(source);
    begin(session_dir, library, tool);
    bool works = finish(session_dir, tool);
    if (works) has_copies = true;
    return works;
}

void rt_copy_begin(const char *session_dir, const char *library, const char *source) {
    size_t tool = find_tool(source);
    if (tool < RT_COPY_FILE_TOOLS) return;
    if (begin(session_dir, library, tool)) return; /* else it is the first to be examined */
    for (size_t i = RT_COPY_FILE_TOOLS; i < RT_COPY_SOURCES; i++) begin(session_dir, library, i);
}

/* ---- Between two copies ---- */

static int held = -1; /* the end of the pipe that the shell waits for */

void rt_copy_hold(const char *session_dir, const char *library) {
    char path[RT_PATH_SIZE];
    size_t tool = find_tool("/bin/bash");
    const char *argv[] = {"bash", NULL}, *env[] = {NULL};
    int ends[2];
    pid_t pid;
    bool works;
    if (held >= 0 || !has_copies) return;
    begin(session_dir, library, tool);
    if (!is_settled(session_dir, tool, &works) || !works || pipe(ends) != 0) return;
    for (int i = 0; i < 2; i++) fcntl(ends[i], F_SETFD, FD_CLOEXEC);
    copy_path(path, session_dir, tool, "");
    if (start(path, "/", ends[0], argv, env, &pid)) held = ends[1];
    else close(ends[1]);
    close(ends[0]);
}

void rt_copy_finish(const char *session_dir) {
    if (held >= 0) close(held);
    held = -1;
    for (size_t i = 0; i < RT_COPY_SOURCES; i++) {
        if (trials[i]) finish(session_dir, i);
    }
    if (has_copies) remove_old();
}
