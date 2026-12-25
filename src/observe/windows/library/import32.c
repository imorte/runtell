/*
 * Adds our library to the import table of a 32-bit program from a 64-bit one. Detours
 * would start a rundll32 for that, which takes 30 ms every time and fails if the new
 * process does not let others open it. But all it takes is to write to its memory.
 *
 * It does the same as uimports.cpp in Detours and leaves the same record behind, from
 * which DetourRestoreAfterWith puts the original headers back once we are loaded.
 */
#include "library.h"

#ifdef _WIN64

#include "detours.h"

#include <string.h>

#define PEB_IMAGE_BASE 0x10 /* offset of ImageBaseAddress in a 64-bit PEB */

/* DETOUR_EXE_RESTORE as it looks in a 32-bit program. */
typedef struct undo {
    DWORD size;
    DWORD dos_size;
    DWORD nt_size;
    DWORD clr_size;
    DWORD dos_at;
    DWORD nt_at;
    DWORD clr_at;
    IMAGE_DOS_HEADER dos;
    union {
        IMAGE_NT_HEADERS32 nt; /* followed by the section headers */
        BYTE raw[sizeof(IMAGE_NT_HEADERS64) +
                 sizeof(IMAGE_SECTION_HEADER) * DETOUR_MAX_SUPPORTED_IMAGE_SECTION_HEADERS];
    } headers;
    DETOUR_CLR_HEADER clr;
} undo;
C_ASSERT(sizeof(undo) == 0x678);

/* What the loader reads instead of the import table of the program. */
typedef struct addition {
    IMAGE_IMPORT_DESCRIPTOR end; /* all zeros, behind the original table */
    DWORD names[2];              /* the first export, by number, and an end mark */
    DWORD addresses[2];          /* the same; the loader puts the address here */
    char library[RT_LIBRARY_MAX];
} addition;

static bool read(HANDLE process, uintptr_t address, void *data, size_t size) {
    return ReadProcessMemory(process, (const void *)address, data, size, NULL) != 0;
}

static bool write(HANDLE process, uintptr_t address, const void *data, size_t size) {
    DWORD protection, ignored;
    if (!VirtualProtectEx(process, (void *)address, size, PAGE_READWRITE, &protection)) {
        return false;
    }
    bool ok = WriteProcessMemory(process, (void *)address, data, size, NULL) != 0;
    VirtualProtectEx(process, (void *)address, size, protection, &ignored);
    return ok;
}

static bool read_headers(HANDLE process, uintptr_t base, undo *u) {
    IMAGE_NT_HEADERS32 *nt = &u->headers.nt;
    const size_t start = FIELD_OFFSET(IMAGE_NT_HEADERS32, OptionalHeader);
    memset(u, 0, sizeof *u);
    u->size = sizeof *u;
    u->dos_size = sizeof u->dos;
    u->dos_at = (DWORD)base;
    if (!read(process, base, &u->dos, sizeof u->dos) || u->dos.e_magic != IMAGE_DOS_SIGNATURE) {
        return false;
    }
    u->nt_at = (DWORD)base + (DWORD)u->dos.e_lfanew;
    if (!read(process, u->nt_at, nt, start) || nt->Signature != IMAGE_NT_SIGNATURE) return false;
    size_t size = start + nt->FileHeader.SizeOfOptionalHeader +
                  nt->FileHeader.NumberOfSections * sizeof(IMAGE_SECTION_HEADER);
    if (size > sizeof u->headers || !read(process, u->nt_at, nt, size)) return false;
    u->nt_size = (DWORD)size;
    if (nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC ||
        nt->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_COM_DESCRIPTOR) {
        return false;
    }
    const IMAGE_DATA_DIRECTORY *clr =
        &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_COM_DESCRIPTOR];
    if (clr->VirtualAddress && clr->Size) {
        u->clr_at = (DWORD)base + clr->VirtualAddress;
        u->clr_size = sizeof u->clr;
        return read(process, u->clr_at, &u->clr, sizeof u->clr);
    }
    return true;
}

/* The number of libraries in the import table. Its size in the header is often wrong. */
static size_t count_imports(HANDLE process, uintptr_t table) {
    IMAGE_IMPORT_DESCRIPTOR d;
    size_t n = 0;
    while (n < 4096 && read(process, table + n * sizeof d, &d, sizeof d)) {
        if (!d.Name || !d.FirstThunk) break;
        n++;
    }
    return n;
}

/* Offsets in an image are positive, so the new table has to be behind it. */
static uintptr_t allocate_behind(HANDLE process, uintptr_t from, size_t size) {
    const uintptr_t step = 0x10000;
    MEMORY_BASIC_INFORMATION info;
    uintptr_t at = from;
    while (at < 0xfff00000u && VirtualQueryEx(process, (const void *)at, &info, sizeof info)) {
        uintptr_t end = (uintptr_t)info.BaseAddress + info.RegionSize;
        if (info.State == MEM_FREE) {
            for (at = (at + step - 1) / step * step; at + size <= end; at += step) {
                if (VirtualAllocEx(process, (void *)at, size, MEM_RESERVE | MEM_COMMIT,
                                   PAGE_READWRITE)) {
                    return at;
                }
            }
        }
        at = end;
    }
    return 0;
}

/* If the header does not say where the addresses are, the loader looks around the table. */
static void set_address_directory(IMAGE_NT_HEADERS32 *nt, const undo *u, DWORD table, DWORD size) {
    IMAGE_DATA_DIRECTORY *addresses = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IAT];
    DWORD imports =
        u->headers.nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    const IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(&u->headers.nt);
    if (addresses->VirtualAddress) return;
    addresses->VirtualAddress = table;
    addresses->Size = size;
    for (int i = 0; i < u->headers.nt.FileHeader.NumberOfSections; i++, section++) {
        if (imports >= section->VirtualAddress &&
            imports < section->VirtualAddress + section->SizeOfRawData) {
            addresses->VirtualAddress = section->VirtualAddress;
            addresses->Size = section->SizeOfRawData;
        }
    }
}

bool rt_import_into_32(HANDLE process, const char *library) {
    PROCESS_BASIC_INFORMATION basic;
    uintptr_t base = 0;
    undo u;
    if (!NT_SUCCESS(rt_nt.query_process(process, ProcessBasicInformation, &basic, sizeof basic,
                                        NULL)) ||
        !read(process, (uintptr_t)basic.PebBaseAddress + PEB_IMAGE_BASE, &base, sizeof base) ||
        base > 0xffffffffu || !read_headers(process, base, &u)) {
        return false;
    }

    IMAGE_NT_HEADERS32 nt = u.headers.nt;
    IMAGE_DATA_DIRECTORY *imports = &nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    const size_t entry = sizeof(IMAGE_IMPORT_DESCRIPTOR);
    size_t old =
        imports->VirtualAddress ? count_imports(process, base + imports->VirtualAddress) : 0;
    size_t size = (1 + old) * entry + sizeof(addition);
    char *table = VirtualAlloc(NULL, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    uintptr_t remote = allocate_behind(process, base + nt.OptionalHeader.SizeOfImage, size);
    bool ok = false;
    if (table && remote && strlen(library) < RT_LIBRARY_MAX &&
        (!old || read(process, base + imports->VirtualAddress, table + entry, old * entry))) {
        /* Our library, then the original ones, then the rest. */
        IMAGE_IMPORT_DESCRIPTOR *ours = (IMAGE_IMPORT_DESCRIPTOR *)(void *)table;
        addition *rest = (addition *)(void *)(table + (1 + old) * entry);
        DWORD at = (DWORD)(remote - base), rest_at = at + (DWORD)((1 + old) * entry);
        rest->names[0] = rest->addresses[0] = IMAGE_ORDINAL_FLAG32 + 1;
        strcpy(rest->library, library);
        ours->OriginalFirstThunk = rest_at + FIELD_OFFSET(addition, names);
        ours->FirstThunk = rest_at + FIELD_OFFSET(addition, addresses);
        ours->Name = rest_at + FIELD_OFFSET(addition, library);

        set_address_directory(&nt, &u, at, (DWORD)size);
        imports->VirtualAddress = at;
        imports->Size = (DWORD)size;
        nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BOUND_IMPORT].VirtualAddress = 0;
        nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BOUND_IMPORT].Size = 0;
        nt.OptionalHeader.CheckSum = 0;

        /* The import table of a .NET program is not read if it has nothing else. */
        DETOUR_CLR_HEADER clr = u.clr;
        clr.Flags &= ~(ULONG)COMIMAGE_FLAGS_ILONLY;
        ok = DetourCopyPayloadToProcess(process, &DETOUR_EXE_RESTORE_GUID, &u, sizeof u) &&
             WriteProcessMemory(process, (void *)remote, table, size, NULL) &&
             (!u.clr_at || write(process, u.clr_at, &clr, sizeof clr)) &&
             write(process, u.nt_at, &nt, sizeof nt);
    }
    if (table) VirtualFree(table, 0, MEM_RELEASE);
    return ok;
}

#endif
