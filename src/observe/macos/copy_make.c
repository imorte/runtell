/* Runtell's side of copy.h. */
#include "copy.h"
#include "channel.h"
#include "segment.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <libkern/OSByteOrder.h>
#include <mach-o/fat.h>
#include <mach-o/loader.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define SIGNATURE_MAGIC 0xfade0cc0u
#define DIRECTORY_MAGIC 0xfade0c02u
#define ENTITLEMENTS_MAGIC 0xfade7171u
#define SLOT_CERTIFICATE 0x10000u
#define FLAG_AD_HOC 0x2u
#define PLATFORM_AT 38 /* in a code directory, see program.c */
#define FLAGS_AT 12

#define MAX_TOOL ((off_t)64 * 1024 * 1024)
#define TRIAL_TIMEOUT_US 5000000
#define TRIAL_STEP_US 500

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

/*
 * The signature lists the hashes of all pages. The pages stay as they are, so the hashes
 * stay valid: it is enough to say that nobody vouches for them, and that this is not a
 * part of macOS.
 */
static bool make_ad_hoc(image *im, size_t base) {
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
            found = true;
        }
        set32(im, base + 12 + kept * (size_t)8, slot);
        set32(im, base + 16 + kept * (size_t)8, offset);
        kept++;
    }
    set32(im, base + 8, kept);
    return found;
}

static bool change_slice(image *im, size_t base) {
    struct mach_header_64 h;
    size_t at = base + sizeof h;
    if (!inside(im, base, sizeof h)) return false;
    memcpy(&h, im->data + base, sizeof h);
    if (h.magic != MH_MAGIC_64) return false;
    for (uint32_t i = 0; i < h.ncmds; i++) {
        struct linkedit_data_command c;
        if (!inside(im, at, sizeof c)) return false;
        memcpy(&c, im->data + at, sizeof c);
        if (c.cmd == LC_CODE_SIGNATURE) return make_ad_hoc(im, base + c.dataoff);
        if (c.cmdsize < sizeof(struct load_command)) return false;
        at += c.cmdsize;
    }
    return false;
}

static bool library_has(uint32_t type, uint32_t subtype) {
#ifdef RT_LIBRARY_X86_64
    if (type == (uint32_t)CPU_TYPE_X86_64) return true;
#endif
#ifdef RT_LIBRARY_ARM64E
    if (type == (uint32_t)CPU_TYPE_ARM64 && subtype == CPU_SUBTYPE_ARM64E) return true;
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
        uint32_t subtype = get32(im, at + 4) & ~(uint32_t)CPU_SUBTYPE_MASK;
        if (!library_has(get32(im, at), subtype)) continue;
        if (!change_slice(im, get32(im, at + 8))) return false;
        memmove(im->data + first + kept++ * size, im->data + at, size);
    }
    set32(im, 4, kept);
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

static bool copy_tool(const char *from, const char *to) {
    struct stat st;
    int fd = open(from, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 &&
              st.st_size <= MAX_TOOL && !(st.st_mode & (S_ISUID | S_ISGID));
    image im = {NULL, ok ? (size_t)st.st_size : 0};
    if (ok) im.data = mmap(NULL, im.size, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
    close(fd);
    if (!ok || im.data == MAP_FAILED) return false;
    ok = rt_may_write(im.size) && !asks_for_policy(&im) && change_tool(&im) && write_all(to, &im);
    munmap(im.data, im.size);
    return ok;
}

/* ---- Trying it out ---- */

static bool wait_for_trial(pid_t pid) {
    uint64_t limit = rt_clock_us() + TRIAL_TIMEOUT_US;
    int status;
    for (;;) {
        pid_t ended = waitpid(pid, &status, WNOHANG);
        if (ended == pid) return WIFEXITED(status);
        if (ended < 0 && errno != EINTR) return errno == ECHILD; /* SIGCHLD is ignored */
        if (rt_clock_us() > limit) {
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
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

/*
 * Starts the copy with our library and looks whether the library reports. No tool in the
 * list does more for --version than to print something, not even read start-up files.
 */
static bool try_out(const char *copy, const char *session_dir, const char *library,
                    const char *name) {
    char trial[RT_PATH_SIZE], insert[RT_PATH_SIZE + 32], session[RT_PATH_SIZE + 32];
    posix_spawn_file_actions_t actions;
    pid_t pid;
    snprintf(trial, sizeof trial, "%s/" RT_COPY_DIRECTORY "/%s.trial", session_dir, name);
    if (mkdir(trial, 0700) != 0) return false;
    snprintf(insert, sizeof insert, RT_ENV_INSERT "=%s", library);
    snprintf(session, sizeof session, RT_ENV_SESSION "=0:0:%s", trial);
    char *argv[] = {(char *)(uintptr_t)name, (char *)(uintptr_t) "--version", NULL};
    char *env[] = {insert, session, NULL};
    if (posix_spawn_file_actions_init(&actions) != 0) return false;
    bool ok = posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDWR, 0) == 0 &&
              posix_spawn_file_actions_adddup2(&actions, 0, 1) == 0 &&
              posix_spawn_file_actions_adddup2(&actions, 0, 2) == 0 &&
              posix_spawn(&pid, copy, &actions, NULL, argv, env) == 0;
    posix_spawn_file_actions_destroy(&actions);
    return ok && wait_for_trial(pid) && has_segment(trial);
}

bool rt_copy_make(const char *session_dir, const char *library, const char *source) {
    char directory[RT_PATH_SIZE], new[RT_PATH_SIZE], done[RT_PATH_SIZE], failed[RT_PATH_SIZE];
    const char *name = rt_copy_name(source);
    rt_path_join(directory, session_dir, "/" RT_COPY_DIRECTORY, "");
    rt_path_join(done, directory, "/", name);
    rt_path_join(new, done, ".new", "");
    rt_path_join(failed, done, RT_COPY_FAILED, "");
    if (access(done, X_OK) == 0) return true;
    if (access(failed, F_OK) == 0) return false;
    if (mkdir(directory, 0700) != 0 && errno != EEXIST) return false;
    /* The system examines a new program when it is first started, not when it is renamed. */
    if (copy_tool(source, new) && try_out(new, session_dir, library, name) &&
        rename(new, done) == 0) {
        return true;
    }
    mkdir(failed, 0700);
    return false;
}
