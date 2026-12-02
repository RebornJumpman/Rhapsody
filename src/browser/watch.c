#include "watch.h"

#define WATCH_FILTER (FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_ATTRIBUTES)

static BOOL arm(DirectoryWatch *watch)
{
    DWORD ignored;
    ZeroMemory(&watch->overlapped, sizeof(watch->overlapped));
    watch->overlapped.hEvent = watch->event;
    ResetEvent(watch->event);
    watch->pending = ReadDirectoryChangesW(watch->handle, watch->buffer, sizeof(watch->buffer),
                                           TRUE, WATCH_FILTER, &ignored, &watch->overlapped, NULL);
    if (!watch->pending && GetLastError() == ERROR_IO_PENDING)
        watch->pending = TRUE;
    return watch->pending;
}

void watch_stop(DirectoryWatch *watch)
{
    if (watch->kind == WATCH_DIRECTORY) {
        if (watch->pending) {
            DWORD ignored;
            CancelIo(watch->handle);
            GetOverlappedResult(watch->handle, &watch->overlapped, &ignored, TRUE);
        }
        CloseHandle(watch->handle);
        if (watch->event)
            CloseHandle(watch->event);
    } else if (watch->kind == WATCH_LEGACY) {
        FindCloseChangeNotification(watch->handle);
    }
    watch->kind = WATCH_NONE;
    watch->handle = watch->event = NULL;
    watch->pending = FALSE;
}

BOOL watch_start(DirectoryWatch *watch, const WCHAR *root, BOOL detailed)
{
    watch_stop(watch);
    if (detailed) {
        watch->handle = CreateFileW(root, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, NULL);
        if (watch->handle != INVALID_HANDLE_VALUE) {
            watch->kind = WATCH_DIRECTORY;
            watch->event = CreateEventW(NULL, TRUE, FALSE, NULL);
            if (watch->event && arm(watch))
                return TRUE;
            watch_stop(watch);
        }
    }
    watch->handle = FindFirstChangeNotificationW(root, TRUE, WATCH_FILTER);
    if (watch->handle != INVALID_HANDLE_VALUE) {
        watch->kind = WATCH_LEGACY;
        return TRUE;
    }
    watch->handle = NULL;
    return FALSE;
}

HANDLE watch_handle(const DirectoryWatch *watch)
{
    return watch->kind == WATCH_DIRECTORY ? watch->event : watch->handle;
}

BOOL watch_change(DirectoryWatch *watch, const WCHAR *root)
{
    if (watch->kind == WATCH_LEGACY) {
        if (!FindNextChangeNotification(watch->handle))
            watch_stop(watch);
        return TRUE;
    }
    if (watch->kind == WATCH_DIRECTORY) {
        DWORD bytes, error = ERROR_SUCCESS;
        if (!GetOverlappedResult(watch->handle, &watch->overlapped, &bytes, FALSE)) {
            error = GetLastError();
            if (error == ERROR_IO_INCOMPLETE) {
                watch_start(watch, root, FALSE);
                return TRUE;
            }
        }
        watch->pending = FALSE;
        /* A zero-byte completion or ERROR_NOTIFY_ENUM_DIR also requests a rescan. */
        if ((error != ERROR_SUCCESS && error != ERROR_NOTIFY_ENUM_DIR) || !arm(watch))
            watch_start(watch, root, FALSE);
        return TRUE;
    }
    return FALSE;
}
