#include "nt.h"

rt_nt_functions rt_nt;

static bool find(HMODULE ntdll, const char *name, void *function) {
    FARPROC found = GetProcAddress(ntdll, name);
    CopyMemory(function, &found, sizeof found);
    return found != NULL;
}

bool rt_nt_load(void) {
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) return false;
    find(ntdll, "NtQueryInformationByName", &rt_nt.query_by_name);
    find(ntdll, "NtQueryDirectoryFileEx", &rt_nt.query_directory_ex);
    find(ntdll, "NtCreateUserProcess", &rt_nt.create_user_process);
    find(ntdll, "LdrRegisterDllNotification", &rt_nt.register_dll_callback);
    find(ntdll, "RtlIpv4StringToAddressW", &rt_nt.parse_ipv4);
    find(ntdll, "RtlIpv6StringToAddressW", &rt_nt.parse_ipv6);
    find(ntdll, "NtWow64QueryInformationProcess64", &rt_nt.query_process64);
    find(ntdll, "NtWow64ReadVirtualMemory64", &rt_nt.read_memory64);
    return find(ntdll, "NtCreateFile", &rt_nt.create_file) &&
           find(ntdll, "NtOpenFile", &rt_nt.open_file) &&
           find(ntdll, "NtQueryAttributesFile", &rt_nt.query_attributes) &&
           find(ntdll, "NtQueryFullAttributesFile", &rt_nt.query_full_attributes) &&
           find(ntdll, "NtQueryDirectoryFile", &rt_nt.query_directory) &&
           find(ntdll, "NtSetInformationFile", &rt_nt.set_information) &&
           find(ntdll, "NtDeleteFile", &rt_nt.delete_file) &&
           find(ntdll, "NtSetSecurityObject", &rt_nt.set_security) &&
           find(ntdll, "NtTerminateProcess", &rt_nt.terminate_process) &&
           find(ntdll, "NtClose", &rt_nt.close) &&
           find(ntdll, "NtCreateSection", &rt_nt.create_section) &&
           find(ntdll, "NtMapViewOfSection", &rt_nt.map_view) &&
           find(ntdll, "NtUnmapViewOfSection", &rt_nt.unmap_view) &&
           find(ntdll, "NtQueryObject", &rt_nt.query_object) &&
           find(ntdll, "NtQueryInformationFile", &rt_nt.query_information) &&
           find(ntdll, "NtQueryVolumeInformationFile", &rt_nt.query_volume) &&
           find(ntdll, "NtOpenSymbolicLinkObject", &rt_nt.open_link) &&
           find(ntdll, "NtQuerySymbolicLinkObject", &rt_nt.query_link) &&
           find(ntdll, "NtQueryInformationProcess", &rt_nt.query_process);
}
