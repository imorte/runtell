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

static rt_late_library *const late[] = {&rt_logon, &rt_service_control, &rt_rpc, &rt_shell};
#define LATE (sizeof late / sizeof *late)

/* GetProcAddress could make the loader do more than look up a name. */
static BOOL CALLBACK find_export(void *context, ULONG ordinal, const char *name, void *code) {
    const rt_late_library *library = context;
    (void)ordinal;
    for (size_t i = 0; name && code && i < library->count; i++) {
        if (strcmp(name, library->hooks[i].name) == 0) *library->hooks[i].original = code;
    }
    return TRUE;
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
    DetourEnumerateExports(base, library, find_export);
    /* No other thread can be running this code: the loader has only just mapped it. */
    LONG error = DetourTransactionBegin();
    if (!error) {
        DetourUpdateThread(GetCurrentThread());
        for (size_t i = 0; i < library->count; i++) {
            if (*hooks[i].original) DetourAttach(hooks[i].original, hooks[i].hook);
            else missing = true;
        }
        error = DetourTransactionCommit(); /* also tells if an attach has failed */
    }
    if (error || missing) rt_log_gap(RT_GAP_INJECT, RT_LOST_CHILDREN);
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
