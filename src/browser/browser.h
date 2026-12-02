#ifndef RHAPSODY_BROWSER_H
#define RHAPSODY_BROWSER_H

#include "watch.h"
#include <commctrl.h>

#define WM_BROWSER_EDIT_FINISHED (WM_APP + 20)

typedef struct {
    HWND frame, tree;
    HTREEITEM root;
    WCHAR directory[MAX_PATH];
    DirectoryWatch watch;
    BOOL visible, editing, refresh_pending;
    HTREEITEM rename_item;
    WCHAR rename_name[MAX_PATH];
    void (*open_file)(const WCHAR *);
    DWORD (*path_change)(const WCHAR *old_path, const WCHAR *new_path, BOOL commit);
} Browser;

void browser_init(Browser *browser, HWND frame, void (*open_file)(const WCHAR *),
                  DWORD (*path_change)(const WCHAR *, const WCHAR *, BOOL));
void browser_destroy(Browser *browser);
BOOL browser_show(Browser *browser, BOOL visible);
BOOL browser_choose(Browser *browser);
void browser_refresh(Browser *browser);
void browser_changed(Browser *browser);
BOOL browser_notify(Browser *browser, const NMHDR *notification, LRESULT *result);
BOOL browser_key(Browser *browser, WPARAM key);
void browser_context(Browser *browser, LPARAM position);
void browser_finish_edit(Browser *browser);

#endif
