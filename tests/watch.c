#include "../src/browser/watch.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s (Windows error %lu)\n", __FILE__, __LINE__, #condition, GetLastError()); \
        exit(1); \
    } \
} while (0)

static void await_change(DirectoryWatch *watch, const WCHAR *root, WatchKind kind)
{
    CHECK(WaitForSingleObject(watch_handle(watch), 4000) == WAIT_OBJECT_0);
    CHECK(watch_change(watch, root) && watch->kind == kind);
}

static void test_backend(const WCHAR *root, BOOL detailed)
{
    DirectoryWatch watch = {0};
    WatchKind kind = detailed ? WATCH_DIRECTORY : WATCH_LEGACY;
    WCHAR folder[MAX_PATH], first[MAX_PATH], second[MAX_PATH];
    HANDLE file;
    wsprintfW(folder, L"%s\\child", root);
    wsprintfW(first, L"%s\\first.md", folder);
    wsprintfW(second, L"%s\\second.md", folder);
    CHECK(CreateDirectoryW(folder, NULL));
    CHECK(watch_start(&watch, root, detailed) && watch.kind == kind);
    CHECK(WaitForSingleObject(watch_handle(&watch), 50) == WAIT_TIMEOUT);
    file = CreateFileW(first, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    CHECK(file != INVALID_HANDLE_VALUE && CloseHandle(file));
    await_change(&watch, root, kind);
    CHECK(MoveFileW(first, second));
    await_change(&watch, root, kind);
    CHECK(DeleteFileW(second));
    await_change(&watch, root, kind);
    CHECK(RemoveDirectoryW(folder));
    await_change(&watch, root, kind);
    watch_stop(&watch);
    CHECK(!watch_handle(&watch) && watch.kind == WATCH_NONE);
    watch_stop(&watch);
}

int main(void)
{
    WCHAR directory[MAX_PATH], temporary[MAX_PATH];
    DWORD length = GetTempPathW(ARRAYSIZE(temporary), temporary);
    CHECK(length && length < ARRAYSIZE(temporary));
    CHECK(GetTempFileNameW(temporary, L"rh6", 0, directory));
    CHECK(lstrlenW(directory) < MAX_PATH - 30);
    CHECK(DeleteFileW(directory) && CreateDirectoryW(directory, NULL));
    test_backend(directory, TRUE);
    test_backend(directory, FALSE);
    CHECK(RemoveDirectoryW(directory));
    puts("Overlapped and legacy directory notifications passed create, rename, delete, and cancel tests.");
    return 0;
}
