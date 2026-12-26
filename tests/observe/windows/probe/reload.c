/*
 * Needs nothing but kernel32.dll, so that advapi32.dll and what comes with it can really be
 * unloaded. Then it loads them again and does what sc.exe does: "start <service>".
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <winsvc.h>

#include <stdio.h>
#include <string.h>

typedef SC_HANDLE(WINAPI *manager_function)(const char *, const char *, DWORD);
typedef SC_HANDLE(WINAPI *service_function)(SC_HANDLE, const char *, DWORD);
typedef BOOL(WINAPI *start_function)(SC_HANDLE, DWORD, const char **);

int main(int argc, char **argv) {
    HMODULE library = LoadLibraryW(L"advapi32.dll");
    if (!library || !FreeLibrary(library)) return 2;
    if (GetModuleHandleW(L"sechost.dll")) {
        printf("sechost.dll stays\n");
        return 3;
    }
    library = LoadLibraryW(L"advapi32.dll");
    if (argc < 3 || !library) return 2;
    if (strcmp(argv[1], "start") != 0) return 0;
    manager_function manager = (manager_function)(void *)GetProcAddress(library, "OpenSCManagerA");
    service_function service = (service_function)(void *)GetProcAddress(library, "OpenServiceA");
    start_function start = (start_function)(void *)GetProcAddress(library, "StartServiceA");
    if (!manager || !service || !start) return 2;
    SC_HANDLE all = manager(NULL, NULL, SC_MANAGER_CONNECT);
    SC_HANDLE one = all ? service(all, argv[2], SERVICE_START) : NULL;
    return one && start(one, 0, NULL) ? 0 : 1;
}
