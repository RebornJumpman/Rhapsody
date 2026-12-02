#include "about.h"
#include "../../res/resource.h"
#include <lmcons.h>

typedef LONG (WINAPI *QueryVersion)(OSVERSIONINFOEXW *);

static const WCHAR *windows_name(const OSVERSIONINFOEXW *version)
{
    DWORD major = version->dwMajorVersion, minor = version->dwMinorVersion;
    BOOL workstation = version->wProductType == VER_NT_WORKSTATION;
    if (major == 10 && minor == 0) {
        if (!workstation)
            return L"Windows Server";
        return version->dwBuildNumber >= 22000 ? L"Windows 11" : L"Windows 10";
    }
    if (major == 6 && workstation) {
        static const WCHAR *const names[] = {L"Windows Vista", L"Windows 7", L"Windows 8", L"Windows 8.1"};
        if (minor < ARRAYSIZE(names))
            return names[minor];
    }
    if (major == 5) {
        if (minor == 0)
            return L"Windows 2000";
        if (minor == 1)
            return L"Windows XP";
        if (minor == 2)
            return workstation ? L"Windows XP x64 Edition" : L"Windows Server 2003";
    }
    return NULL;
}

static void show_system_details(HWND dialog)
{
    OSVERSIONINFOEXW version = {0};
    MEMORYSTATUSEX memory = {0};
    WCHAR text[128];
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    QueryVersion query = ntdll ? (QueryVersion)GetProcAddress(ntdll, "RtlGetVersion") : NULL;
    version.dwOSVersionInfoSize = sizeof(version);
    if ((query && query(&version) == 0) || GetVersionExW((OSVERSIONINFOW *)&version)) {
        const WCHAR *name = windows_name(&version);
        if (name)
            wsprintfW(text, L"%s (build %lu)", name, version.dwBuildNumber);
        else
            wsprintfW(text, L"Windows %lu.%lu (build %lu)", version.dwMajorVersion,
                      version.dwMinorVersion, version.dwBuildNumber);
    } else {
        lstrcpyW(text, L"Windows build unavailable");
    }
    SetDlgItemTextW(dialog, IDC_ABOUT_OS, text);

    memory.dwLength = sizeof(memory);
    if (GlobalMemoryStatusEx(&memory) && memory.ullTotalPhys) {
        unsigned long free_percent = (unsigned long)(100 * memory.ullAvailPhys / memory.ullTotalPhys);
        wsprintfW(text, L"%lu MB", (unsigned long)(memory.ullTotalPhys / (1024 * 1024)));
        SetDlgItemTextW(dialog, IDC_ABOUT_MEMORY, text);
        wsprintfW(text, L"%lu%% Free (RAM)", free_percent);
        SetDlgItemTextW(dialog, IDC_ABOUT_FREE, text);
    } else {
        SetDlgItemTextW(dialog, IDC_ABOUT_MEMORY, L"Unavailable");
        SetDlgItemTextW(dialog, IDC_ABOUT_FREE, L"Unavailable");
    }
}

static INT_PTR CALLBACK about_dialog(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
    switch (message) {
    case WM_INITDIALOG: {
        WCHAR user[UNLEN + 1], label[UNLEN + 32];
        DWORD length = ARRAYSIZE(user);
        HICON icon = (HICON)LoadImageW((HINSTANCE)lparam, MAKEINTRESOURCEW(IDI_RHAPSODY_ABOUT),
                                       IMAGE_ICON, 32, 32, LR_SHARED);
        SendDlgItemMessageW(dialog, IDC_ABOUT_ICON, STM_SETIMAGE, IMAGE_ICON, (LPARAM)icon);
        if (!GetUserNameW(user, &length) || !*user)
            lstrcpyW(user, L"Windows user");
        wsprintfW(label, L"%s under the MIT License", user);
        SetDlgItemTextW(dialog, IDC_ABOUT_USER, label);
        show_system_details(dialog);
        return TRUE;
    }
    case WM_COMMAND:
        if (LOWORD(wparam) != IDOK && LOWORD(wparam) != IDCANCEL)
            break;
        EndDialog(dialog, LOWORD(wparam));
        return TRUE;
    case WM_CLOSE:
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

void show_about(HWND owner)
{
    HINSTANCE instance = (HINSTANCE)GetWindowLongPtrW(owner, GWLP_HINSTANCE);
    DialogBoxParamW(instance, MAKEINTRESOURCEW(IDR_ABOUT), owner, about_dialog, (LPARAM)instance);
}
