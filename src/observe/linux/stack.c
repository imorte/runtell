#include "stack.h"
#include "library/report.h"
#include "remote.h"

#include "runtell/event.h"

#include <elf.h>
#include <errno.h>
#include <limits.h>
#include <linux/ptrace.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/user.h>
#include <unistd.h>

#define PRELOAD "LD_PRELOAD="
#define PRELOAD_LENGTH (sizeof PRELOAD - 1)

/* The system allows fewer arguments and variables. */
#define WORDS_LIMIT (1u << 22)

/* ---- Registers ---- */

typedef union registers {
    struct user_regs_struct native;
    uint32_t small[18]; /* of a program with 32 bits */
} registers;

#if defined(__x86_64__)
#define STACK_POINTER rsp
#define SMALL_STACK_POINTER 15
#else
#define STACK_POINTER sp
#define SMALL_STACK_POINTER 13
#endif

static bool get_registers(pid_t tid, registers *r, bool *native) {
    struct iovec area = {r, sizeof *r};
    if (syscall(SYS_ptrace, PTRACE_GETREGSET, (long)tid, NT_PRSTATUS, &area) != 0) return false;
    *native = area.iov_len == sizeof r->native;
    return true;
}

static bool move_stack_pointer(pid_t tid, uint64_t pointer) {
    registers r;
    bool native;
    struct iovec area = {&r, sizeof r.native};
    if (!get_registers(tid, &r, &native) || !native) return false;
    r.native.STACK_POINTER = pointer;
    return syscall(SYS_ptrace, PTRACE_SETREGSET, (long)tid, NT_PRSTATUS, &area) == 0;
}

/* ---- Reading ---- */

/* Makes sure that word `i` is there. */
static bool reach(pid_t tid, rt_stack *s, size_t i) {
    const size_t word = s->native ? 8 : 4;
    while (i >= s->count) {
        uint32_t bytes[1024];
        if (s->count >= WORDS_LIMIT) return false;
        ssize_t n = rt_remote_some(tid, s->pointer + s->count * word, bytes, sizeof bytes);
        if (n < (ssize_t)word) return false;
        size_t more = (size_t)n / word;
        if (s->count + more > s->capacity) {
            size_t capacity = (s->count + more) * 2;
            uint64_t *words = realloc(s->words, capacity * sizeof *words);
            if (!words) return false;
            s->words = words;
            s->capacity = capacity;
        }
        if (s->native) memcpy(s->words + s->count, bytes, more * word);
        for (size_t k = 0; !s->native && k < more; k++) s->words[s->count + k] = bytes[k];
        s->count += more;
    }
    return true;
}

static bool read_stack(pid_t tid, rt_stack *s) {
    registers r;
    if (!get_registers(tid, &r, &s->native)) return false;
    s->pointer = s->native ? r.native.STACK_POINTER : r.small[SMALL_STACK_POINTER];
    if (!reach(tid, s, 0) || s->words[0] > WORDS_LIMIT) return false;
    size_t i = (size_t)s->words[0] + 2;
    s->variables = i;
    if (!reach(tid, s, i) || s->words[i - 1]) return false;
    while (s->words[i]) {
        if (!reach(tid, s, ++i)) return false;
    }
    s->numbers = ++i;
    do {
        if (!reach(tid, s, i + 1)) return false;
        i += 2;
    } while (s->words[i - 2] != AT_NULL);
    s->count = i;
    s->end = s->pointer + i * (s->native ? 8 : 4);
    return true;
}

bool rt_stack_read(pid_t tid, rt_stack *s) {
    memset(s, 0, sizeof *s);
    if (read_stack(tid, s)) return true;
    int error = errno;
    free(s->words);
    memset(s, 0, sizeof *s);
    errno = error;
    return false;
}

void rt_stack_free(rt_stack *s) {
    free(s->words);
    s->words = NULL;
}

uint64_t rt_stack_number(const rt_stack *s, uint64_t type) {
    for (size_t i = s->numbers; i < s->count; i += 2) {
        if (s->words[i] == type) return s->words[i + 1];
    }
    return 0;
}

/* ---- Environment ---- */

/* Reads one string after the other, a page at a time. */
typedef struct reader {
    pid_t tid;
    uint64_t address; /* of what follows */
    size_t left;      /* bytes that are already here, the last ones of `part` */
    size_t size;
    char part[4096];
} reader;

/* -1 if it cannot be read. */
static int next_byte(reader *r) {
    if (r->left == 0) {
        ssize_t n = rt_remote_some(r->tid, r->address, r->part, sizeof r->part);
        if (n <= 0) return -1;
        r->left = r->size = (size_t)n;
    }
    r->address++;
    return (unsigned char)r->part[r->size - r->left--];
}

typedef struct buffer {
    char *data;
    size_t size;
    size_t capacity;
    bool failed;
} buffer;

static void add(buffer *b, int c) {
    if (b->size == b->capacity) {
        size_t capacity = b->capacity ? b->capacity * 4 : 1024;
        char *data = realloc(b->data, capacity);
        if (!data) b->failed = true;
        if (b->failed) return;
        b->data = data;
        b->capacity = capacity;
    }
    b->data[b->size++] = (char)c;
}

/*
 * The variable at `address` tells the loader what to load. Takes our library out of it, which
 * is always the last one. False if nothing remains.
 */
static bool clean_preload(pid_t tid, uint64_t address, const char *library) {
    char text[PATH_MAX], *value = text + PRELOAD_LENGTH;
    size_t size = strlen(library);
    if (!size || !rt_remote_path(tid, address, text)) return true;
    size_t length = strlen(value);
    if (length < size || strcmp(value + length - size, library) != 0) return true;
    if (length == size) return false;
    size_t before = PRELOAD_LENGTH + length - size - 1;
    if (text[before] == ':') rt_remote_write(tid, address + before, "", 1);
    return true;
}

/* These let the loader print what it does, or make somebody else see what it loads. */
static bool is_for_loader(const char *name) {
    static const char *const names[] = {"LD_DEBUG", "LD_TRACE_LOADED_OBJECTS", "LD_AUDIT"};
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
        if (strcmp(name, names[i]) == 0) return true;
    }
    return false;
}

char *rt_stack_variables(pid_t tid, rt_stack *s, const char *library, size_t *size) {
    reader r = {.tid = tid};
    buffer b = {0};
    size_t kept = s->variables, i = kept;
    int c = 0;
    add(&b, 0); /* so that there is some memory even without variables */
    b.size = 0;
    for (; s->words[i] && c >= 0 && !b.failed; i++) {
        size_t name = b.size;
        s->words[kept++] = s->words[i];
        if (r.address != s->words[i]) r.left = 0;
        r.address = s->words[i];
        while ((c = next_byte(&r)) > 0 && c != '=') add(&b, c);
        add(&b, '\0');
        if (c != '=' || b.failed) { /* not a variable, and could be anything */
            b.size = name;
            continue;
        }
        bool keep = rt_env_value_is_harmless(b.data + name, b.size - 1 - name);
        s->loader_talks |= is_for_loader(b.data + name);
        if (strcmp(b.data + name, "LD_PRELOAD") == 0) {
            if (clean_preload(tid, s->words[i], library)) {
                s->preload = kept - 1; /* the last one counts */
            } else {
                b.size = name;
                kept--;
            }
        }
        if (keep) b.data[b.size - 1] = '=';
        while ((c = next_byte(&r)) > 0) {
            if (keep) add(&b, c);
        }
        if (keep) add(&b, '\0');
    }
    explicit_bzero(&r, sizeof r);
    if (c < 0 || b.failed) {
        free(b.data);
        return NULL;
    }
    if (kept < i) {
        memmove(s->words + kept, s->words + i, (s->count - i) * sizeof *s->words);
        s->count -= i - kept;
        s->numbers -= i - kept;
        s->changed = true;
    }
    *size = b.size;
    return b.data;
}

char *rt_environment(pid_t pid, size_t *size) {
    size_t length;
    char *text = rt_remote_text(pid, "environ", &length), *to = text;
    if (!text) return NULL;
    for (char *entry = text, *next; entry < text + length; entry = next) {
        char *equals = strchr(entry, '=');
        next = entry + strlen(entry) + 1;
        if (!equals) continue;
        size_t name = (size_t)(equals - entry);
        if (rt_env_value_is_harmless(entry, name)) name = strlen(entry);
        memmove(to, entry, name);
        to += name;
        *to++ = '\0';
    }
    *size = (size_t)(to - text);
    explicit_bzero(to, length - *size);
    return text;
}

/* ---- Writing ---- */

/* `text` holds PATH_MAX * 2 bytes. Returns its size, or 0 if there is no room. */
static size_t preload_text(pid_t tid, const rt_stack *s, const char *library, char *text) {
    size_t length = PRELOAD_LENGTH, size = strlen(library) + 1;
    memcpy(text, PRELOAD, PRELOAD_LENGTH);
    if (s->preload) {
        if (!rt_remote_path(tid, s->words[s->preload], text)) return 0;
        length = strlen(text);
        if (length == PATH_MAX - 1) return 0; /* there may be more of it */
        text[length++] = ':';
    }
    memcpy(text + length, library, size);
    return length + size;
}

uint64_t rt_stack_write(pid_t tid, const rt_stack *s, const char *library) {
    char text[PATH_MAX * 2];
    rt_library_note note = {0};
    size_t text_size = 0, more = 0, entry = 0;
    if (!s->native) return 0;
    if (library) {
        text_size = preload_text(tid, s, library, text);
        if (!text_size) return 0;
        more = s->preload ? 0 : 2;
        entry = s->preload ? s->preload : s->numbers - 1;
    }
    /*
     * The new words come below the old ones, which make room for the note and the text. This
     * is written from the lowest address up: if there is no room below, nothing is changed.
     */
    size_t words_size = (s->count + more) * sizeof *s->words;
    uint64_t top = s->end;
    if (library) {
        top = (top - text_size) & ~(uint64_t)7;
        if (top % RT_PAGE < sizeof note) top -= sizeof note;
        top -= sizeof note;
    }
    uint64_t pointer = (top - words_size) & ~(uint64_t)15;
    unsigned char *bytes = calloc(1, (size_t)(s->end - pointer));
    uint64_t *words = (uint64_t *)(void *)bytes;
    if (!words) return 0;
    memcpy(words, s->words, s->count * sizeof *words);
    if (library) {
        note = (rt_library_note){~top, pointer + entry * sizeof *words,
                                 s->preload ? words[entry] : 0, 0};
        if (more) {
            memmove(words + entry + more, words + entry, (s->count - entry) * sizeof *words);
            words[entry + 1] = top + sizeof note;
        }
        words[entry] = top + sizeof note;
        memcpy(bytes + (top - pointer), &note, sizeof note);
        memcpy(bytes + (top - pointer) + sizeof note, text, text_size);
    }
    bool ok = rt_remote_write(tid, pointer, bytes, (size_t)(s->end - pointer)) &&
              move_stack_pointer(tid, pointer);
    free(bytes);
    return ok && library ? top : 0;
}
