/*
 * The library that is loaded into every observed program. This runs before any code
 * of the program does, while the loader holds its lock.
 */
#include "library.h"

#include "detours.h"

#include <string.h>

rt_payload rt_settings;
DWORD rt_thread_slot;
DWORD rt_move_slot;
DWORD rt_script_slot;

static LONG install_hooks(void) {
    LONG error = DetourTransactionBegin();
    if (error) return error;
    DetourUpdateThread(GetCurrentThread());
    error = rt_files_attach();
    if (!error) error = rt_processes_attach();
    if (!error) error = rt_network_attach();
    if (!error) error = rt_variables_attach();
    if (error) {
        DetourTransactionAbort();
        return error;
    }
    return DetourTransactionCommit();
}

static void start(HINSTANCE self) {
    DWORD size = 0;
    void *payload = DetourFindPayloadEx(&RT_PAYLOAD_GUID, &size);
    if (!payload || size != sizeof rt_settings) return; /* Runtell itself */
    memcpy(&rt_settings, payload, sizeof rt_settings);
    DetourFreePayload(payload);
    if (rt_settings.size != sizeof rt_settings ||
        !rt_log_start(rt_settings.session, (HANDLE)(uintptr_t)rt_settings.section)) {
        return; /* The segment stays empty, so Runtell will notice. */
    }
    /* Only the first 64 slots are there in every thread from the beginning. */
    rt_thread_slot = TlsAlloc();
    rt_move_slot = TlsAlloc();
    rt_script_slot = TlsAlloc();
    if (rt_thread_slot >= TLS_MINIMUM_AVAILABLE || rt_move_slot >= TLS_MINIMUM_AVAILABLE ||
        rt_script_slot >= TLS_MINIMUM_AVAILABLE) {
        rt_log_gap(RT_GAP_INJECT, RT_LOST_ACTIONS);
        return;
    }
    LONG error = install_hooks();
    if (error) {
        /* A program can forbid itself to change code, which hooks need. */
        bool forbidden = error == ERROR_DYNAMIC_CODE_BLOCKED || error == ERROR_ACCESS_DENIED;
        rt_log_gap(forbidden ? RT_GAP_PROTECTED : RT_GAP_INJECT, RT_LOST_ACTIONS);
        return;
    }
    rt_modules_start(self);
}

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, void *reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH && !DetourIsHelperProcess()) {
        DWORD error = GetLastError();
        rt_inject_load();
        DetourRestoreAfterWith();
        start(self);
        SetLastError(error);
    }
    return TRUE; /* anything else would keep the program from starting */
}
