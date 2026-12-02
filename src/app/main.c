#include <windows.h>
#include <commctrl.h>
#include "../../res/resource.h"
#include "source.h"
#include "about.h"
#include "../browser/browser.h"

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02e0
#endif

typedef BOOL (WINAPI *SetDpiContext)(HANDLE);
typedef HRESULT (WINAPI *SetDpiAwareness)(int);
typedef BOOL (WINAPI *SetDpiAware)(void);
typedef UINT (WINAPI *WindowDpi)(HWND);

static const WCHAR frame_class[] = L"RhapsodyFrame";
static Document document;
static Browser browser;
static HWND toolbar, status, surface, last_focus;
static HBITMAP find_zoom_bitmap;
static UINT dpi = 96;
static DWORD startup_ms;

static void enable_dpi_awareness(void)
{
    HMODULE user = GetModuleHandleW(L"user32.dll");
    SetDpiContext set_context = (SetDpiContext)GetProcAddress(user, "SetProcessDpiAwarenessContext");
    WCHAR system_path[MAX_PATH];
    UINT length;
    SetDpiAware set_aware;

    if (set_context && (set_context((HANDLE)(LONG_PTR)-4) ||
                        set_context((HANDLE)(LONG_PTR)-3)))
        return;

    length = GetSystemDirectoryW(system_path, ARRAYSIZE(system_path));
    if (length && length < ARRAYSIZE(system_path) - ARRAYSIZE(L"\\shcore.dll")) {
        HMODULE shcore;
        lstrcatW(system_path, L"\\shcore.dll");
        shcore = LoadLibraryW(system_path);
        if (shcore) {
            SetDpiAwareness set_awareness = (SetDpiAwareness)GetProcAddress(shcore, "SetProcessDpiAwareness");
            BOOL applied = set_awareness && SUCCEEDED(set_awareness(2));
            FreeLibrary(shcore);
            if (applied)
                return;
        }
    }

    set_aware = (SetDpiAware)GetProcAddress(user, "SetProcessDPIAware");
    if (set_aware)
        set_aware();
}

static UINT system_dpi(void)
{
    HDC dc = GetDC(NULL);
    UINT result = 96;
    if (dc) {
        int measured = GetDeviceCaps(dc, LOGPIXELSX);
        if (measured > 0)
            result = measured;
        ReleaseDC(NULL, dc);
    }
    return result;
}

static int scaled(int value)
{
    return MulDiv(value, dpi, 96);
}

static void layout_children(HWND frame)
{
    RECT client, bar;
    int width, top, bottom, parts[4], left = 0, height;

    if (!toolbar || !status || !surface)
        return;

    GetClientRect(frame, &client);
    width = client.right;
    SendMessageW(toolbar, TB_AUTOSIZE, 0, 0);
    GetWindowRect(toolbar, &bar);
    top = bar.bottom - bar.top;
    SendMessageW(status, WM_SIZE, 0, 0);
    GetWindowRect(status, &bar);
    bottom = client.bottom - (bar.bottom - bar.top);
    parts[0] = max(0, width - scaled(226));
    parts[1] = max(0, width - scaled(126));
    parts[2] = max(0, width - scaled(51));
    parts[3] = -1;
    SendMessageW(status, SB_SETPARTS, ARRAYSIZE(parts), (LPARAM)parts);
    height = max(0, bottom - top);
    if (browser.visible) {
        int tree_width = min(scaled(225), width / 2);
        MoveWindow(browser.tree, 0, top, tree_width, height, TRUE);
        left = min(width, tree_width + scaled(3));
    }
    MoveWindow(surface, left, top, width - left, height, TRUE);
}

static void set_child_metrics(void)
{
    SendMessageW(toolbar, TB_SETBUTTONSIZE, 0, MAKELPARAM(scaled(25), scaled(24)));
    SendMessageW(status, SB_SETMINHEIGHT, scaled(18), 0);
}

static BOOL create_children(HWND frame, HINSTANCE instance)
{
    TBBUTTON buttons[] = {
        {STD_FILENEW, IDM_NEW, TBSTATE_ENABLED, TBSTYLE_BUTTON, {0, 0}, 0, 0},
        {STD_FILEOPEN, IDM_OPEN, TBSTATE_ENABLED, TBSTYLE_BUTTON, {0, 0}, 0, 0},
        {STD_FILESAVE, IDM_SAVE, TBSTATE_ENABLED, TBSTYLE_BUTTON, {0, 0}, 0, 0},
        {0, 0, 0, TBSTYLE_SEP, {0, 0}, 0, 0},
        {0, IDM_REFRESH_TREE, 0, TBSTYLE_BUTTON, {0, 0}, 0, 0},
        {0, IDM_FIND, TBSTATE_ENABLED, TBSTYLE_BUTTON, {0, 0}, 0, 0},
        {0, IDM_ZOOM_IN, TBSTATE_ENABLED, TBSTYLE_BUTTON, {0, 0}, 0, 0},
        {0, IDM_ZOOM_OUT, TBSTATE_ENABLED, TBSTYLE_BUTTON, {0, 0}, 0, 0},
        {STD_HELP, IDM_ABOUT, TBSTATE_ENABLED, TBSTYLE_BUTTON, {0, 0}, 0, 0}
    };
    TBADDBITMAP bitmap = {HINST_COMMCTRL, IDB_STD_SMALL_COLOR};
    TBADDBITMAP refresh = {instance, IDB_REFRESH_TREE};
    TBADDBITMAP find_zoom = {0};
    COLORMAP face = {RGB(192, 192, 192), GetSysColor(COLOR_BTNFACE)};
    LRESULT refresh_index, find_index;
    WindowDpi get_dpi = (WindowDpi)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
    UINT window_dpi = get_dpi ? get_dpi(frame) : 0;
    if (window_dpi)
        dpi = window_dpi;

    toolbar = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL,
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBSTYLE_FLAT | TBSTYLE_TOOLTIPS,
                             0, 0, 0, 0, frame, NULL, instance, NULL);
    status = CreateWindowExW(0, STATUSCLASSNAMEW, NULL, WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
                            0, 0, 0, 0, frame, NULL, instance, NULL);
    surface = editor_create(frame, instance, &document, dpi);
    if (!toolbar || !status || !surface)
        return FALSE;

    SendMessageW(toolbar, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
    SendMessageW(toolbar, TB_SETBITMAPSIZE, 0, MAKELPARAM(16, 16));
    set_child_metrics();
    if (SendMessageW(toolbar, TB_ADDBITMAP, 0, (LPARAM)&bitmap) == -1)
        return FALSE;
    refresh_index = SendMessageW(toolbar, TB_ADDBITMAP, 1, (LPARAM)&refresh);
    find_zoom_bitmap = CreateMappedBitmap(instance, IDB_FIND_ZOOM, 0, &face, 1);
    if (!find_zoom_bitmap)
        return FALSE;
    find_zoom.nID = (UINT_PTR)find_zoom_bitmap;
    find_index = SendMessageW(toolbar, TB_ADDBITMAP, 3, (LPARAM)&find_zoom);
    if (refresh_index == -1 || find_index == -1)
        return FALSE;
    buttons[4].iBitmap = (int)refresh_index;
    buttons[5].iBitmap = (int)find_index;
    buttons[6].iBitmap = (int)find_index + 1;
    buttons[7].iBitmap = (int)find_index + 2;
    if (!SendMessageW(toolbar, TB_ADDBUTTONS, ARRAYSIZE(buttons), (LPARAM)buttons))
        return FALSE;

    SendMessageW(toolbar, CCM_SETUNICODEFORMAT, TRUE, 0);
    browser_init(&browser, frame, source_open_path, source_tree_path_change);
    last_focus = surface;
    layout_children(frame);
    return source_attach(frame, surface, status, &document);
}

static void show_browser(HWND window, BOOL visible)
{
    HMENU menu = GetMenu(window);
    if (!visible && browser.visible) {
        if (GetFocus() == browser.tree)
            SetFocus(surface);
        if (last_focus == browser.tree)
            last_focus = surface;
    }
    if (!browser_show(&browser, visible))
        return;
    CheckMenuItem(menu, IDM_FILE_TREE, MF_BYCOMMAND | (browser.visible ? MF_CHECKED : MF_UNCHECKED));
    EnableMenuItem(menu, IDM_REFRESH_TREE, MF_BYCOMMAND | (browser.visible ? MF_ENABLED : MF_GRAYED));
    SendMessageW(toolbar, TB_ENABLEBUTTON, IDM_REFRESH_TREE, MAKELPARAM(browser.visible, 0));
    layout_children(window);
    if (visible)
        SetFocus(browser.tree);
}

static void change_zoom(HWND frame, int direction)
{
    HMENU menu = GetMenu(frame);
    int level;
    BOOL in, out;
    editor_zoom(surface, direction);
    level = editor_zoom_level(surface);
    in = level < EDITOR_ZOOM_MAX;
    out = level > EDITOR_ZOOM_MIN;
    EnableMenuItem(menu, IDM_ZOOM_IN, MF_BYCOMMAND | (in ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(menu, IDM_ZOOM_OUT, MF_BYCOMMAND | (out ? MF_ENABLED : MF_GRAYED));
    SendMessageW(toolbar, TB_ENABLEBUTTON, IDM_ZOOM_IN, MAKELPARAM(in, 0));
    SendMessageW(toolbar, TB_ENABLEBUTTON, IDM_ZOOM_OUT, MAKELPARAM(out, 0));
}

static void next_pane(void)
{
    HWND focused = GetFocus();
    if (focused == toolbar) {
        SendMessageW(toolbar, TB_SETHOTITEM, (WPARAM)-1, 0);
        SetFocus(surface);
    } else if (browser.visible && focused != browser.tree) {
        SetFocus(browser.tree);
    } else {
        SetFocus(toolbar);
        SendMessageW(toolbar, TB_SETHOTITEM, SendMessageW(toolbar, TB_COMMANDTOINDEX, IDM_ABOUT, 0), 0);
    }
}

static BOOL toolbar_key(HWND frame, WPARAM key)
{
    int item = (int)SendMessageW(toolbar, TB_GETHOTITEM, 0, 0);
    TBBUTTON button;
    if (key == VK_RETURN || key == VK_SPACE) {
        if (item >= 0 && SendMessageW(toolbar, TB_GETBUTTON, item, (LPARAM)&button) &&
            (button.fsState & TBSTATE_ENABLED) && !(button.fsStyle & TBSTYLE_SEP))
            SendMessageW(frame, WM_COMMAND, button.idCommand, 0);
        return TRUE;
    }
    if (key == VK_LEFT || key == VK_RIGHT) {
        int count = (int)SendMessageW(toolbar, TB_BUTTONCOUNT, 0, 0);
        int step = key == VK_LEFT ? count - 1 : 1, attempts = count;
        while (attempts-- > 0) {
            item = (item + step + count) % count;
            if (SendMessageW(toolbar, TB_GETBUTTON, item, (LPARAM)&button) &&
                !(button.fsStyle & TBSTYLE_SEP) && (button.fsState & TBSTATE_ENABLED)) {
                SendMessageW(toolbar, TB_SETHOTITEM, item, 0);
                break;
            }
        }
        return TRUE;
    }
    return FALSE;
}

static void show_notice(HWND window, int resource_id, const WCHAR *caption)
{
    HINSTANCE instance = (HINSTANCE)GetWindowLongPtrW(window, GWLP_HINSTANCE);
    HRSRC resource = FindResourceW(instance, MAKEINTRESOURCEW(resource_id), RT_RCDATA);
    HGLOBAL data = resource ? LoadResource(instance, resource) : NULL;
    const char *utf8 = data ? LockResource(data) : NULL;
    int size = resource ? SizeofResource(instance, resource) : 0;
    WCHAR notice[4096];
    int count = utf8 ? MultiByteToWideChar(CP_UTF8, 0, utf8, size, notice, ARRAYSIZE(notice) - 1) : 0;
    if (count > 0) {
        notice[count] = 0;
        MessageBoxW(window, notice, caption, MB_OK);
    }
}

static LRESULT CALLBACK frame_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (source_find_message(message, lparam))
        return 0;
    switch (message) {
    case WM_CREATE:
        return create_children(window, ((const CREATESTRUCTW *)lparam)->hInstance) ? 0 : -1;
    case WM_SETFOCUS:
        SetFocus(last_focus);
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wparam) == WA_INACTIVE) {
            HWND focused = GetFocus();
            if (focused == surface || focused == toolbar || (browser.visible && focused == browser.tree))
                last_focus = focused;
        }
        break;
    case WM_SIZE:
        if (wparam != SIZE_MINIMIZED)
            layout_children(window);
        return 0;
    case WM_DPICHANGED: {
        const RECT *suggested = (const RECT *)lparam;
        dpi = LOWORD(wparam);
        set_child_metrics();
        editor_set_dpi(surface, dpi);
        SetWindowPos(window, NULL, suggested->left, suggested->top,
                     suggested->right - suggested->left, suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        layout_children(window);
        return 0;
    }
    case WM_NOTIFY: {
        const NMHDR *notification = (const NMHDR *)lparam;
        LRESULT result;
        if (browser_notify(&browser, notification, &result))
            return result;
        if (notification->code == TTN_GETDISPINFOW) {
            NMTTDISPINFOW *tooltip = (NMTTDISPINFOW *)lparam;
            switch (notification->idFrom) {
            case IDM_NEW: tooltip->lpszText = L"New"; break;
            case IDM_OPEN: tooltip->lpszText = L"Open"; break;
            case IDM_SAVE: tooltip->lpszText = L"Save"; break;
            case IDM_REFRESH_TREE: tooltip->lpszText = L"Refresh File Tree (F5)"; break;
            case IDM_FIND: tooltip->lpszText = L"Find (Ctrl+F)"; break;
            case IDM_ZOOM_IN: tooltip->lpszText = L"Zoom In"; break;
            case IDM_ZOOM_OUT: tooltip->lpszText = L"Zoom Out"; break;
            case IDM_ABOUT: tooltip->lpszText = L"About Rhapsody"; break;
            }
        }
        break;
    }
    case WM_EDITOR_CHANGED:
        source_update();
        return 0;
    case WM_EDITOR_PASTE_IMAGE:
        source_paste_image();
        return 0;
    case WM_BROWSER_EDIT_FINISHED:
        browser_finish_edit(&browser);
        return 0;
    case WM_CONTEXTMENU:
        if ((HWND)wparam == browser.tree && browser.visible) {
            browser_context(&browser, lparam);
            return 0;
        }
        break;
    case WM_COMMAND:
        if (source_command(LOWORD(wparam)))
            return 0;
        switch (LOWORD(wparam)) {
        case IDM_EXIT:
            SendMessageW(window, WM_CLOSE, 0, 0);
            return 0;
        case IDM_NEXT_PANE:
            next_pane();
            return 0;
        case IDM_FILE_TREE:
            show_browser(window, !browser.visible);
            return 0;
        case IDM_CHANGE_FOLDER:
            if (browser_choose(&browser))
                show_browser(window, TRUE);
            return 0;
        case IDM_REFRESH_TREE:
            browser_refresh(&browser);
            return 0;
        case IDM_ZOOM_IN:
        case IDM_ZOOM_OUT:
            change_zoom(window, LOWORD(wparam) == IDM_ZOOM_IN ? 1 : -1);
            return 0;
        case IDM_ABOUT:
            show_about(window);
            return 0;
        case IDM_DIAGNOSTICS: {
            WCHAR contents[300];
            DWORD parse_us, layout_us;
            int used = wsprintfW(contents, L"Rhapsody\r\nWin32 Markdown Editor\r\n\r\n"
                                 L"Startup to first paint: %lu ms", startup_ms);
            if (browser.visible) {
                const WCHAR *backend = browser.watch.kind == WATCH_DIRECTORY ? L"ReadDirectoryChangesW" :
                                       browser.watch.kind == WATCH_LEGACY ? L"FindFirstChangeNotificationW" :
                                       L"manual refresh";
                used += wsprintfW(contents + used, L"\r\nFile tree updates: %s", backend);
            }
            if (editor_markdown_timing(surface, &parse_us, &layout_us))
                wsprintfW(contents + used, L"\r\nLast Markdown parse: %lu.%03lu ms"
                          L"\r\nLast viewport paint: %lu.%03lu ms",
                          parse_us / 1000, parse_us % 1000, layout_us / 1000, layout_us % 1000);
            MessageBoxW(window, contents, L"Rhapsody Diagnostics", MB_OK | MB_ICONINFORMATION);
            return 0;
        }
        case IDM_LICENSE:
            show_notice(window, IDR_LICENSE, L"Rhapsody - MIT License");
            return 0;
        case IDM_NOTICES:
            show_notice(window, IDR_MD4C_NOTICE, L"MD4C 0.5.2");
            return 0;
        case IDM_STB_NOTICE:
            show_notice(window, IDR_STB_NOTICE, L"stb_image and stb_image_write");
            return 0;
        case IDM_MINIZ_NOTICE:
            show_notice(window, IDR_MINIZ_NOTICE, L"miniz 3.0.2");
            return 0;
        }
        break;
    case WM_CLOSE:
        if (source_can_close())
            DestroyWindow(window);
        return 0;
    case WM_DESTROY:
        browser_destroy(&browser);
        PostQuitMessage(0);
        return 0;
    case WM_NCDESTROY:
        if (find_zoom_bitmap)
            DeleteObject(find_zoom_bitmap);
        break;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

static BOOL next_message(MSG *message)
{
    for (;;) {
        HANDLE event = watch_handle(&browser.watch);
        DWORD wait;
        if (!event)
            return GetMessageW(message, NULL, 0, 0);
        if (PeekMessageW(message, NULL, 0, 0, PM_REMOVE))
            return message->message != WM_QUIT;
        wait = MsgWaitForMultipleObjectsEx(1, &event, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (wait == WAIT_OBJECT_0)
            browser_changed(&browser);
        else if (wait != WAIT_OBJECT_0 + 1)
            watch_stop(&browser.watch);
    }
}

static BOOL register_classes(HINSTANCE instance)
{
    WNDCLASSEXW window = {0};
    window.cbSize = sizeof(window);
    window.hInstance = instance;
    window.lpfnWndProc = frame_proc;
    window.hCursor = LoadCursorW(NULL, IDC_ARROW);
    window.hIcon = (HICON)LoadImageW(instance, MAKEINTRESOURCEW(IDI_RHAPSODY_ABOUT),
                                    IMAGE_ICON, 32, 32, LR_SHARED);
    window.hIconSm = (HICON)LoadImageW(instance, MAKEINTRESOURCEW(IDI_RHAPSODY_SMALL),
                                      IMAGE_ICON, 16, 16, LR_SHARED);
    window.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    window.lpszMenuName = MAKEINTRESOURCEW(IDR_MENU);
    window.lpszClassName = frame_class;
    return window.hIcon && window.hIconSm && editor_register(instance) && RegisterClassExW(&window) != 0;
}

static void record_startup(void)
{
    FILETIME created, exited, kernel, user, now;
    ULARGE_INTEGER start, finish;

    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
        return;
    GetSystemTimeAsFileTime(&now);
    start.LowPart = created.dwLowDateTime;
    start.HighPart = created.dwHighDateTime;
    finish.LowPart = now.dwLowDateTime;
    finish.HighPart = now.dwHighDateTime;
    if (finish.QuadPart >= start.QuadPart)
        startup_ms = (DWORD)((finish.QuadPart - start.QuadPart) / 10000);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR command_line, int show)
{
    INITCOMMONCONTROLSEX controls = {sizeof(controls), ICC_BAR_CLASSES};
    HWND frame;
    HACCEL accelerators;
    MSG message;
    BOOL result;
    (void)previous;
    CreateMutexW(NULL, FALSE, L"RhapsodyEditorMutex");

    enable_dpi_awareness();
    dpi = system_dpi();
    if (!doc_init(&document) || !InitCommonControlsEx(&controls) || !register_classes(instance))
        goto startup_failed;
    accelerators = LoadAcceleratorsW(instance, MAKEINTRESOURCEW(IDR_ACCELERATOR));
    if (!accelerators)
        goto startup_failed;
    frame = CreateWindowExW(0, frame_class, L"Untitled - Rhapsody",
                            WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                            scaled(700), scaled(500), NULL, NULL, instance, NULL);
    if (!frame)
        goto startup_failed;

    ShowWindow(frame, show);
    source_open_argument(command_line);
    RedrawWindow(frame, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    record_startup();
    while ((result = next_message(&message)) > 0) {
        HWND label_edit = browser.editing ? TreeView_GetEditControl(browser.tree) : NULL;
        if (source_dialog_message(&message))
            continue;
        if (browser.visible && message.hwnd == browser.tree &&
            (message.message == WM_KEYDOWN || (message.message == WM_SYSKEYDOWN && message.wParam == VK_F10)) &&
            browser_key(&browser, message.wParam))
            continue;
        if (message.hwnd == toolbar && message.message == WM_KEYDOWN && toolbar_key(frame, message.wParam))
            continue;
        if ((label_edit && message.hwnd == label_edit) ||
            !TranslateAcceleratorW(frame, accelerators, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    doc_dispose(&document);
    return result == -1 ? 1 : (int)message.wParam;

startup_failed:
    doc_dispose(&document);
    MessageBoxW(NULL, L"Rhapsody could not create its main window.", L"Rhapsody", MB_OK | MB_ICONERROR);
    return 1;
}
