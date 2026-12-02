#include "browser.h"
#include "../../res/resource.h"
#include <shlobj.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    DWORD attributes;
    WCHAR name[];
} Entry;

typedef struct {
    Entry **entries;
    size_t used, capacity;
} Listing;

static BOOL directory(const Entry *entry)
{
    return (entry->attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

static BOOL expandable(const Entry *entry)
{
    return directory(entry) && !(entry->attributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

static Entry *make_entry(const WCHAR *name, DWORD attributes)
{
    size_t bytes = (lstrlenW(name) + 1) * sizeof(WCHAR);
    Entry *entry = malloc(sizeof(*entry) + bytes);
    if (entry) {
        entry->attributes = attributes;
        memcpy(entry->name, name, bytes);
    }
    return entry;
}

static int compare_entries(const Entry *left, const Entry *right)
{
    int order = directory(right) - directory(left);
    if (!order)
        order = lstrcmpiW(left->name, right->name);
    if (!order)
        order = lstrcmpW(left->name, right->name);
    return order;
}

static int sort_entries(const void *left, const void *right)
{
    return compare_entries(*(Entry *const *)left, *(Entry *const *)right);
}

static int CALLBACK sort_items(LPARAM left, LPARAM right, LPARAM unused)
{
    (void)unused;
    return compare_entries((const Entry *)left, (const Entry *)right);
}

static BOOL list_entry(Listing *list, const WIN32_FIND_DATAW *data)
{
    Entry *entry;
    if (!lstrcmpW(data->cFileName, L".") || !lstrcmpW(data->cFileName, L".."))
        return TRUE;
    if (list->used == list->capacity) {
        size_t capacity = list->capacity ? list->capacity * 2 : 32;
        Entry **entries;
        if (capacity < list->capacity || capacity > (size_t)-1 / sizeof(*entries))
            return FALSE;
        entries = realloc(list->entries, capacity * sizeof(*entries));
        if (!entries)
            return FALSE;
        list->entries = entries;
        list->capacity = capacity;
    }
    entry = make_entry(data->cFileName, data->dwFileAttributes);
    if (!entry)
        return FALSE;
    list->entries[list->used++] = entry;
    return TRUE;
}

static BOOL child_path(const WCHAR *parent, const WCHAR *name, WCHAR *path)
{
    int length = lstrlenW(parent), separator = length && parent[length - 1] != L'\\';
    if (length + separator + lstrlenW(name) >= MAX_PATH)
        return FALSE;
    if (path != parent)
        lstrcpyW(path, parent);
    if (separator)
        path[length++] = L'\\';
    lstrcpyW(path + length, name);
    return TRUE;
}

static BOOL snapshot(const WCHAR *path, Listing *list)
{
    WCHAR search[MAX_PATH];
    WIN32_FIND_DATAW data;
    HANDLE find;
    BOOL okay;
    if (!child_path(path, L"*", search))
        return FALSE;
    find = FindFirstFileW(search, &data);
    if (find == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
    }
    do {
        okay = list_entry(list, &data);
    } while (okay && FindNextFileW(find, &data));
    okay = okay && GetLastError() == ERROR_NO_MORE_FILES;
    FindClose(find);
    if (okay && list->used > 1)
        qsort(list->entries, list->used, sizeof(*list->entries), sort_entries);
    return okay;
}

static Entry *item_entry(HWND tree, HTREEITEM item, UINT *state)
{
    TVITEMW value = {0};
    value.mask = TVIF_PARAM | (state ? TVIF_STATE : 0);
    value.hItem = item;
    value.stateMask = TVIS_EXPANDED | TVIS_EXPANDEDONCE;
    if (!SendMessageW(tree, TVM_GETITEMW, 0, (LPARAM)&value))
        return NULL;
    if (state)
        *state = value.state;
    return (Entry *)value.lParam;
}

static HTREEITEM insert(HWND tree, HTREEITEM parent, HTREEITEM after, Entry *entry, BOOL root)
{
    TVINSERTSTRUCTW item = {0};
    item.hParent = parent;
    item.hInsertAfter = after;
    item.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_CHILDREN | (root ? TVIF_STATE : 0);
    item.item.pszText = entry->name;
    item.item.lParam = (LPARAM)entry;
    item.item.cChildren = expandable(entry);
    item.item.state = item.item.stateMask = TVIS_BOLD;
    return (HTREEITEM)SendMessageW(tree, TVM_INSERTITEMW, 0, (LPARAM)&item);
}

static void update_existing(HWND tree, HTREEITEM item, Entry *old, const Entry *fresh)
{
    if (expandable(old) != expandable(fresh)) {
        TVITEMW value = {0};
        HTREEITEM child;
        if (!expandable(fresh)) {
            while ((child = TreeView_GetChild(tree, item)) != NULL)
                TreeView_DeleteItem(tree, child);
        }
        value.hItem = item;
        value.mask = TVIF_CHILDREN;
        value.cChildren = expandable(fresh);
        SendMessageW(tree, TVM_SETITEMW, 0, (LPARAM)&value);
    }
    old->attributes = fresh->attributes;
}

static void merge_listing(HWND tree, HTREEITEM parent, Listing *list)
{
    HTREEITEM current = TreeView_GetChild(tree, parent), previous = TVI_FIRST;
    size_t index = 0;
    while (index < list->used || current) {
        Entry *fresh = index < list->used ? list->entries[index] : NULL;
        Entry *old = current ? item_entry(tree, current, NULL) : NULL;
        int order = !fresh ? -1 : !old ? 1 : compare_entries(old, fresh);
        if (order < 0) {
            HTREEITEM next = TreeView_GetNextSibling(tree, current);
            TreeView_DeleteItem(tree, current);
            current = next;
        } else if (!order) {
            update_existing(tree, current, old, fresh);
            previous = current;
            current = TreeView_GetNextSibling(tree, current);
            index++;
        } else {
            HTREEITEM added = insert(tree, parent, previous, fresh, FALSE);
            if (added) {
                previous = added;
                list->entries[index] = NULL;
            }
            index++;
        }
    }
}

static void refresh_branch(Browser *browser, HTREEITEM parent, const WCHAR *path, BOOL recurse)
{
    Listing list = {0};
    size_t index;
    HTREEITEM child;
    if (snapshot(path, &list))
        merge_listing(browser->tree, parent, &list);
    for (index = 0; index < list.used; index++)
        free(list.entries[index]);
    free(list.entries);
    if (!recurse)
        return;
    for (child = TreeView_GetChild(browser->tree, parent); child; child = TreeView_GetNextSibling(browser->tree, child)) {
        UINT state = 0;
        Entry *entry = item_entry(browser->tree, child, &state);
        if (entry && expandable(entry) && (state & (TVIS_EXPANDED | TVIS_EXPANDEDONCE))) {
            WCHAR name[MAX_PATH];
            if (child_path(path, entry->name, name))
                refresh_branch(browser, child, name, TRUE);
        }
    }
}

static BOOL item_path(const Browser *browser, HTREEITEM item, WCHAR *path)
{
    WCHAR suffix[MAX_PATH];
    int first = MAX_PATH - 1;
    suffix[first] = 0;
    while (item && item != browser->root) {
        Entry *entry = item_entry(browser->tree, item, NULL);
        int length;
        if (!entry)
            return FALSE;
        length = lstrlenW(entry->name);
        if (length >= first)
            return FALSE;
        if (first != MAX_PATH - 1)
            suffix[--first] = L'\\';
        first -= length;
        memcpy(suffix + first, entry->name, length * sizeof(WCHAR));
        item = TreeView_GetParent(browser->tree, item);
    }
    if (!item)
        return FALSE;
    if (item == browser->root && first == MAX_PATH - 1) {
        lstrcpyW(path, browser->directory);
        return TRUE;
    }
    return child_path(browser->directory, suffix + first, path);
}

static void redraw(Browser *browser)
{
    if (!browser->root)
        return;
    if (browser->editing || browser->rename_item) {
        browser->refresh_pending = TRUE;
        return;
    }
    browser->refresh_pending = FALSE;
    SendMessageW(browser->tree, WM_SETREDRAW, FALSE, 0);
    refresh_branch(browser, browser->root, browser->directory, TRUE);
    SendMessageW(browser->tree, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(browser->tree, NULL, TRUE);
}

static void install_root(Browser *browser)
{
    Entry *entry = make_entry(browser->directory, FILE_ATTRIBUTE_DIRECTORY);
    browser->rename_item = NULL;
    browser->refresh_pending = FALSE;
    TreeView_DeleteAllItems(browser->tree);
    browser->root = entry ? insert(browser->tree, TVI_ROOT, TVI_FIRST, entry, TRUE) : NULL;
    if (!browser->root) {
        free(entry);
        return;
    }
    TreeView_SelectItem(browser->tree, browser->root);
    TreeView_Expand(browser->tree, browser->root, TVE_EXPAND);
}

void browser_init(Browser *browser, HWND frame, void (*open_file)(const WCHAR *),
                  DWORD (*path_change)(const WCHAR *, const WCHAR *, BOOL))
{
    DWORD length = GetCurrentDirectoryW(ARRAYSIZE(browser->directory), browser->directory);
    browser->frame = frame;
    browser->open_file = open_file;
    browser->path_change = path_change;
    if (!length || length >= ARRAYSIZE(browser->directory))
        browser->directory[0] = 0;
}

void browser_destroy(Browser *browser)
{
    watch_stop(&browser->watch);
    if (browser->tree)
        TreeView_DeleteAllItems(browser->tree);
}

BOOL browser_show(Browser *browser, BOOL visible)
{
    if (visible == browser->visible)
        return TRUE;
    if (!visible) {
        TreeView_EndEditLabelNow(browser->tree, TRUE);
        browser->rename_item = NULL;
        browser->refresh_pending = FALSE;
        ShowWindow(browser->tree, SW_HIDE);
        browser->visible = FALSE;
        watch_stop(&browser->watch);
        return TRUE;
    }
    if (!*browser->directory && !browser_choose(browser))
        return FALSE;
    if (!browser->tree) {
        HINSTANCE instance = (HINSTANCE)GetWindowLongPtrW(browser->frame, GWLP_HINSTANCE);
        INITCOMMONCONTROLSEX controls = {sizeof(controls), ICC_TREEVIEW_CLASSES};
        if (!InitCommonControlsEx(&controls))
            return FALSE;
        browser->tree = CreateWindowExW(WS_EX_CLIENTEDGE, WC_TREEVIEWW, NULL,
                                        WS_CHILD | WS_TABSTOP | TVS_HASBUTTONS | TVS_HASLINES |
                                        TVS_LINESATROOT | TVS_SHOWSELALWAYS | TVS_EDITLABELS, 0, 0, 0, 0, browser->frame,
                                        (HMENU)(UINT_PTR)IDC_FILE_TREE, instance, NULL);
        if (!browser->tree)
            return FALSE;
        SendMessageW(browser->tree, CCM_SETUNICODEFORMAT, TRUE, 0);
    }
    browser->visible = TRUE;
    watch_start(&browser->watch, browser->directory, TRUE);
    ShowWindow(browser->tree, SW_SHOW);
    if (browser->root)
        redraw(browser);
    else
        install_root(browser);
    return TRUE;
}

typedef LPITEMIDLIST (WINAPI *BrowseForFolder)(LPBROWSEINFOW);
typedef BOOL (WINAPI *PathFromFolder)(LPCITEMIDLIST, LPWSTR);
typedef HRESULT (WINAPI *InitializeApartment)(LPVOID);
typedef void (WINAPI *UninitializeApartment)(void);
typedef void (WINAPI *FreeFolder)(LPVOID);

static HMODULE load_system_library(const WCHAR *name)
{
    WCHAR path[MAX_PATH];
    UINT length = GetSystemDirectoryW(path, ARRAYSIZE(path));
    if (!length || length + 1 + lstrlenW(name) >= ARRAYSIZE(path))
        return NULL;
    path[length++] = L'\\';
    lstrcpyW(path + length, name);
    return LoadLibraryW(path);
}

static int CALLBACK start_folder_picker(HWND picker, UINT message, LPARAM item, LPARAM context)
{
    const WCHAR *initial = (const WCHAR *)context;
    (void)item;
    if (message == BFFM_INITIALIZED && *initial)
        SendMessageW(picker, BFFM_SETSELECTIONW, TRUE, context);
    return 0;
}

static void browse_folders(HWND dialog)
{
    HMODULE shell = load_system_library(L"shell32.dll"), ole = load_system_library(L"ole32.dll");
    BrowseForFolder browse = shell ? (BrowseForFolder)(void (*)(void))GetProcAddress(shell, "SHBrowseForFolderW") : NULL;
    PathFromFolder path_from_folder = shell ? (PathFromFolder)GetProcAddress(shell, "SHGetPathFromIDListW") : NULL;
    InitializeApartment initialize = ole ? (InitializeApartment)GetProcAddress(ole, "CoInitialize") : NULL;
    UninitializeApartment uninitialize = ole ? (UninitializeApartment)GetProcAddress(ole, "CoUninitialize") : NULL;
    FreeFolder free_folder = ole ? (FreeFolder)(void (*)(void))GetProcAddress(ole, "CoTaskMemFree") : NULL;
    if (browse && path_from_folder && initialize && uninitialize && free_folder && SUCCEEDED(initialize(NULL))) {
        WCHAR typed[MAX_PATH], initial[MAX_PATH], display[MAX_PATH], selected[MAX_PATH];
        BROWSEINFOW request = {0};
        LPITEMIDLIST folder;
        DWORD length;
        GetDlgItemTextW(dialog, IDC_FOLDER_NAME, typed, ARRAYSIZE(typed));
        length = GetFullPathNameW(typed, ARRAYSIZE(initial), initial, NULL);
        if (!length || length >= ARRAYSIZE(initial))
            initial[0] = 0;
        request.hwndOwner = dialog;
        request.pszDisplayName = display;
        request.lpszTitle = L"Select a folder for the file tree.";
        request.ulFlags = BIF_RETURNONLYFSDIRS;
        request.lpfn = start_folder_picker;
        request.lParam = (LPARAM)initial;
        folder = browse(&request);
        if (folder) {
            if (path_from_folder(folder, selected))
                SetDlgItemTextW(dialog, IDC_FOLDER_NAME, selected);
            else
                MessageBoxW(dialog, L"Select a folder with a filesystem path.", L"Change Folder", MB_OK | MB_ICONWARNING);
            free_folder(folder);
        }
        uninitialize();
    } else {
        MessageBoxW(dialog, L"The folder browser is unavailable. Enter a folder path in the text field.",
                    L"Change Folder", MB_OK | MB_ICONWARNING);
    }
    if (shell)
        FreeLibrary(shell);
    if (ole)
        FreeLibrary(ole);
}

static INT_PTR CALLBACK folder_dialog(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
    Browser *browser = (Browser *)GetWindowLongPtrW(dialog, DWLP_USER);
    if (message == WM_INITDIALOG) {
        browser = (Browser *)lparam;
        SetWindowLongPtrW(dialog, DWLP_USER, lparam);
        SendDlgItemMessageW(dialog, IDC_FOLDER_NAME, EM_SETLIMITTEXT, MAX_PATH - 1, 0);
        SetDlgItemTextW(dialog, IDC_FOLDER_NAME, browser->directory);
        return TRUE;
    }
    if (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL) {
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    }
    if (message == WM_COMMAND && LOWORD(wparam) == IDC_FOLDER_BROWSE) {
        browse_folders(dialog);
        return TRUE;
    }
    if (message == WM_COMMAND && LOWORD(wparam) == IDOK) {
        WCHAR input[MAX_PATH], path[MAX_PATH];
        DWORD length;
        GetDlgItemTextW(dialog, IDC_FOLDER_NAME, input, ARRAYSIZE(input));
        length = GetFullPathNameW(input, ARRAYSIZE(path), path, NULL);
        if (!length || length >= ARRAYSIZE(path) || !SetCurrentDirectoryW(path)) {
            MessageBoxW(dialog, L"Enter an accessible folder path.", L"Rhapsody", MB_OK | MB_ICONWARNING);
            return TRUE;
        }
        lstrcpyW(browser->directory, path);
        EndDialog(dialog, IDOK);
        return TRUE;
    }
    return FALSE;
}

BOOL browser_choose(Browser *browser)
{
    HINSTANCE instance = (HINSTANCE)GetWindowLongPtrW(browser->frame, GWLP_HINSTANCE);
    if (DialogBoxParamW(instance, MAKEINTRESOURCEW(IDR_FOLDER), browser->frame, folder_dialog,
                        (LPARAM)browser) != IDOK)
        return FALSE;
    if (browser->tree) {
        watch_stop(&browser->watch);
        if (browser->visible) {
            watch_start(&browser->watch, browser->directory, TRUE);
            install_root(browser);
        } else {
            TreeView_DeleteAllItems(browser->tree);
            browser->root = NULL;
        }
    }
    return TRUE;
}

void browser_refresh(Browser *browser)
{
    if (browser->visible) {
        if (!watch_handle(&browser->watch))
            watch_start(&browser->watch, browser->directory, TRUE);
        redraw(browser);
    }
}

void browser_changed(Browser *browser)
{
    if (watch_change(&browser->watch, browser->directory))
        redraw(browser);
}

static void activate(Browser *browser, HTREEITEM item, BOOL keyboard)
{
    Entry *entry = item ? item_entry(browser->tree, item, NULL) : NULL;
    if (!entry)
        return;
    if (directory(entry)) {
        if (keyboard && expandable(entry)) {
            UINT state = 0;
            WCHAR path[MAX_PATH];
            item_entry(browser->tree, item, &state);
            if ((state & (TVIS_EXPANDED | TVIS_EXPANDEDONCE)) == TVIS_EXPANDEDONCE && item_path(browser, item, path))
                refresh_branch(browser, item, path, FALSE);
            TreeView_Expand(browser->tree, item, TVE_TOGGLE);
        }
    } else {
        WCHAR path[MAX_PATH];
        if (item_path(browser, item, path))
            browser->open_file(path);
        else
            MessageBoxW(browser->frame, L"The file path exceeds the Windows path limit.",
                        L"Rhapsody", MB_OK | MB_ICONWARNING);
    }
}

static BOOL valid_leaf(const WCHAR *name)
{
    static const WCHAR *const devices[] = {L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$"};
    WCHAR stem[MAX_PATH];
    int i, length = lstrlenW(name), stem_length = 0;
    if (!length || length > 255 || name[length - 1] == L'.' || name[length - 1] == L' ')
        return FALSE;
    for (i = 0; i < length; i++) {
        const WCHAR *invalid;
        if (name[i] < 32)
            return FALSE;
        for (invalid = L"<>:\\/\"|?*"; *invalid; invalid++)
            if (name[i] == *invalid)
                return FALSE;
    }
    while (name[stem_length] && name[stem_length] != L'.')
        stem_length++;
    while (stem_length && name[stem_length - 1] == L' ')
        stem_length--;
    memcpy(stem, name, stem_length * sizeof(WCHAR));
    stem[stem_length] = 0;
    for (i = 0; i < (int)ARRAYSIZE(devices); i++)
        if (!lstrcmpiW(stem, devices[i]))
            return FALSE;
    if (stem_length == 4 && ((stem[3] >= L'1' && stem[3] <= L'9') ||
                            stem[3] == 0x00b9 || stem[3] == 0x00b2 || stem[3] == 0x00b3)) {
        stem[3] = 0;
        if (!lstrcmpiW(stem, L"COM") || !lstrcmpiW(stem, L"LPT"))
            return FALSE;
    }
    return TRUE;
}

static void operation_error(Browser *browser, const WCHAR *caption, const WCHAR *path, DWORD error)
{
    WCHAR reason[300], message[MAX_PATH + 330];
    if (!FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, error, 0,
                        reason, ARRAYSIZE(reason), NULL))
        wsprintfW(reason, L"Windows error %lu.", error);
    wsprintfW(message, L"%s\r\n\r\n%s", path, reason);
    MessageBoxW(browser->frame, message, caption, MB_OK | MB_ICONWARNING);
}

static Entry *editable_entry(Browser *browser, HTREEITEM item)
{
    return item && item != browser->root ? item_entry(browser->tree, item, NULL) : NULL;
}

static void rename_entry(Browser *browser, HTREEITEM item, const WCHAR *name)
{
    Entry *old = editable_entry(browser, item), *fresh;
    WCHAR before[MAX_PATH], after[MAX_PATH];
    DWORD error;
    HTREEITEM parent;
    TVITEMW value = {0};
    TVSORTCB sort = {0};
    if (!old || !lstrcmpW(old->name, name))
        return;
    if (!valid_leaf(old->name) || !valid_leaf(name)) {
        MessageBoxW(browser->frame, L"Enter a valid file or folder name.", L"Rename", MB_OK | MB_ICONWARNING);
        return;
    }
    parent = TreeView_GetParent(browser->tree, item);
    if (!item_path(browser, item, before) || !item_path(browser, parent, after) || !child_path(after, name, after)) {
        operation_error(browser, L"Could not rename", name, ERROR_FILENAME_EXCED_RANGE);
        return;
    }
    error = browser->path_change(before, after, FALSE);
    if (error) {
        operation_error(browser, L"Could not rename", before, error);
        return;
    }
    fresh = make_entry(name, old->attributes);
    if (!fresh) {
        operation_error(browser, L"Could not rename", before, ERROR_NOT_ENOUGH_MEMORY);
        return;
    }
    if (!MoveFileW(before, after)) {
        error = GetLastError();
        free(fresh);
        operation_error(browser, L"Could not rename", before, error);
        return;
    }
    value.hItem = item;
    value.mask = TVIF_TEXT | TVIF_PARAM;
    value.pszText = fresh->name;
    value.lParam = (LPARAM)fresh;
    if (SendMessageW(browser->tree, TVM_SETITEMW, 0, (LPARAM)&value)) {
        free(old);
        sort.hParent = parent;
        sort.lpfnCompare = sort_items;
        TreeView_SortChildrenCB(browser->tree, &sort, FALSE);
        TreeView_EnsureVisible(browser->tree, item);
    } else {
        free(fresh);
    }
    browser->path_change(before, after, TRUE);
    browser->refresh_pending = TRUE;
}

void browser_finish_edit(Browser *browser)
{
    HTREEITEM item = browser->rename_item;
    if (item) {
        rename_entry(browser, item, browser->rename_name);
        browser->rename_item = NULL;
    }
    if (browser->refresh_pending)
        redraw(browser);
}

static void delete_entry(Browser *browser, HTREEITEM item)
{
    Entry *entry = editable_entry(browser, item);
    WCHAR path[MAX_PATH], prompt[MAX_PATH + 100];
    DWORD error;
    HANDLE file;
    if (!entry || directory(entry))
        return;
    if (!valid_leaf(entry->name) || !item_path(browser, item, path)) {
        MessageBoxW(browser->frame, L"The file name cannot be used for deletion.", L"Delete File", MB_OK | MB_ICONWARNING);
        return;
    }
    if (browser->path_change(path, NULL, FALSE)) {
        MessageBoxW(browser->frame, L"Close this document before deleting its file.", L"Delete File", MB_OK | MB_ICONWARNING);
        return;
    }
    /* Deny replacement while the confirmation is open. Close before DeleteFileW. */
    file = CreateFileW(path, DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                       entry->attributes & FILE_ATTRIBUTE_REPARSE_POINT ? FILE_FLAG_OPEN_REPARSE_POINT : 0, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        operation_error(browser, L"Could not delete", path, GetLastError());
        return;
    }
    wsprintfW(prompt, L"Permanently delete this file?\r\n\r\n%s", path);
    error = MessageBoxW(browser->frame, prompt, L"Delete File", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
    CloseHandle(file);
    if (error != IDYES)
        return;
    if (!DeleteFileW(path)) {
        error = GetLastError();
        operation_error(browser, L"Could not delete", path, error);
        return;
    }
    browser->path_change(path, NULL, TRUE);
    redraw(browser);
}

static void tree_action(Browser *browser, HTREEITEM item, UINT command)
{
    if (!browser->visible || browser->editing || browser->rename_item)
        return;
    switch (command) {
    case IDM_TREE_OPEN:
        activate(browser, item, TRUE);
        break;
    case IDM_TREE_RENAME:
        if (editable_entry(browser, item))
            SendMessageW(browser->tree, TVM_EDITLABELW, 0, (LPARAM)item);
        break;
    case IDM_TREE_DELETE:
        delete_entry(browser, item);
        break;
    case IDM_REFRESH_TREE:
        browser_refresh(browser);
        break;
    }
}

static void context_menu(Browser *browser, HTREEITEM item, POINT screen)
{
    Entry *entry = item ? item_entry(browser->tree, item, NULL) : NULL;
    HMENU menu = CreatePopupMenu();
    UINT command;
    if (!menu)
        return;
    if (entry) {
        AppendMenuW(menu, MF_STRING, IDM_TREE_OPEN, L"&Open");
        if (item != browser->root) {
            AppendMenuW(menu, MF_STRING, IDM_TREE_RENAME, L"&Rename\tF2");
            if (!directory(entry))
                AppendMenuW(menu, MF_STRING, IDM_TREE_DELETE, L"&Delete\tDel");
        }
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    }
    AppendMenuW(menu, MF_STRING, IDM_REFRESH_TREE, L"Re&fresh\tF5");
    command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
                             screen.x, screen.y, 0, browser->frame, NULL);
    DestroyMenu(menu);
    if (command)
        tree_action(browser, item, command);
}

void browser_context(Browser *browser, LPARAM position)
{
    HTREEITEM item;
    POINT screen = {(short)LOWORD(position), (short)HIWORD(position)};
    if (!browser->visible)
        return;
    SetFocus(browser->tree);
    if (screen.x == -1 && screen.y == -1) {
        RECT rect;
        item = TreeView_GetSelection(browser->tree);
        screen = (POINT){0, 0};
        if (item && TreeView_GetItemRect(browser->tree, item, &rect, TRUE))
            screen = (POINT){rect.left, rect.bottom};
        ClientToScreen(browser->tree, &screen);
    } else {
        TVHITTESTINFO hit = {0};
        hit.pt = screen;
        ScreenToClient(browser->tree, &hit.pt);
        TreeView_HitTest(browser->tree, &hit);
        item = hit.hItem;
        if (item)
            TreeView_SelectItem(browser->tree, item);
    }
    context_menu(browser, item, screen);
}

BOOL browser_key(Browser *browser, WPARAM key)
{
    switch (key) {
    case VK_F2:
    case VK_DELETE:
        tree_action(browser, TreeView_GetSelection(browser->tree), key == VK_F2 ? IDM_TREE_RENAME : IDM_TREE_DELETE);
        return TRUE;
    case VK_F10:
        if (GetKeyState(VK_SHIFT) >= 0)
            return FALSE;
        /* fall through */
    case VK_APPS:
        browser_context(browser, -1);
        return TRUE;
    }
    return FALSE;
}

BOOL browser_notify(Browser *browser, const NMHDR *notification, LRESULT *result)
{
    if (!browser->tree || notification->hwndFrom != browser->tree)
        return FALSE;
    *result = 0;
    switch (notification->code) {
    case TVN_BEGINLABELEDITW: {
        const NMTVDISPINFOW *edit = (const NMTVDISPINFOW *)notification;
        *result = !editable_entry(browser, edit->item.hItem) || browser->rename_item;
        if (!*result) {
            browser->editing = TRUE;
            SendMessageW(TreeView_GetEditControl(browser->tree), EM_SETLIMITTEXT, MAX_PATH - 1, 0);
        }
        return TRUE;
    }
    case TVN_ENDLABELEDITW: {
        const NMTVDISPINFOW *edit = (const NMTVDISPINFOW *)notification;
        browser->editing = FALSE;
        if (edit->item.pszText && lstrlenW(edit->item.pszText) < MAX_PATH) {
            browser->rename_item = edit->item.hItem;
            lstrcpyW(browser->rename_name, edit->item.pszText);
        }
        if (browser->rename_item || browser->refresh_pending)
            PostMessageW(browser->frame, WM_BROWSER_EDIT_FINISHED, 0, 0);
        return TRUE;
    }
    case TVN_DELETEITEMW: {
        const NMTREEVIEWW *item = (const NMTREEVIEWW *)notification;
        free((Entry *)item->itemOld.lParam);
        return TRUE;
    }
    case TVN_ITEMEXPANDINGW: {
        const NMTREEVIEWW *item = (const NMTREEVIEWW *)notification;
        WCHAR path[MAX_PATH];
        if ((item->action & TVE_EXPAND) && item_path(browser, item->itemNew.hItem, path))
            refresh_branch(browser, item->itemNew.hItem, path, FALSE);
        return TRUE;
    }
    case TVN_KEYDOWN:
        if (((const NMTVKEYDOWN *)notification)->wVKey == VK_RETURN)
            activate(browser, TreeView_GetSelection(browser->tree), TRUE);
        return TRUE;
    case NM_RCLICK: {
        PostMessageW(browser->frame, WM_CONTEXTMENU, (WPARAM)browser->tree, (LPARAM)GetMessagePos());
        *result = TRUE;
        return TRUE;
    }
    case NM_DBLCLK: {
        DWORD screen = GetMessagePos();
        TVHITTESTINFO hit = {0};
        hit.pt.x = (short)LOWORD(screen);
        hit.pt.y = (short)HIWORD(screen);
        ScreenToClient(browser->tree, &hit.pt);
        TreeView_HitTest(browser->tree, &hit);
        if (hit.flags & TVHT_ONITEM)
            activate(browser, hit.hItem, FALSE);
        return TRUE;
    }
    default:
        return FALSE;
    }
}
