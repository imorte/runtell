/*
 * Programs of Cygwin, and Git Bash is made of them, do not give each other their variables the
 * way Windows does: a new one copies them from the memory of its parent, and Windows is told
 * only a few. Where they are is in a structure that CreateProcess gets in lpReserved2.
 */
#include "library.h"
#include "environment.h"

#include <string.h>

#define INTRO 0xaf00fa00u /* the last byte differs between versions */
#define TYPE_EXEC 1
#define TYPE_SPAWN 2
#define TYPE_FORK 3
#define FLAG_CYGWIN 2 /* the new program is one of Cygwin, too */

/* The beginning of `child_info`, the same for many years. */
typedef struct child_info {
    DWORD zero;
    DWORD size;
    DWORD intro;
    DWORD version;
    unsigned short type;
    void *heap;
    void *heap_end;
    unsigned char flags;
} child_info;

/* The beginning of `cygheap_exec_info`. */
typedef struct exec_info {
    int argc;
    char **argv;
    int envc;
    char **envp;
} exec_info;

#define MOST_VARIABLES 65536
#define MOST_BYTES ((size_t)16 * 1024 * 1024)

/* Unlike a pointer this cannot go wrong. */
static bool read(const void *address, void *data, size_t size) {
    return ReadProcessMemory(GetCurrentProcess(), address, data, size, NULL) != 0;
}

/*
 * A pointer to an exec_info is somewhere behind the beginning. Its place depends on the version,
 * but nothing else there leads to a list that has as many entries as the number before it says.
 */
static bool find_variables(const child_info *info, size_t size, exec_info *out) {
    for (size_t at = sizeof *info; at + sizeof(void *) <= size; at += sizeof(void *)) {
        const void *candidate;
        char *first, *last;
        memcpy(&candidate, (const char *)info + at, sizeof candidate);
        if (candidate && read(candidate, out, sizeof *out) && out->argc > 0 && out->argv &&
            out->envc > 0 && out->envc < MOST_VARIABLES && read(out->envp, &first, sizeof first) &&
            first && read(out->envp + out->envc, &last, sizeof last) && !last) {
            return true;
        }
    }
    return false;
}

/* The same variables as one block in the form that Windows uses. */
static const char **list_variables(const exec_info *info) {
    size_t size = 1, used = 0;
    for (int i = 0; info->envp[i]; i++) size += strlen(info->envp[i]) + 1;
    if (size > MOST_BYTES) return NULL;
    wchar_t *block = VirtualAlloc(NULL, size * sizeof *block, MEM_COMMIT | MEM_RESERVE,
                                  PAGE_READWRITE);
    if (!block) return NULL;
    for (int i = 0; info->envp[i]; i++) {
        const char *variable = info->envp[i];
        if (variable[0] == '!') continue; /* what Windows calls =C: */
        int n = MultiByteToWideChar(CP_UTF8, 0, variable, -1, block + used, (int)(size - used));
        if (n > 1) used += (size_t)n;
    }
    const char **list = rt_list_variables(block, used);
    SecureZeroMemory(block, size * sizeof *block);
    VirtualFree(block, 0, MEM_RELEASE);
    return list;
}

void rt_cygwin_look(const STARTUPINFOW *startup, rt_start *start) {
    const child_info *info = (const void *)startup->lpReserved2;
    const size_t size = startup->cbReserved2;
    exec_info found;
    if (!info || size < sizeof *info || (info->intro & 0xffffff00u) != INTRO) return;
    if (info->type == TYPE_FORK) start->variables_from = RT_SAME_VARIABLES;
    if ((info->type != TYPE_EXEC && info->type != TYPE_SPAWN) || !(info->flags & FLAG_CYGWIN)) {
        return;
    }
    start->variables_from = RT_GIVEN_VARIABLES;
    __try {
        if (find_variables(info, size, &found)) start->variables = list_variables(&found);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        /* Then nobody knows them. */
    }
}
