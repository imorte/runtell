#include "paths.h"

#include <string.h>
#include <winioctl.h>

#ifndef SYMBOLIC_LINK_QUERY
#define SYMBOLIC_LINK_QUERY 1
#endif

/* ---- Buffers ---- */

#define POOL 4

static rt_paths pool[POOL];
static volatile LONG taken[POOL];

rt_paths *rt_paths_take(void) {
    for (int i = 0; i < POOL; i++) {
        if (!taken[i] && InterlockedExchange(&taken[i], 1) == 0) return &pool[i];
    }
    return VirtualAlloc(NULL, sizeof(rt_paths), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
}

void rt_paths_give(rt_paths *p) {
    if (p >= pool && p < pool + POOL) {
        InterlockedExchange(&taken[p - pool], 0);
    } else {
        VirtualFree(p, 0, MEM_RELEASE);
    }
}

/* ---- Drives ---- */

/*
 * Handles know their file as \Device\HarddiskVolume3\dir\file. The drive letters are
 * links to such devices.
 */
#define DEVICE_MAX 64

static wchar_t devices[26][DEVICE_MAX + 1]; /* always end with a zero */
static size_t device_lengths[26];
static volatile LONG devices_known;

static size_t read_link(const wchar_t *path, size_t count, wchar_t *target, size_t capacity) {
    UNICODE_STRING name, result;
    OBJECT_ATTRIBUTES attributes;
    HANDLE link;
    name.Buffer = (wchar_t *)path;
    name.Length = name.MaximumLength = (USHORT)(count * sizeof(wchar_t));
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (!NT_SUCCESS(rt_nt.open_link(&link, SYMBOLIC_LINK_QUERY, &attributes))) return 0;
    result.Buffer = target;
    result.Length = 0;
    result.MaximumLength = (USHORT)(capacity * sizeof(wchar_t));
    NTSTATUS status = rt_nt.query_link(link, &result, NULL);
    rt_nt.close(link);
    return NT_SUCCESS(status) ? result.Length / sizeof(wchar_t) : 0;
}

/* Threads may do this at the same time: they write the same values. */
static void find_devices(void) {
    if (devices_known) return;
    for (int i = 0; i < 26; i++) {
        wchar_t name[] = L"\\??\\A:";
        name[4] = (wchar_t)(L'A' + i);
        size_t length = read_link(name, 6, devices[i], DEVICE_MAX);
        /* The target of a drive made with subst is a directory, not a device. */
        device_lengths[i] = rt_starts_with(devices[i], length, L"\\Device\\") ? length : 0;
    }
    InterlockedExchange(&devices_known, 1);
}

/* ---- Names ---- */

static void cut(rt_paths *p, size_t from, size_t count) {
    memmove(p->wide + from, p->wide + from + count,
            (p->length - from - count) * sizeof(wchar_t));
    p->length -= count;
}

/* \Device\HarddiskVolume3\dir -> C:\dir */
static bool from_device(rt_paths *p) {
    if (rt_starts_with(p->wide, p->length, L"\\Device\\Mup\\")) {
        cut(p, 1, 10);
        p->wide[1] = L'\\';
        /* A mapped drive leaves parts like ;LanmanRedirector and ;Z:0000000000012345. */
        while (p->length > 2 && p->wide[2] == L';') {
            size_t end = 2;
            while (end < p->length && p->wide[end] != L'\\') end++;
            if (end == p->length) return false;
            cut(p, 2, end - 1);
        }
        return p->length > 2;
    }
    if (!rt_starts_with(p->wide, p->length, L"\\Device\\")) return false;
    find_devices();
    for (int i = 0; i < 26; i++) {
        size_t n = device_lengths[i];
        if (n && p->length > n && p->wide[n] == L'\\' &&
            rt_starts_with(p->wide, p->length, devices[i])) {
            cut(p, 2, n - 2);
            p->wide[0] = (wchar_t)(L'A' + i);
            p->wide[1] = L':';
            return true;
        }
    }
    if (rt_starts_with(p->wide, p->length, L"\\Device\\HarddiskVolume")) {
        /* A disk without a letter. This form is still a path that programs can open. */
        static const wchar_t root[] = L"\\\\?\\GLOBALROOT";
        const size_t n = sizeof root / sizeof *root - 1;
        if (p->length + n > RT_PATH_UNITS) return false;
        memmove(p->wide + n, p->wide, p->length * sizeof(wchar_t));
        memcpy(p->wide, root, n * sizeof(wchar_t));
        p->length += n;
        return true;
    }
    return false;
}

/* \??\Volume{...}\dir -> \Device\HarddiskVolume3\dir -> C:\dir */
static bool from_volume(rt_paths *p) {
    wchar_t device[DEVICE_MAX];
    size_t end = 4;
    while (end < p->length && p->wide[end] != L'\\') end++;
    size_t n = read_link(p->wide, end, device, DEVICE_MAX);
    if (end == p->length || n == 0 || n > end) return false;
    cut(p, 0, end - n);
    memcpy(p->wide, device, n * sizeof(wchar_t));
    return from_device(p);
}

static bool is_drive(const wchar_t *text, size_t count) {
    return count >= 3 && ((text[0] | 32) >= L'a' && (text[0] | 32) <= L'z') && text[1] == L':' &&
           text[2] == L'\\';
}

/*
 * What a 32-bit program calls System32 is another directory for it, except for a few
 * places that both kinds share. The program can switch this off, so if it managed to
 * open the file, better ask the handle.
 */
static void redirect(rt_paths *p) {
#ifndef _WIN64
    static const wchar_t *const shared[] = {L"\\catroot\\",  L"\\catroot2\\",
                                            L"\\driverstore\\", L"\\logfiles\\",
                                            L"\\drivers\\etc\\", L"\\spool\\"};
    wchar_t system[MAX_PATH]; /* C:\Windows\System32 */
    size_t length = GetSystemDirectoryW(system, MAX_PATH), windows = length - 8;
    if (length < 8 || length >= MAX_PATH) return;
    const wchar_t *rest = p->wide + length;
    if (rt_starts_with(p->wide, p->length, system) && (p->length == length || *rest == L'\\')) {
        for (size_t i = 0; i < sizeof shared / sizeof *shared; i++) {
            if (rt_starts_with(rest, p->length - length, shared[i])) return;
        }
        memcpy(p->wide + windows, L"SysWOW64", 8 * sizeof(wchar_t));
        p->redirected = true;
        return;
    }
    system[windows] = L'\0';
    if (rt_starts_with(p->wide, p->length, system) &&
        rt_starts_with(p->wide + windows, p->length - windows, L"Sysnative\\")) {
        cut(p, windows, 1);
        memcpy(p->wide + windows, L"System32", 8 * sizeof(wchar_t));
        p->redirected = true;
    }
#else
    (void)p;
#endif
}

static bool tidy(rt_paths *p) {
    bool file = false;
    if (rt_starts_with(p->wide, p->length, L"\\DosDevices\\")) {
        cut(p, 0, 8);
        memcpy(p->wide, L"\\??\\", 4 * sizeof(wchar_t));
    }
    if (rt_starts_with(p->wide, p->length, L"\\??\\GLOBALROOT\\")) cut(p, 0, 14);
    if (rt_starts_with(p->wide, p->length, L"\\??\\") ||
        rt_starts_with(p->wide, p->length, L"\\\\?\\")) {
        if (is_drive(p->wide + 4, p->length - 4)) {
            cut(p, 0, 4);
        } else if (rt_starts_with(p->wide + 4, p->length - 4, L"UNC\\")) {
            cut(p, 0, 6);
            p->wide[0] = L'\\';
            file = p->length > 2;
        } else if (rt_starts_with(p->wide + 4, p->length - 4, L"Volume{")) {
            p->wide[1] = L'?';
            file = from_volume(p);
        }
    } else if (rt_starts_with(p->wide, p->length, L"\\Device\\")) {
        file = from_device(p);
    } else if (rt_starts_with(p->wide, p->length, L"\\SystemRoot\\")) {
        wchar_t windows[MAX_PATH];
        UINT n = GetSystemWindowsDirectoryW(windows, MAX_PATH);
        if (n < 3 || n >= MAX_PATH || p->length + n > RT_PATH_UNITS) return false;
        memmove(p->wide + n, p->wide + 11, (p->length - 11) * sizeof(wchar_t));
        memcpy(p->wide, windows, n * sizeof(wchar_t));
        p->length = p->length - 11 + n;
    } else if (p->length > 2 && p->wide[0] == L'\\' && p->wide[1] == L'\\') {
        file = p->wide[2] != L'.' && p->wide[2] != L'?';
    }
    if (is_drive(p->wide, p->length)) {
        file = true;
        if (p->wide[0] >= L'a') p->wide[0] = (wchar_t)(p->wide[0] - 32);
    }
    while (p->length > 3 && p->wide[p->length - 1] == L'\\') p->length--;
    return file;
}

/*
 * Asking a pipe for its name can block for as long as another thread reads from it,
 * so ask first what the handle is.
 */
static bool name_of_handle(rt_paths *p, HANDLE file) {
    IO_STATUS_BLOCK io;
    struct {
        DEVICE_TYPE type;
        ULONG characteristics;
    } device;
    if (!NT_SUCCESS(rt_nt.query_volume(file, &io, &device, sizeof device, RT_INFO_DEVICE))) {
        return false;
    }
    if (device.type != FILE_DEVICE_DISK && device.type != FILE_DEVICE_CD_ROM &&
        device.type != FILE_DEVICE_NETWORK_FILE_SYSTEM && device.type != FILE_DEVICE_VIRTUAL_DISK) {
        return false;
    }
    if (!NT_SUCCESS(rt_nt.query_object(file, RT_INFO_OBJECT_NAME, &p->object, sizeof p->object,
                                       NULL))) {
        return false;
    }
    const UNICODE_STRING *name = &p->object.string;
    p->length = 0;
    return rt_path_append(p, name->Buffer, name->Length / sizeof(wchar_t));
}

/*
 * Another thread can be waiting for a change in this directory through the same handle. As
 * long as it does, whoever asks the handle for its name waits too. But the directory can be
 * opened a second time, and nobody else uses that handle.
 */
static bool name_of_directory(rt_paths *p, HANDLE directory) {
    UNICODE_STRING same = {0, 0, NULL};
    OBJECT_ATTRIBUTES attributes;
    IO_STATUS_BLOCK io;
    HANDLE again;
    InitializeObjectAttributes(&attributes, &same, 0, directory, NULL);
    if (!NT_SUCCESS(rt_nt.open_file(&again, FILE_READ_ATTRIBUTES, &attributes, &io,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0))) {
        return false;
    }
    bool ok = name_of_handle(p, again);
    rt_nt.close(again);
    return ok;
}

bool rt_path_append(rt_paths *p, const wchar_t *name, size_t count) {
    bool separate =
        p->length > 0 && count > 0 && p->wide[p->length - 1] != L'\\' && name[0] != L':';
    if (p->length + separate + count > RT_PATH_UNITS) return false;
    if (separate) p->wide[p->length++] = L'\\';
    if (count) memcpy(p->wide + p->length, name, count * sizeof(wchar_t));
    p->length += count;
    return true;
}

bool rt_path_of_handle(rt_paths *p, HANDLE file) {
    p->redirected = false;
    return name_of_handle(p, file) && tidy(p);
}

bool rt_path_of_name(rt_paths *p, const OBJECT_ATTRIBUTES *name) {
    p->length = 0;
    p->redirected = false;
    if (!name) return false;
    if (name->RootDirectory) {
        /*
         * No name at all means the same file again, or the other end of a pipe, which must
         * not be opened a second time. With a backslash in front it is something of the
         * console.
         */
        const UNICODE_STRING *relative = name->ObjectName;
        if (!relative || !relative->Length || relative->Buffer[0] == L'\\') return false;
        if (!name_of_directory(p, name->RootDirectory)) return false;
    }
    if (name->ObjectName && !rt_path_append(p, name->ObjectName->Buffer,
                                            name->ObjectName->Length / sizeof(wchar_t))) {
        return false;
    }
    if (!tidy(p)) return false;
    if (!name->RootDirectory) redirect(p);
    return true;
}

bool rt_path_of_dos_name(rt_paths *p, const UNICODE_STRING *name) {
    p->length = 0;
    p->redirected = false;
    if (!rt_path_append(p, name->Buffer, name->Length / sizeof(wchar_t)) || !tidy(p)) return false;
    redirect(p);
    return true;
}

rt_existed rt_path_look(rt_paths *p) {
    const wchar_t *prefix = L"\\??\\";
    size_t skip = 0;
    if (rt_starts_with(p->wide, p->length, L"\\\\?\\")) {
        skip = 4;
    } else if (p->wide[0] == L'\\') {
        prefix = L"\\??\\UNC\\";
        skip = 2;
    }
    size_t n = wcslen(prefix), length = n + p->length - skip;
    /* For a 32-bit program the system would redirect the path a second time. */
    if (p->redirected || length >= RT_PATH_UNITS) return RT_EXISTED_UNKNOWN;
    memcpy(p->object.text, prefix, n * sizeof(wchar_t));
    memcpy(p->object.text + n, p->wide + skip, (p->length - skip) * sizeof(wchar_t));

    UNICODE_STRING name;
    OBJECT_ATTRIBUTES attributes;
    FILE_BASIC_INFO info;
    name.Buffer = p->object.text;
    name.Length = name.MaximumLength = (USHORT)(length * sizeof(wchar_t));
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    NTSTATUS status = rt_nt.query_attributes(&attributes, &info);
    if (NT_SUCCESS(status)) return RT_EXISTED_YES;
    return status == STATUS_OBJECT_NAME_NOT_FOUND || status == STATUS_OBJECT_PATH_NOT_FOUND
               ? RT_EXISTED_NO
               : RT_EXISTED_UNKNOWN;
}
