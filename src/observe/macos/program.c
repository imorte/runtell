#include "program.h"

#include <fcntl.h>
#include <libkern/OSByteOrder.h>
#include <mach-o/fat.h>
#include <mach-o/loader.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* From the kernel's cs_blobs.h, which the SDK does not include. All big-endian. */
#define SIGNATURE_MAGIC 0xfade0cc0u
#define DIRECTORY_MAGIC 0xfade0c02u
#define ENTITLEMENTS_MAGIC 0xfade7171u
#define FLAG_RESTRICT 0x800u
#define FLAG_LIBRARY_VALIDATION 0x2000u
#define FLAG_RUNTIME 0x10000u

typedef struct code_directory {
    uint32_t magic, length, version, flags;
    uint32_t hash_offset, ident_offset, special_slots, code_slots, code_limit;
    uint8_t hash_size, hash_type, platform, page_size;
} code_directory;

#define big32(v) OSSwapBigToHostInt32(v)
#define SCRIPT_LINE 512
#define MAX_COMMANDS ((uint32_t)1024 * 1024)
#define MAX_ENTITLEMENTS ((uint32_t)1024 * 1024)

/* Everything that decides whether dyld listens to us. */
typedef struct image {
    bool readable;
    bool other_arch; /* no slice of our library fits */
    bool arm64e;
    bool has_dyld;
    bool restricted_segment;
    bool platform; /* part of macOS */
    uint32_t flags;
    bool allows_variables;
    bool allows_libraries;
} image;

static bool read_at(int fd, uint64_t offset, void *out, size_t size) {
    return rt_pread(fd, out, size, (off_t)offset) == (ssize_t)size;
}

static bool has_entitlement(const char *xml, const char *name) {
    const char *p = strstr(xml, name);
    if (!p) return false;
    p += strlen(name);
    if (strncmp(p, "</key>", 6) != 0) return false;
    p += 6;
    p += strspn(p, " \t\r\n");
    return strncmp(p, "<true/>", 7) == 0;
}

static void read_signature(int fd, uint64_t base, rt_scratch *memory, image *out) {
    uint32_t head[3]; /* magic, length, number of parts */
    if (!read_at(fd, base, head, sizeof head) || big32(head[0]) != SIGNATURE_MAGIC) return;
    uint32_t count = big32(head[2]);
    for (uint32_t i = 0; i < count && i < 64; i++) {
        uint32_t entry[2], blob[2]; /* type, offset; magic, length */
        if (!read_at(fd, base + sizeof head + i * sizeof entry, entry, sizeof entry)) return;
        uint64_t at = base + big32(entry[1]);
        if (!read_at(fd, at, blob, sizeof blob)) return;
        uint32_t magic = big32(blob[0]), length = big32(blob[1]);
        if (magic == DIRECTORY_MAGIC) {
            code_directory d;
            if (!read_at(fd, at, &d, sizeof d)) return;
            out->flags |= big32(d.flags);
            if (d.platform) out->platform = true;
        } else if (magic == ENTITLEMENTS_MAGIC && length > sizeof blob &&
                   length < MAX_ENTITLEMENTS) {
            size_t size = length - sizeof blob;
            char *xml = rt_scratch_alloc(memory, size + 1);
            if (!xml || !read_at(fd, at + sizeof blob, xml, size)) return;
            xml[size] = '\0';
            out->allows_variables =
                has_entitlement(xml, "com.apple.security.cs.allow-dyld-environment-variables");
            out->allows_libraries =
                has_entitlement(xml, "com.apple.security.cs.disable-library-validation");
        }
    }
}

static bool library_has(cpu_type_t type, bool arm64e) {
#ifdef RT_LIBRARY_ARM64E
    if (type == CPU_TYPE_ARM64 && arm64e) return true;
#endif
    return type == CPU_TYPE_ARM64 && !arm64e;
}

static void read_image(int fd, uint64_t base, rt_scratch *memory, image *out) {
    struct mach_header_64 h;
    memset(out, 0, sizeof *out);
    if (!read_at(fd, base, &h, sizeof h)) return;
    if (h.magic == MH_MAGIC || h.magic == MH_CIGAM) { /* 32 bits */
        out->readable = out->other_arch = true;
        return;
    }
    if (h.magic != MH_MAGIC_64 || h.filetype != MH_EXECUTE || h.sizeofcmds > MAX_COMMANDS) return;
    cpu_subtype_t subtype = h.cpusubtype & (cpu_subtype_t)~CPU_SUBTYPE_MASK;
    out->arm64e = h.cputype == CPU_TYPE_ARM64 && subtype != CPU_SUBTYPE_ARM64_ALL &&
                  subtype != CPU_SUBTYPE_ARM64_V8;
    out->other_arch = !library_has(h.cputype, out->arm64e);

    char *commands = rt_scratch_alloc(memory, h.sizeofcmds);
    if (!commands || !read_at(fd, base + sizeof h, commands, h.sizeofcmds)) return;
    for (uint32_t at = 0, i = 0; i < h.ncmds; i++) {
        struct load_command c;
        if (h.sizeofcmds - at < sizeof c) return;
        memcpy(&c, commands + at, sizeof c);
        if (c.cmdsize < sizeof c || c.cmdsize > h.sizeofcmds - at) return;
        if (c.cmd == LC_LOAD_DYLINKER) {
            out->has_dyld = true;
        } else if (c.cmd == LC_SEGMENT_64 && c.cmdsize >= sizeof(struct segment_command_64)) {
            struct segment_command_64 s;
            memcpy(&s, commands + at, sizeof s);
            if (strncmp(s.segname, "__RESTRICT", sizeof s.segname) == 0) {
                out->restricted_segment = true;
            }
        } else if (c.cmd == LC_CODE_SIGNATURE) {
            struct linkedit_data_command s;
            if (c.cmdsize < sizeof s) return;
            memcpy(&s, commands + at, sizeof s);
            read_signature(fd, base + s.dataoff, memory, out);
        }
        at += c.cmdsize;
    }
    out->readable = true;
}

static rt_program blind(rt_gap_reason reason, bool keeps_env) {
    rt_program p = {RT_PROGRAM_BLIND, reason, keeps_env, NULL, 0};
    return p;
}

static rt_program judge(const image *im) {
    static const rt_program loads = {RT_PROGRAM_LOADS, RT_GAP_INJECT, false, NULL, 0};
    bool runtime = im->flags & FLAG_RUNTIME;
    if (!im->readable) return blind(RT_GAP_PROTECTED, false);
    if (im->platform || im->restricted_segment || im->flags & FLAG_RESTRICT) {
        return blind(RT_GAP_PROTECTED, false);
    }
    if (im->other_arch) return blind(im->arm64e ? RT_GAP_PROTECTED : RT_GAP_ARCH, false);
    if (!im->has_dyld) return blind(RT_GAP_STATIC, false);
    if (runtime && !im->allows_variables) return blind(RT_GAP_PROTECTED, false);
    /* dyld skips libraries that fail this check instead of ending the program. */
    if (im->flags & FLAG_LIBRARY_VALIDATION || (runtime && !im->allows_libraries)) {
        return blind(RT_GAP_PROTECTED, true);
    }
    return loads;
}

/*
 * Which slice for arm64 will run depends on the machine: the worst one counts. A caller can also
 * ask for the one for Intel processors. Then our library is empty, and a gap says that the program
 * did not report.
 */
static rt_program inspect_fat(int fd, uint32_t magic, uint32_t count, rt_scratch *memory) {
    bool wide = magic == FAT_MAGIC_64;
    rt_program worst = {RT_PROGRAM_NONE, RT_GAP_ARCH, false, NULL, 0};
    bool has_other = false;
    if (count > 32) return worst; /* a Java class has the same magic number */
    for (uint32_t i = 0; i < count; i++) {
        struct fat_arch_64 a64;
        struct fat_arch a32;
        uint64_t offset;
        uint32_t type;
        if (wide) {
            if (!read_at(fd, sizeof(struct fat_header) + i * sizeof a64, &a64, sizeof a64)) break;
            type = big32((uint32_t)a64.cputype);
            offset = OSSwapBigToHostInt64(a64.offset);
        } else {
            if (!read_at(fd, sizeof(struct fat_header) + i * sizeof a32, &a32, sizeof a32)) break;
            type = big32((uint32_t)a32.cputype);
            offset = big32(a32.offset);
        }
        if (type == (uint32_t)CPU_TYPE_X86_64) has_other = true;
        if (type != (uint32_t)CPU_TYPE_ARM64) continue;
        image im;
        read_image(fd, offset, memory, &im);
        rt_program p = judge(&im);
        if (worst.kind == RT_PROGRAM_NONE || p.kind == RT_PROGRAM_BLIND) worst = p;
        if (p.kind == RT_PROGRAM_BLIND && !p.keeps_env) break;
    }
    if (worst.kind == RT_PROGRAM_NONE && has_other) return blind(RT_GAP_ARCH, false);
    return worst;
}

/*
 * For the kernel the line ends where it ends or where a comment begins, and it splits the rest
 * at blanks. It refuses a file without such an end in its first bytes.
 */
static void split_script_line(char *line, size_t size, rt_scratch *memory, rt_program *out) {
    char **words = rt_scratch_alloc(memory, (SCRIPT_LINE / 2 + 1) * sizeof *words);
    size_t count = 0, end = 2;
    while (end < size && line[end] != '\n' && line[end] != '#') end++;
    if (!words || end == size) return;
    line[end] = '\0';
    for (char *p = line + 2;;) {
        p += strspn(p, " \t");
        if (!*p) break;
        words[count++] = p;
        p += strcspn(p, " \t");
        if (*p) *p++ = '\0';
    }
    words[count] = NULL;
    if (count == 0) return;
    out->kind = RT_PROGRAM_SCRIPT;
    out->interpreter = words;
    out->interpreter_words = count;
}

static void inspect_file(int fd, rt_scratch *memory, rt_program *out) {
    char *head = rt_scratch_alloc(memory, SCRIPT_LINE + 1);
    if (!head) return;
    ssize_t n = rt_pread(fd, head, SCRIPT_LINE, 0);
    if (n < 4) return;
    head[n] = '\0';
    if (head[0] == '#' && head[1] == '!') {
        split_script_line(head, (size_t)n, memory, out);
        return;
    }
    uint32_t magic, count;
    memcpy(&magic, head, sizeof magic);
    if (magic == MH_MAGIC_64 || magic == MH_MAGIC || magic == MH_CIGAM) {
        image im;
        read_image(fd, 0, memory, &im);
        *out = judge(&im);
    } else if (n >= (ssize_t)sizeof(struct fat_header) &&
               (big32(magic) == FAT_MAGIC || big32(magic) == FAT_MAGIC_64)) {
        memcpy(&count, head + sizeof magic, sizeof count);
        *out = inspect_fat(fd, big32(magic), big32(count), memory);
    }
}

void rt_program_inspect(const char *path, rt_scratch *memory, rt_program *out) {
    struct stat st;
    memset(out, 0, sizeof *out);
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || access(path, X_OK) != 0) return;
    int fd = rt_open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) { /* executable but not readable: nothing to base a decision on */
        *out = blind(RT_GAP_PROTECTED, false);
        return;
    }
    inspect_file(fd, memory, out);
    rt_close(fd);
    if ((out->kind == RT_PROGRAM_LOADS || out->kind == RT_PROGRAM_BLIND) &&
        (st.st_mode & (S_ISUID | S_ISGID) || st.st_flags & SF_RESTRICTED)) {
        *out = blind(RT_GAP_PROTECTED, false);
    }
}
