#include "image.h"

BOOL image_save_named_asset(const WCHAR *document, const Image *image, const WCHAR *prefix,
                            WCHAR *absolute, WCHAR *name, DWORD *error)
{
    WCHAR directory[MAX_PATH], *name_start;
    DWORD length = GetFullPathNameW(document, ARRAYSIZE(directory), directory, &name_start);
    static DWORD sequence;
    int attempt;
    HANDLE file = INVALID_HANDLE_VALUE;
    BOOL success;
    if (!length || length >= ARRAYSIZE(directory) || !name_start ||
        name_start - directory > MAX_PATH - IMAGE_ASSET_NAME - 8) {
        *error = ERROR_FILENAME_EXCED_RANGE;
        return FALSE;
    }
    lstrcpyW(name_start, L"assets");
    if (!CreateDirectoryW(directory, NULL)) {
        DWORD attributes;
        *error = GetLastError();
        if (*error != ERROR_ALREADY_EXISTS)
            return FALSE;
        attributes = GetFileAttributesW(directory);
        if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY))
            return FALSE;
    }
    for (attempt = 0; attempt < 64; attempt++) {
        wsprintfW(name, L"%s-%08lX-%08lX.png", prefix, GetCurrentProcessId(), GetTickCount() + sequence++);
        wsprintfW(absolute, L"%s\\%s", directory, name);
        file = CreateFileW(absolute, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file != INVALID_HANDLE_VALUE)
            break;
        *error = GetLastError();
        if (*error != ERROR_FILE_EXISTS && *error != ERROR_ALREADY_EXISTS)
            return FALSE;
    }
    if (file == INVALID_HANDLE_VALUE)
        return FALSE;
    success = image_write_png(file, image, error);
    if (success && !FlushFileBuffers(file)) {
        *error = GetLastError();
        success = FALSE;
    }
    if (!CloseHandle(file) && success) {
        *error = GetLastError();
        success = FALSE;
    }
    if (!success)
        DeleteFileW(absolute);
    return success;
}

BOOL image_save_asset(const WCHAR *document, const Image *image, WCHAR *absolute, WCHAR *name, DWORD *error)
{
    return image_save_named_asset(document, image, L"paste", absolute, name, error);
}
