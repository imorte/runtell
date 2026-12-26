#include "environment.h"

#include "text.h"

#include "runtell/event.h"

#include <string.h>

/*
 * Where a process has its variables, as 64-bit Windows sees it. Every process has this, a
 * 32-bit one gets its own form of it only when it begins to run.
 */
#define PEB_PARAMETERS 0x20
#define PARAMETERS_ENVIRONMENT 0x80
#define PARAMETERS_ENVIRONMENT_SIZE 0x3f0

#define MOST_BYTES ((uint64_t)16 * 1024 * 1024) /* anything larger is a mistake */

#ifdef _WIN64

static uint64_t find_peb(HANDLE process) {
    PROCESS_BASIC_INFORMATION basic;
    return NT_SUCCESS(rt_nt.query_process(process, ProcessBasicInformation, &basic, sizeof basic,
                                          NULL))
               ? (uint64_t)basic.PebBaseAddress
               : 0;
}

static bool read(HANDLE process, uint64_t address, void *data, size_t size) {
    return ReadProcessMemory(process, (const void *)address, data, size, NULL) != 0;
}

#else

static uint64_t find_peb(HANDLE process) {
    struct {
        NTSTATUS status;
        uint64_t peb;
        uint64_t rest[4];
    } basic;
    return rt_nt.query_process64 &&
                   NT_SUCCESS(rt_nt.query_process64(process, ProcessBasicInformation, &basic,
                                                    sizeof basic, NULL))
               ? basic.peb
               : 0;
}

static bool read(HANDLE process, uint64_t address, void *data, size_t size) {
    return rt_nt.read_memory64 &&
           NT_SUCCESS(rt_nt.read_memory64(process, address, data, size, NULL));
}

#endif

/* Returns the length of the name, or 0 if this is not a variable, such as =C:=C:\dir. */
static size_t name_length(const wchar_t *entry, size_t count) {
    for (size_t i = 0; i < count; i++) {
        if (entry[i] == L'=') return i;
    }
    return 0;
}

static size_t entry_length(const wchar_t *entry, size_t most) {
    size_t n = 0;
    while (n < most && entry[n]) n++;
    return n;
}

const char **rt_list_variables(const wchar_t *block, size_t units) {
    size_t names = 0, text = 0, length;
    for (size_t i = 0; i < units && block[i]; i += length + 1) {
        length = entry_length(block + i, units - i);
        names++;
    }
    size_t head = (names + 1) * sizeof(char *);
    const char **list = VirtualAlloc(NULL, head + RT_UTF8_SIZE(units), MEM_COMMIT | MEM_RESERVE,
                                     PAGE_READWRITE);
    if (!list) return NULL;
    char *out = (char *)list + head;
    names = 0;
    for (size_t i = 0; i < units && block[i]; i += length + 1) {
        length = entry_length(block + i, units - i);
        size_t name = name_length(block + i, length);
        if (!name) continue;
        list[names++] = out + text;
        size_t n = rt_utf8_name(out + text, block + i, name);
        if (rt_env_value_is_harmless(out + text, n)) {
            n += rt_utf8(out + text + n, block + i + name, length - name);
        }
        text += n + 1;
    }
    list[names] = NULL;
    return list;
}

const char **rt_read_environment(HANDLE process) {
    uint64_t peb = find_peb(process), parameters = 0, address = 0, size = 0;
    if (!peb || !read(process, peb + PEB_PARAMETERS, &parameters, sizeof parameters) ||
        !parameters ||
        !read(process, parameters + PARAMETERS_ENVIRONMENT, &address, sizeof address) ||
        !read(process, parameters + PARAMETERS_ENVIRONMENT_SIZE, &size, sizeof size) || !address ||
        size > MOST_BYTES) {
        return NULL;
    }
    /* One more, so that there is a zero at the end in any case. */
    wchar_t *block = VirtualAlloc(NULL, (size_t)size + sizeof *block, MEM_COMMIT | MEM_RESERVE,
                                  PAGE_READWRITE);
    if (!block) return NULL;
    const char **list = NULL;
    if (read(process, address, block, (size_t)size)) {
        list = rt_list_variables(block, (size_t)size / sizeof *block);
    }
    SecureZeroMemory(block, (size_t)size); /* the values are none of our business */
    VirtualFree(block, 0, MEM_RELEASE);
    return list;
}

void rt_free_environment(const char **variables) {
    if (variables) VirtualFree((void *)variables, 0, MEM_RELEASE);
}
