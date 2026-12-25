/* Reports shared libraries. The loader itself tells us about them. */
#include "library.h"
#include "paths.h"

#include "detours.h"

#include <string.h>

#define LDR_LOADED 1

static void report(const UNICODE_STRING *name) {
    rt_paths *p = rt_paths_take();
    if (!p) return;
    if (rt_path_of_dos_name(p, name)) {
        rt_utf8(p->first, p->wide, p->length);
        rt_file_event(rt_log_now(), RT_FILE_LOAD, RT_RESULT_OK, p->first, NULL);
    }
    rt_paths_give(p);
}

/* ---- Hooks for libraries that may come later ---- */

typedef struct search {
    const rt_late_hook *hooks;
    size_t count;
} search;

/* GetProcAddress could make the loader do more than look up a name. */
static BOOL CALLBACK find_export(void *context, ULONG ordinal, const char *name, void *code) {
    const search *s = context;
    (void)ordinal;
    for (size_t i = 0; name && code && i < s->count; i++) {
        if (strcmp(name, s->hooks[i].name) == 0) *s->hooks[i].original = code;
    }
    return TRUE;
}

void rt_attach_exports(HMODULE module, const UNICODE_STRING *name, const wchar_t *wanted,
                       const rt_late_hook *hooks, size_t count) {
    size_t length = wcslen(wanted);
    if (name->Length != length * sizeof(wchar_t) || *hooks[0].original ||
        !rt_starts_with(name->Buffer, length, wanted)) {
        return;
    }
    search s = {hooks, count};
    bool missing = false;
    DetourEnumerateExports(module, &s, find_export);
    /* No other thread can be running this code: the loader has only just mapped it. */
    LONG error = DetourTransactionBegin();
    if (!error) {
        DetourUpdateThread(GetCurrentThread());
        for (size_t i = 0; i < count; i++) {
            if (*hooks[i].original) DetourAttach(hooks[i].original, hooks[i].hook);
            else missing = true;
        }
        error = DetourTransactionCommit(); /* also tells if an attach has failed */
    }
    if (error || missing) rt_log_gap(RT_GAP_INJECT, RT_LOST_CHILDREN);
}

/* ---- */

/* Called while the loader holds its lock, so nothing here may wait for anything. */
static void CALLBACK on_loaded(ULONG reason, const rt_dll_loaded *data, void *context) {
    (void)context;
    if (reason != LDR_LOADED) return;
    DWORD error = GetLastError();
    report(data->full_name);
    rt_processes_found_module(data->base, data->base_name);
    rt_services_found_module(data->base, data->full_name, data->base_name);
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
            rt_processes_found_module(entry->DllBase, name);
            rt_services_found_module(entry->DllBase, &entry->FullDllName, name);
        }
        program = false;
    }
    void *cookie;
    if (rt_nt.register_dll_callback) rt_nt.register_dll_callback(0, on_loaded, NULL, &cookie);
}
