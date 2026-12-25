/* Uses files through the many calls that Windows has for the same things. */
#include "probe.h"

#include <windows.h>

#include <stdio.h>
#include <wchar.h>

#define CHECK(condition)                                                                           \
    do {                                                                                           \
        if (!(condition)) broken(#condition);                                                      \
    } while (0)

/* Opens, and closes again. */
static BOOL opens(const wchar_t *path, DWORD access, DWORD how, DWORD flags) {
    HANDLE file = CreateFileW(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              NULL, how, flags, NULL);
    return file != INVALID_HANDLE_VALUE && CloseHandle(file);
}

int main(void) {
    wchar_t here[4096], path[4200];

    CHECK(opens(L"read.txt", GENERIC_READ, OPEN_EXISTING, 0));
    CHECK(opens(L"write.txt", GENERIC_WRITE, CREATE_NEW, 0));
    CHECK(opens(L"both.txt", GENERIC_READ | GENERIC_WRITE, OPEN_ALWAYS, 0));
    CHECK(opens(L"append.txt", FILE_APPEND_DATA, OPEN_ALWAYS, 0));
    CHECK(opens(L"attributes.txt", FILE_READ_ATTRIBUTES, OPEN_EXISTING, 0));
    CHECK(opens(L"gone-after-close.txt", GENERIC_WRITE, CREATE_NEW, FILE_FLAG_DELETE_ON_CLOSE));
    CHECK(GetFileAttributesW(L"get-attributes.txt") != INVALID_FILE_ATTRIBUTES);
    CHECK(GetFileAttributesW(L"missing.txt") == INVALID_FILE_ATTRIBUTES);
    CHECK(MoveFileW(L"move.txt", L"moved.txt"));
    CHECK(CopyFileW(L"copy-from.txt", L"copy-to.txt", TRUE));
    CHECK(CreateHardLinkW(L"link-to.txt", L"link-from.txt", NULL));
    CHECK(DeleteFileA("delete-ansi.txt"));

    /* Absolute paths written in different ways. The drive letter is made lower case. */
    DWORD length = GetCurrentDirectoryW(4096, here);
    CHECK(length > 2 && length < 4096 && here[1] == L':');
    if (here[0] >= L'A' && here[0] <= L'Z') here[0] = (wchar_t)(here[0] - L'A' + L'a');
    swprintf(path, 4200, L"%ls\\sub\\.\\backslashes.txt", here);
    CHECK(opens(path, GENERIC_READ, OPEN_EXISTING, 0));
    swprintf(path, 4200, L"%ls/sub/slashes.txt", here);
    CHECK(opens(path, GENERIC_READ, OPEN_EXISTING, 0));
    swprintf(path, 4200, L"\\\\?\\%ls\\sub\\long-form.txt", here);
    CHECK(opens(path, GENERIC_READ, OPEN_EXISTING, 0));
    return 0;
}
