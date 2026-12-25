/* Reports shared libraries. The loader itself tells us about them. */
#include "library.h"
#include "paths.h"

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

/* Called while the loader holds its lock, so nothing here may wait for anything. */
static void CALLBACK on_loaded(ULONG reason, const rt_dll_loaded *data, void *context) {
    (void)context;
    if (reason != LDR_LOADED) return;
    DWORD error = GetLastError();
    report(data->full_name);
    rt_processes_found_module(data->base, data->base_name);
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
        if (!program && entry->DllBase != (void *)self) {
            report(&entry->FullDllName);
            /* The base name comes right after the full name. */
            rt_processes_found_module(entry->DllBase, &entry->FullDllName + 1);
        }
        program = false;
    }
    void *cookie;
    if (rt_nt.register_dll_callback) rt_nt.register_dll_callback(0, on_loaded, NULL, &cookie);
}
