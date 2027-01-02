/*
 * Loading our library into a new process. Detours puts it into the import table of
 * the program, so the loader brings it in first, before any code of the program runs.
 * It also means that a program cannot start if the loader refuses our library. That
 * must never happen, so everything that could refuse it is checked beforehand.
 */
#include "library.h"

#include "detours.h"

#include <string.h>
#include <winioctl.h>

const GUID RT_PAYLOAD_GUID = {
    0x4d0b7a0e, 0x6c1f, 0x4f0b, {0x9b, 0x57, 0x3e, 0x1c, 0x52, 0x8a, 0x77, 0x10}};

#define SHARE_ALL (FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)

/* FILE_REMOTE_DEVICE, which only the headers for drivers have. */
#define REMOTE_DEVICE 0x10

/* Taken from kernelbase.dll to not bring advapi32.dll into every program. */
static struct {
    BOOL(WINAPI *open_process_token)(HANDLE, DWORD, HANDLE *);
    BOOL(WINAPI *duplicate_token)(HANDLE, SECURITY_IMPERSONATION_LEVEL, HANDLE *);
    BOOL(WINAPI *get_token_information)(HANDLE, TOKEN_INFORMATION_CLASS, void *, DWORD, DWORD *);
    BOOL(WINAPI *get_file_security)
    (const wchar_t *, SECURITY_INFORMATION, PSECURITY_DESCRIPTOR, DWORD, DWORD *);
    BOOL(WINAPI *access_check)
    (PSECURITY_DESCRIPTOR, HANDLE, DWORD, GENERIC_MAPPING *, PRIVILEGE_SET *, DWORD *, DWORD *,
     BOOL *);
} security;

static void find(HMODULE module, const char *name, void *function) {
    FARPROC found = GetProcAddress(module, name);
    CopyMemory(function, &found, sizeof found);
}

void rt_inject_load(void) {
    HMODULE base = GetModuleHandleW(L"kernelbase.dll");
    rt_nt_load();
    if (!base) return;
    find(base, "OpenProcessToken", &security.open_process_token);
    find(base, "DuplicateToken", &security.duplicate_token);
    find(base, "GetTokenInformation", &security.get_token_information);
    find(base, "GetFileSecurityW", &security.get_file_security);
    find(base, "AccessCheck", &security.access_check);
}

/* Who may do what with a file, in one piece. */
typedef union description {
    SECURITY_DESCRIPTOR_RELATIVE head;
    char space[4096];
} description;

static bool describe(const char *library, description *out) {
    wchar_t path[RT_LIBRARY_MAX];
    DWORD needed;
    size_t i = 0;
    do path[i] = (unsigned char)library[i];
    while (library[i++]);
    return security.get_file_security &&
           security.get_file_security(path,
                                      OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                                          DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION,
                                      out, sizeof *out, &needed);
}

/* Without a label a file counts as one of an ordinary program. */
static bool has_low_label(const char *library) {
    description file;
    if (!describe(library, &file)) return true;
    if (!file.head.Sacl) return false;
    const ACL *list = (const ACL *)(const void *)(file.space + file.head.Sacl);
    const SYSTEM_MANDATORY_LABEL_ACE *label = (const void *)(list + 1);
    if (!list->AceCount || label->Header.AceType != SYSTEM_MANDATORY_LABEL_ACE_TYPE) return false;
    const SID *level = (const SID *)(const void *)&label->SidStart;
    return level->SubAuthority[0] < (DWORD)SECURITY_MANDATORY_MEDIUM_RID;
}

/* Sandboxed processes often cannot read files outside a few directories. */
static bool can_read(HANDLE process, const char *library) {
    description file;
    HANDLE primary, token;
    PRIVILEGE_SET privileges;
    GENERIC_MAPPING mapping = {FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE,
                               FILE_ALL_ACCESS};
    DWORD size = sizeof privileges, granted;
    BOOL allowed = FALSE;

    if (!security.open_process_token || !security.duplicate_token || !security.access_check ||
        !describe(library, &file)) {
        return false;
    }
    if (!security.open_process_token(process, TOKEN_QUERY | TOKEN_DUPLICATE, &primary)) {
        return false;
    }
    if (security.duplicate_token(primary, SecurityIdentification, &token)) {
        if (!security.access_check(&file, token, FILE_GENERIC_READ | FILE_GENERIC_EXECUTE, &mapping,
                                   &privileges, &size, &granted, &allowed)) {
            allowed = FALSE;
        }
        CloseHandle(token);
    }
    CloseHandle(primary);
    return allowed != FALSE;
}

static bool logon_of(HANDLE process, LUID *logon) {
    HANDLE token;
    TOKEN_STATISTICS numbers;
    DWORD size;
    if (!security.open_process_token || !security.get_token_information ||
        !security.open_process_token(process, TOKEN_QUERY, &token)) {
        return false;
    }
    BOOL ok = security.get_token_information(token, TokenStatistics, &numbers, sizeof numbers,
                                             &size);
    CloseHandle(token);
    if (ok) *logon = numbers.AuthenticationId;
    return ok != FALSE;
}

/*
 * A directory without a name in ASCII has one that exists only where the user of Runtell
 * is logged on, see observer.c. A process that was logged on apart from that, as another
 * user for example, would look for our library in vain and not start.
 */
static bool knows_name(HANDLE process, const char *library) {
    LUID ours, theirs;
    if (strncmp(library, RT_LIBRARY_ALIAS, sizeof RT_LIBRARY_ALIAS - 1) != 0) return true;
    return logon_of(GetCurrentProcess(), &ours) && logon_of(process, &theirs) &&
           ours.LowPart == theirs.LowPart && ours.HighPart == theirs.HighPart;
}

/* Some programs, browsers for example, let in only libraries signed by Microsoft. */
static bool only_signed(HANDLE process) {
    PROCESS_MITIGATION_BINARY_SIGNATURE_POLICY policy;
    return GetProcessMitigationPolicy(process, ProcessSignaturePolicy, &policy, sizeof policy) &&
           (policy.MicrosoftSignedOnly || policy.StoreSignedOnly);
}

/*
 * A program can refuse libraries from another computer, and those that programs with few
 * rights could have written. The second rule also refuses everything from other computers.
 */
static bool refuses_place(HANDLE process, const char *library) {
    PROCESS_MITIGATION_IMAGE_LOAD_POLICY policy;
    IO_STATUS_BLOCK io;
    struct {
        DEVICE_TYPE type;
        ULONG characteristics;
    } device = {0, 0};
    if (!GetProcessMitigationPolicy(process, ProcessImageLoadPolicy, &policy, sizeof policy) ||
        (!policy.NoRemoteImages && !policy.NoLowMandatoryLabelImages)) {
        return false;
    }
    if (policy.NoLowMandatoryLabelImages && has_low_label(library)) return true;
    HANDLE file = CreateFileA(library, FILE_READ_ATTRIBUTES, SHARE_ALL, NULL, OPEN_EXISTING, 0,
                              NULL);
    if (file == INVALID_HANDLE_VALUE) return true;
    NTSTATUS status = rt_nt.query_volume(file, &io, &device, sizeof device, RT_INFO_DEVICE);
    CloseHandle(file);
    return !NT_SUCCESS(status) || device.characteristics & REMOTE_DEVICE;
}

static int failure(void) {
    return GetLastError() == ERROR_ACCESS_DENIED ? RT_GAP_PROTECTED : RT_GAP_INJECT;
}

int rt_inject(HANDLE process, DWORD pid, const rt_payload *payload) {
    USHORT machine, native;
    if (!IsWow64Process2(process, &machine, &native)) return failure();
    if (machine == IMAGE_FILE_MACHINE_UNKNOWN) machine = native;
    if (native == IMAGE_FILE_MACHINE_ARM64) return RT_GAP_ARCH;

    const char *library, *ours;
    bool same;
    if (machine == IMAGE_FILE_MACHINE_AMD64) {
        library = payload->library64;
        ours = payload->library32;
        same = sizeof(void *) == 8;
    } else if (machine == IMAGE_FILE_MACHINE_I386) {
        library = payload->library32;
        ours = payload->library64;
        same = sizeof(void *) == 4;
    } else {
        return RT_GAP_ARCH;
    }
    if (!library[0]) return RT_GAP_ARCH;
    if (only_signed(process) || !knows_name(process, library) || !can_read(process, library) ||
        refuses_place(process, library)) {
        return RT_GAP_PROTECTED;
    }

    if (!DetourCopyPayloadToProcess(process, &RT_PAYLOAD_GUID, payload, sizeof *payload)) {
        return failure();
    }
    bool ok;
    if (same) {
        ok = DetourUpdateProcessWithDll(process, &library, 1);
    } else {
#ifdef _WIN64
        (void)pid;
        (void)ours;
        ok = rt_import_into_32(process, library);
#else
        /*
         * A 32-bit program cannot reach the memory of a 64-bit one. Detours starts a
         * 64-bit rundll32 that loads our library and calls its first export to do the
         * work. It derives the name of that library from the name of our own.
         */
        ok = DetourProcessViaHelperDllsW(pid, 1, &ours, CreateProcessW);
#endif
    }
    return ok ? RT_LOADED : failure();
}
