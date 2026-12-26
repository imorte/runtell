/* Reports shared libraries. The loader itself tells us about them. */
#include "library.h"
#include "paths.h"

#include "detours.h"

#include <string.h>

#define LDR_LOADED 1
#define LDR_UNLOADED 2

static void report(const UNICODE_STRING *name) {
    rt_paths *p = rt_paths_take();
    if (!p) return;
    if (rt_path_of_dos_name(p, name)) {
        rt_utf8(p->first, p->wide, p->length);
        rt_file_event(rt_log_now(), RT_FILE_LOAD, RT_RESULT_OK, p->first, NULL, RT_EXISTED_UNKNOWN);
    }
    rt_paths_give(p);
}

/* ---- Hooks for libraries that may come later ---- */

static rt_late_library *const late[] = {&rt_logon,   &rt_service_control, &rt_rpc,  &rt_shell,
                                        &rt_sockets, &rt_lookups,         &rt_ucrt, &rt_msvcrt};
#define LATE (sizeof late / sizeof *late)

/*
 * GetProcAddress could make the loader do more than look up a name, and Detours compares all
 * names with all functions, which takes milliseconds for a C runtime. The names are sorted.
 */
static void *find_export(const char *base, const char *name) {
    const IMAGE_NT_HEADERS *nt =
        (const void *)(base + ((const IMAGE_DOS_HEADER *)(const void *)base)->e_lfanew);
    const IMAGE_DATA_DIRECTORY *place =
        &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!place->VirtualAddress) return NULL;
    const IMAGE_EXPORT_DIRECTORY *exports = (const void *)(base + place->VirtualAddress);
    const DWORD *names = (const void *)(base + exports->AddressOfNames);
    const DWORD *functions = (const void *)(base + exports->AddressOfFunctions);
    const WORD *numbers = (const void *)(base + exports->AddressOfNameOrdinals);
    size_t from = 0, to = exports->NumberOfNames;
    while (from < to) {
        size_t middle = (from + to) / 2;
        int order = strcmp(name, base + names[middle]);
        if (order == 0) {
            DWORD at = functions[numbers[middle]];
            /* Inside of the table is the name of a function in another library. */
            return at - place->VirtualAddress < place->Size ? NULL : (void *)(base + at);
        }
        if (order < 0) to = middle;
        else from = middle + 1;
    }
    return NULL;
}

static void attach(rt_late_library *library, void *base, const UNICODE_STRING *name) {
    size_t length = wcslen(library->name);
    if (name->Length != length * sizeof(wchar_t) || library->base ||
        !rt_starts_with(name->Buffer, length, library->name)) {
        return;
    }
    const rt_late_hook *hooks = library->hooks;
    bool missing = false;
    library->base = base;
    for (size_t i = 0; i < library->count; i++) {
        *hooks[i].original = find_export(base, hooks[i].name);
        if (!*hooks[i].original) missing = true;
    }
    /* No other thread can be running this code: the loader has only just mapped it. */
    LONG error = DetourTransactionBegin();
    if (!error) {
        DetourUpdateThread(GetCurrentThread());
        for (size_t i = 0; i < library->count; i++) {
            if (*hooks[i].original && hooks[i].hook) {
                DetourAttach(hooks[i].original, hooks[i].hook);
            }
        }
        error = DetourTransactionCommit(); /* also tells if an attach has failed */
    }
    if (library->lost && (error || missing)) rt_log_gap(RT_GAP_INJECT, library->lost);
}

/* The hooks go with the library. If it comes back, it is hooked again. */
static void forget(rt_late_library *library) {
    for (size_t i = 0; i < library->count; i++) *library->hooks[i].original = NULL;
    library->base = NULL;
}

/* ---- */

static void found(void *base, const UNICODE_STRING *path, const UNICODE_STRING *name) {
    for (size_t i = 0; i < LATE; i++) attach(late[i], base, name);
    rt_services_found_module(path);
}

/* Called while the loader holds its lock, so nothing here may wait for anything. */
static void CALLBACK on_loaded(ULONG reason, const rt_dll_loaded *data, void *context) {
    (void)context;
    for (size_t i = 0; reason == LDR_UNLOADED && i < LATE; i++) {
        if (late[i]->base == data->base) forget(late[i]);
    }
    if (reason != LDR_LOADED) return;
    DWORD error = GetLastError();
    report(data->full_name);
    found(data->base, data->full_name, data->base_name);
    SetLastError(error);
}

void rt_modules_start(HINSTANCE self) {
    /*
     * The loader maps all libraries that the program needs before it initialises the
     * first one, which is ours. So this list has all of them, and the loader's lock,
     * which is held during initialisation, keeps it from changing.
     */
    PEB *peb = NtCurrentTeb()->ProcessEnvironmentBlock;
    LIST_ENTRY *head = &peb->Ldr->InMemoryOrderModuleList;
    bool program = true; /* the first entry */
    for (LIST_ENTRY *at = head->Flink; at != head; at = at->Flink) {
        const LDR_DATA_TABLE_ENTRY *entry =
            CONTAINING_RECORD(at, LDR_DATA_TABLE_ENTRY, InMemoryOrderLinks);
        if (entry->DllBase != (void *)self) {
            /* The base name comes right after the full name. */
            const UNICODE_STRING *name = &entry->FullDllName + 1;
            if (!program) report(&entry->FullDllName);
            found(entry->DllBase, &entry->FullDllName, name);
        }
        program = false;
    }
    void *cookie;
    if (rt_nt.register_dll_callback) rt_nt.register_dll_callback(0, on_loaded, NULL, &cookie);
}
