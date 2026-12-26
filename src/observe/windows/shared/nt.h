/*
 * The functions of ntdll that Runtell calls or hooks. Most of them are not in the
 * headers of the Windows SDK.
 */
#ifndef RUNTELL_NT_H
#define RUNTELL_NT_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#define WIN32_NO_STATUS
#include <windows.h>
#undef WIN32_NO_STATUS

#include <ntstatus.h>
#include <winternl.h>

#include <stdbool.h>
#include <stdint.h>

/* FILE_INFORMATION_CLASS. The Ex and Bypass forms came with Windows 10. */
#define RT_INFO_BASIC 4
#define RT_INFO_STANDARD 5
#define RT_INFO_RENAME 10
#define RT_INFO_LINK 11
#define RT_INFO_DISPOSITION 13
#define RT_INFO_SHORT_NAME 40
#define RT_INFO_RENAME_BYPASS 56
#define RT_INFO_LINK_BYPASS 57
#define RT_INFO_DISPOSITION_EX 64
#define RT_INFO_RENAME_EX 65
#define RT_INFO_RENAME_EX_BYPASS 66
#define RT_INFO_LINK_EX 72
#define RT_INFO_LINK_EX_BYPASS 73

#define RT_INFO_DEVICE 4        /* FS_INFORMATION_CLASS */
#define RT_INFO_OBJECT_NAME 1   /* OBJECT_INFORMATION_CLASS */
#define RT_INFO_COMMAND_LINE 60 /* PROCESSINFOCLASS */

#define RT_QUERY_RESTART 1u          /* flag of NtQueryDirectoryFileEx */
#define RT_THREAD_CREATE_SUSPENDED 1u /* thread flag of NtCreateUserProcess */
#define RT_VIEW_SHARE 1               /* a cloned process keeps the view */

typedef struct rt_dll_loaded {
    ULONG flags;
    const UNICODE_STRING *full_name;
    const UNICODE_STRING *base_name;
    void *base;
    ULONG size;
} rt_dll_loaded;

typedef void(CALLBACK *rt_dll_callback)(ULONG reason, const rt_dll_loaded *data, void *context);

typedef NTSTATUS(NTAPI *rt_nt_query_attributes)(const OBJECT_ATTRIBUTES *, void *);

/*
 * Inside an observed program the hooked functions point past our hooks, so calling
 * them through this table is never reported and never recurses.
 */
typedef struct rt_nt_functions {
    /* Hooked. NULL if this version of Windows does not have the function. */
    NTSTATUS(NTAPI *create_file)
    (HANDLE *file, ACCESS_MASK access, OBJECT_ATTRIBUTES *name, IO_STATUS_BLOCK *io,
     LARGE_INTEGER *size, ULONG attributes, ULONG share, ULONG disposition, ULONG options, void *ea,
     ULONG ea_size);
    NTSTATUS(NTAPI *open_file)
    (HANDLE *file, ACCESS_MASK access, OBJECT_ATTRIBUTES *name, IO_STATUS_BLOCK *io, ULONG share,
     ULONG options);
    rt_nt_query_attributes query_attributes;
    rt_nt_query_attributes query_full_attributes;
    NTSTATUS(NTAPI *query_by_name)
    (const OBJECT_ATTRIBUTES *name, IO_STATUS_BLOCK *io, void *data, ULONG size, int class);
    NTSTATUS(NTAPI *query_directory)
    (HANDLE file, HANDLE event, void *apc, void *apc_context, IO_STATUS_BLOCK *io, void *data,
     ULONG size, int class, BOOLEAN single, UNICODE_STRING *pattern, BOOLEAN restart);
    NTSTATUS(NTAPI *query_directory_ex)
    (HANDLE file, HANDLE event, void *apc, void *apc_context, IO_STATUS_BLOCK *io, void *data,
     ULONG size, int class, ULONG flags, UNICODE_STRING *pattern);
    NTSTATUS(NTAPI *set_information)
    (HANDLE file, IO_STATUS_BLOCK *io, void *data, ULONG size, int class);
    NTSTATUS(NTAPI *delete_file)(OBJECT_ATTRIBUTES *name);
    NTSTATUS(NTAPI *set_security)(HANDLE object, SECURITY_INFORMATION what, void *descriptor);
    NTSTATUS(NTAPI *create_user_process)
    (HANDLE *process, HANDLE *thread, ACCESS_MASK process_access, ACCESS_MASK thread_access,
     OBJECT_ATTRIBUTES *process_name, OBJECT_ATTRIBUTES *thread_name, ULONG process_flags,
     ULONG thread_flags, void *parameters, void *create_info, void *attributes);
    NTSTATUS(NTAPI *terminate_process)(HANDLE process, NTSTATUS code);

    /* Only called. */
    NTSTATUS(NTAPI *close)(HANDLE object);
    NTSTATUS(NTAPI *create_section)
    (HANDLE *section, ACCESS_MASK access, OBJECT_ATTRIBUTES *name, LARGE_INTEGER *size,
     ULONG protection, ULONG attributes, HANDLE file);
    NTSTATUS(NTAPI *map_view)
    (HANDLE section, HANDLE process, void **base, ULONG_PTR zero_bits, SIZE_T commit,
     LARGE_INTEGER *offset, SIZE_T *size, int inherit, ULONG type, ULONG protection);
    NTSTATUS(NTAPI *unmap_view)(HANDLE process, void *base);
    NTSTATUS(NTAPI *query_object)(HANDLE object, int class, void *data, ULONG size, ULONG *needed);
    NTSTATUS(NTAPI *query_information)
    (HANDLE file, IO_STATUS_BLOCK *io, void *data, ULONG size, int class);
    NTSTATUS(NTAPI *query_volume)
    (HANDLE file, IO_STATUS_BLOCK *io, void *data, ULONG size, int class);
    NTSTATUS(NTAPI *open_link)(HANDLE *link, ACCESS_MASK access, OBJECT_ATTRIBUTES *name);
    NTSTATUS(NTAPI *query_link)(HANDLE link, UNICODE_STRING *target, ULONG *needed);
    NTSTATUS(NTAPI *query_process)
    (HANDLE process, int class, void *data, ULONG size, ULONG *needed);
    NTSTATUS(NTAPI *register_dll_callback)
    (ULONG flags, rt_dll_callback callback, void *context, void **cookie);
    LONG(NTAPI *parse_ipv4)
    (const wchar_t *text, BOOLEAN strict, const wchar_t **end, void *address);
    LONG(NTAPI *parse_ipv6)(const wchar_t *text, const wchar_t **end, void *address);

    /* With these a 32-bit program looks into 64-bit ones. NULL in a 64-bit program. */
    NTSTATUS(NTAPI *query_process64)
    (HANDLE process, int class, void *data, ULONG size, ULONG *needed);
    NTSTATUS(NTAPI *read_memory64)
    (HANDLE process, uint64_t address, void *data, uint64_t size, uint64_t *done);
} rt_nt_functions;

extern rt_nt_functions rt_nt;

/* False if a function is missing without which nothing works. */
bool rt_nt_load(void);

#endif
