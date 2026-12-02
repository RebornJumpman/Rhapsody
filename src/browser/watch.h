#ifndef RHAPSODY_WATCH_H
#define RHAPSODY_WATCH_H

#include <windows.h>

typedef enum { WATCH_NONE, WATCH_DIRECTORY, WATCH_LEGACY } WatchKind;

typedef struct {
    HANDLE handle, event;
    OVERLAPPED overlapped;
    DWORD buffer[4096];
    WatchKind kind;
    BOOL pending;
} DirectoryWatch;

BOOL watch_start(DirectoryWatch *watch, const WCHAR *root, BOOL detailed);
void watch_stop(DirectoryWatch *watch);
HANDLE watch_handle(const DirectoryWatch *watch);
BOOL watch_change(DirectoryWatch *watch, const WCHAR *root);

#endif
