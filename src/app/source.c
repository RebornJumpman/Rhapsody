#include "source.h"
#include "search.h"
#include "../editor/format.h"
#include "../image/image.h"
#include "../output/output.h"
#include "../output/print.h"
#include "../../res/resource.h"
#include <commctrl.h>
#include <commdlg.h>
#include <stdlib.h>

enum { RECENT_COUNT = 8 };
static const MarkdownDialect default_dialect = MD_GFM;

static const WCHAR settings_key[] = L"Software\\Rhapsody";
static const WCHAR dialects_key[] = L"Software\\Rhapsody\\Dialects";
static WCHAR path[MAX_PATH], recent[RECENT_COUNT][MAX_PATH];
static WCHAR find_text[SEARCH_TEXT_MAX], replace_text[SEARCH_TEXT_MAX];
static WCHAR title[MAX_PATH + 32];
static HWND owner, editor, status_bar, find_dialog;
static HMENU recent_menu;
static UINT find_message;
static Document *document;
static BOOL wrap = TRUE, replacing;
static EditorView presentation = EDITOR_RENDERED;
static BOOL typewriter, focus_mode;
static MarkdownDialect dialect = MD_GFM;
static DWORD find_flags = FR_DOWN;
static FINDREPLACEW find_request;

static const WCHAR *base_name(const WCHAR *name)
{
    const WCHAR *base = name;
    for (; *name; name++)
        if (*name == L'\\' || *name == L'/')
            base = name + 1;
    return base;
}

static void enable(HMENU menu, UINT command, BOOL enabled)
{
    EnableMenuItem(menu, command, MF_BYCOMMAND | (enabled ? MF_ENABLED : MF_GRAYED));
}

void source_update(void)
{
    HMENU menu;
    WCHAR next_title[MAX_PATH + 32], position[80], words[48], zoom[16];
    int line;
    BOOL has_selection;
    BOOL reading = presentation == EDITOR_READER;
    DWORD parse_time, layout_time;
    if (!document)
        return;
    menu = GetMenu(owner);
    line = doc_line_at(document, document->selection.caret);
    has_selection = document->selection.caret != document->selection.anchor;
    wsprintfW(next_title, L"%s%s - Rhapsody", *path ? base_name(path) : L"Untitled",
               doc_modified(document) ? L" *" : L"");
    if (lstrcmpW(next_title, title)) {
        lstrcpyW(title, next_title);
        SetWindowTextW(owner, title);
    }
    wsprintfW(position, L"Ln %d, Col %d", line + 1, document->selection.caret - document->lines[line] + 1);
    wsprintfW(words, document->words == 1 ? L"%d word" : L"%d words", document->words);
    wsprintfW(zoom, L"%d%%", editor_zoom_level(editor));
    SendMessageW(status_bar, SB_SETTEXTW, 0, (LPARAM)position);
    SendMessageW(status_bar, SB_SETTEXTW, 1, (LPARAM)words);
    SendMessageW(status_bar, SB_SETTEXTW, 2,
                 (LPARAM)(reading ? L"Reader" :
                          editor_markdown_timing(editor, &parse_time, &layout_time) ? L"Rendered" : L"Source"));
    SendMessageW(status_bar, SB_SETTEXTW, 3, (LPARAM)zoom);
    enable(menu, IDM_UNDO, !reading && document->history_cursor != 0);
    enable(menu, IDM_REDO, !reading && document->history_cursor < document->history_count);
    enable(menu, IDM_CUT, !reading && has_selection);
    enable(menu, IDM_COPY, has_selection);
    enable(menu, IDM_DELETE, !reading && has_selection);
    enable(menu, IDM_PASTE, !reading);
    enable(menu, IDM_REPLACE, !reading);
}

static void set_presentation(void)
{
    HMENU menu = GetMenu(owner);
    BOOL reading = presentation == EDITOR_READER;
    int command;
    CheckMenuItem(menu, IDM_SOURCE, MF_BYCOMMAND | (presentation == EDITOR_SOURCE ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(menu, IDM_RENDERED, MF_BYCOMMAND | (presentation == EDITOR_RENDERED ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(menu, IDM_READER, MF_BYCOMMAND | (reading ? MF_CHECKED : MF_UNCHECKED));
    for (command = IDM_HEADING_1; command <= IDM_LINK; command++)
        enable(menu, command, !reading);
    if (reading && find_dialog && replacing)
        SendMessageW(find_dialog, WM_CLOSE, 0, 0);
    CheckMenuRadioItem(GetSubMenu(menu, 3), IDM_COMMONMARK, IDM_PANDOC, IDM_COMMONMARK + dialect, MF_BYCOMMAND);
    editor_markdown(editor, presentation, dialect);
    source_update();
}

static MarkdownDialect load_dialect(const WCHAR *filename)
{
    HKEY key;
    DWORD type, size = sizeof(DWORD), value = default_dialect;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, dialects_key, 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS) {
        if (RegQueryValueExW(key, filename, NULL, &type, (BYTE *)&value, &size) != ERROR_SUCCESS ||
            type != REG_DWORD || size != sizeof(DWORD) || value >= MD_DIALECT_COUNT)
            value = default_dialect;
        RegCloseKey(key);
    }
    return (MarkdownDialect)value;
}

static void remember_dialect(void)
{
    HKEY key;
    DWORD value = dialect;
    if (*path && RegCreateKeyExW(HKEY_CURRENT_USER, dialects_key, 0, NULL, 0, KEY_SET_VALUE, NULL,
                                 &key, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(key, path, 0, REG_DWORD, (const BYTE *)&value, sizeof(value));
        RegCloseKey(key);
    }
}

static void update_recent_menu(void)
{
    int i;
    while (GetMenuItemCount(recent_menu) > 0)
        DeleteMenu(recent_menu, 0, MF_BYPOSITION);
    for (i = 0; i < RECENT_COUNT && recent[i][0]; i++) {
        WCHAR label[MAX_PATH * 2 + 8];
        int j, used = wsprintfW(label, L"&%d ", i + 1);
        for (j = 0; recent[i][j]; j++) {
            if (recent[i][j] == L'&')
                label[used++] = L'&';
            label[used++] = recent[i][j];
        }
        label[used] = 0;
        AppendMenuW(recent_menu, MF_STRING, IDM_RECENT_FIRST + i, label);
    }
    if (!i)
        AppendMenuW(recent_menu, MF_STRING | MF_GRAYED, IDM_RECENT_FIRST, L"(Empty)");
}

static void read_recent(void)
{
    HKEY key;
    int i, used = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, settings_key, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
        return;
    for (i = 0; i < RECENT_COUNT; i++) {
        WCHAR name[16], value[MAX_PATH] = {0};
        DWORD bytes = sizeof(value), type;
        wsprintfW(name, L"Recent%d", i);
        if (RegQueryValueExW(key, name, NULL, &type, (BYTE *)value, &bytes) == ERROR_SUCCESS &&
            type == REG_SZ && bytes >= sizeof(WCHAR) && bytes <= sizeof(value) &&
            !(bytes % sizeof(WCHAR)) && value[0] && !value[bytes / sizeof(WCHAR) - 1])
            lstrcpyW(recent[used++], value);
    }
    RegCloseKey(key);
}

static void write_recent(void)
{
    HKEY key;
    int i;
    update_recent_menu();
    if (RegCreateKeyExW(HKEY_CURRENT_USER, settings_key, 0, NULL, REG_OPTION_NON_VOLATILE,
                        KEY_SET_VALUE, NULL, &key, NULL) != ERROR_SUCCESS)
        return;
    for (i = 0; i < RECENT_COUNT; i++) {
        WCHAR name[16];
        wsprintfW(name, L"Recent%d", i);
        if (recent[i][0])
            RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)recent[i],
                           (lstrlenW(recent[i]) + 1) * sizeof(WCHAR));
        else
            RegDeleteValueW(key, name);
    }
    RegCloseKey(key);
}

static void remember_file(const WCHAR *current)
{
    int i, found = RECENT_COUNT - 1;
    for (i = 0; i < RECENT_COUNT && recent[i][0]; i++) {
        if (!lstrcmpiW(current, recent[i])) {
            found = i;
            break;
        }
    }
    if (found)
        MoveMemory(recent + 1, recent, (size_t)found * sizeof(recent[0]));
    lstrcpyW(recent[0], current);
    write_recent();
}

static const WCHAR *moved_suffix(const WCHAR *filename, const WCHAR *from)
{
    WCHAR prefix[MAX_PATH];
    int length = lstrlenW(from), size = lstrlenW(filename);
    if (size < length || (size > length && filename[length] != L'\\'))
        return NULL;
    CopyMemory(prefix, filename, length * sizeof(WCHAR));
    prefix[length] = 0;
    return lstrcmpiW(prefix, from) ? NULL : filename + length;
}

static BOOL file_identity(const WCHAR *name, BY_HANDLE_FILE_INFORMATION *info)
{
    HANDLE file = CreateFileW(name, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              NULL, OPEN_EXISTING, 0, NULL);
    BOOL found;
    if (file == INVALID_HANDLE_VALUE)
        return FALSE;
    found = GetFileInformationByHandle(file, info);
    CloseHandle(file);
    return found && (info->nFileIndexHigh || info->nFileIndexLow);
}

static BOOL same_file(const WCHAR *left, const WCHAR *right)
{
    BY_HANDLE_FILE_INFORMATION a, b;
    return file_identity(left, &a) && file_identity(right, &b) &&
           a.dwVolumeSerialNumber == b.dwVolumeSerialNumber &&
           a.nFileIndexHigh == b.nFileIndexHigh && a.nFileIndexLow == b.nFileIndexLow;
}

DWORD source_tree_path_change(const WCHAR *old_path, const WCHAR *new_path, BOOL commit)
{
    const WCHAR *suffix = moved_suffix(path, old_path);
    int new_length = new_path ? lstrlenW(new_path) : 0, i, used = 0;
    if (!commit) {
        if (!new_path && (suffix || (*path && same_file(path, old_path))))
            return ERROR_SHARING_VIOLATION;
        if (suffix && new_length + lstrlenW(suffix) >= MAX_PATH)
            return ERROR_FILENAME_EXCED_RANGE;
        return ERROR_SUCCESS;
    }
    if (new_path && suffix) {
        WCHAR new_file[MAX_PATH];
        lstrcpyW(new_file, new_path);
        lstrcatW(new_file, suffix);
        lstrcpyW(path, new_file);
        remember_dialect();
        if (editor_document_path(editor, path))
            editor_refresh(editor);
        source_update();
    }
    for (i = 0; i < RECENT_COUNT && recent[i][0]; i++) {
        WCHAR new_file[MAX_PATH];
        int j;
        suffix = moved_suffix(recent[i], old_path);
        if (suffix) {
            if (!new_path || new_length + lstrlenW(suffix) >= MAX_PATH)
                continue;
            lstrcpyW(new_file, new_path);
            lstrcatW(new_file, suffix);
        } else {
            lstrcpyW(new_file, recent[i]);
        }
        for (j = 0; j < used && lstrcmpiW(recent[j], new_file); j++)
            ;
        if (j == used)
            lstrcpyW(recent[used++], new_file);
    }
    for (i = used; i < RECENT_COUNT; i++)
        recent[i][0] = 0;
    write_recent();
    return ERROR_SUCCESS;
}

BOOL source_attach(HWND frame, HWND control, HWND status, Document *doc)
{
    HMENU file = GetSubMenu(GetMenu(frame), 0);
    find_message = RegisterWindowMessageW(FINDMSGSTRINGW);
    recent_menu = CreatePopupMenu();
    if (!find_message || !recent_menu ||
        !InsertMenuW(file, IDM_EXIT, MF_BYCOMMAND | MF_POPUP | MF_STRING,
                     (UINT_PTR)recent_menu, L"Recent &Files")) {
        if (recent_menu)
            DestroyMenu(recent_menu);
        return FALSE;
    }
    owner = frame;
    editor = control;
    status_bar = status;
    document = doc;
    read_recent();
    update_recent_menu();
    set_presentation();
    source_update();
    return TRUE;
}

static void file_error(BOOL saving, const WCHAR *filename, DWORD error, DWORD bad_byte)
{
    WCHAR message[MAX_PATH + 400], reason[320];
    if (error == ERROR_NO_UNICODE_TRANSLATION && !saving)
        wsprintfW(reason, L"Invalid UTF-8 at byte offset %lu.", bad_byte);
    else if (error == ERROR_FILE_TOO_LARGE)
        lstrcpyW(reason, L"The document exceeds the 32-million UTF-16 code unit limit.");
    else if (!FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                             NULL, error, 0, reason, ARRAYSIZE(reason), NULL))
        wsprintfW(reason, L"Windows error %lu.", error);
    wsprintfW(message, L"Could not %s:\r\n%s\r\n\r\n%s",
               saving ? L"save" : L"open", filename, reason);
    MessageBoxW(owner, message, L"Rhapsody", MB_OK | MB_ICONERROR);
}

static BOOL choose_file(BOOL saving, WCHAR *filename)
{
    OPENFILENAMEW request = {0};
    WCHAR directory[MAX_PATH];
    DWORD length = GetCurrentDirectoryW(ARRAYSIZE(directory), directory);
    request.lStructSize = sizeof(request);
    request.hwndOwner = owner;
    request.lpstrFilter = L"Markdown files\0*.md;*.markdown\0Text files\0*.txt\0All files\0*.*\0";
    request.lpstrFile = filename;
    if (length && length < ARRAYSIZE(directory))
        request.lpstrInitialDir = directory;
    request.nMaxFile = MAX_PATH;
    request.lpstrDefExt = saving ? L"md" : NULL;
    request.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_HIDEREADONLY | OFN_PATHMUSTEXIST |
                    (saving ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (saving ? GetSaveFileNameW(&request) : GetOpenFileNameW(&request))
        return TRUE;
    if (CommDlgExtendedError())
        MessageBoxW(owner, L"Windows could not open the file dialog.", L"Rhapsody", MB_OK | MB_ICONERROR);
    return FALSE;
}

static BOOL save(BOOL as)
{
    WCHAR filename[MAX_PATH];
    DWORD error;
    lstrcpyW(filename, path);
    if ((as || !*filename) && !choose_file(TRUE, filename))
        return FALSE;
    if (!doc_save(document, filename, &error)) {
        file_error(TRUE, filename, error, 0);
        return FALSE;
    }
    lstrcpyW(path, filename);
    if (editor_document_path(editor, path))
        editor_refresh(editor);
    remember_file(path);
    remember_dialect();
    source_update();
    return TRUE;
}

static void export_document(UINT command)
{
    WCHAR filename[MAX_PATH] = {0}, absolute[MAX_PATH];
    const WCHAR *name = *path ? base_name(path) : L"Untitled";
    const WCHAR *extension = name;
    OPENFILENAMEW request = {0};
    Markdown md = {0};
    DWORD length, error;
    BOOL success;
    BOOL pdf = command == IDM_EXPORT_PDF;
    for (; *name; name++)
        if (*name == L'.')
            extension = name;
    name = *path ? base_name(path) : L"Untitled";
    length = extension == name ? lstrlenW(name) : extension - name;
    if (length < MAX_PATH - 6) {
        CopyMemory(filename, name, length * sizeof(WCHAR));
        lstrcpyW(filename + length, pdf ? L".pdf" : L".html");
    }
    request.lStructSize = sizeof(request);
    request.hwndOwner = owner;
    request.lpstrFilter = pdf ? L"PDF documents\0*.pdf\0" : L"HTML documents\0*.html;*.htm\0";
    request.lpstrDefExt = pdf ? L"pdf" : L"html";
    request.lpstrFile = filename;
    request.nMaxFile = MAX_PATH;
    request.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameW(&request)) {
        if (CommDlgExtendedError())
            MessageBoxW(owner, L"Windows could not open the export dialog.", L"Rhapsody", MB_OK | MB_ICONERROR);
        return;
    }
    length = GetFullPathNameW(filename, ARRAYSIZE(absolute), absolute, NULL);
    if (!length || length >= ARRAYSIZE(absolute) || (*path && !lstrcmpiW(path, absolute))) {
        MessageBoxW(owner, L"Choose an export file different from the Markdown document.", L"Rhapsody", MB_OK | MB_ICONWARNING);
        return;
    }
    if (!markdown_parse(&md, document, dialect)) {
        file_error(TRUE, filename, ERROR_NOT_ENOUGH_MEMORY, 0);
        return;
    }
    if (pdf) {
        int unencodable = pdf_unencodable(&md);
        if (unencodable) {
            WCHAR prompt[320];
            wsprintfW(prompt, L"%d character(s) cannot be represented by the PDF's WinAnsi fonts. "
                       L"Continue with question marks in their place?", unencodable);
            if (MessageBoxW(owner, prompt, L"Export PDF", MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2) != IDOK) {
                markdown_dispose(&md);
                return;
            }
        }
        success = export_pdf(&md, path, absolute, &error);
    } else {
        success = export_html(&md, path, absolute, command == IDM_EXPORT_HTML, &error);
    }
    markdown_dispose(&md);
    if (!success)
        file_error(TRUE, filename, error, 0);
}

static BOOL blank_source_line(int line)
{
    int offset, end = doc_line_end(document, line);
    for (offset = document->lines[line]; offset < end; offset++) {
        WCHAR ch = doc_unit(document, offset).ch;
        if (ch != L' ' && ch != L'\t')
            return FALSE;
    }
    return TRUE;
}

static BOOL insert_image_link(const WCHAR *asset)
{
    WCHAR markup[IMAGE_ASSET_NAME + 32];
    DocUnit text[ARRAYSIZE(markup) + 2];
    DocUnit newline = {L'\n', document->default_eol};
    int start = min(document->selection.anchor, document->selection.caret);
    int end = max(document->selection.anchor, document->selection.caret);
    int line = doc_line_at(document, start), count = 0, i;
    BOOL standalone = start == end && blank_source_line(line);
    int length = wsprintfW(markup, L"![Pasted image](assets/%s)", asset);
    int caret;
    if (standalone) {
        start = document->lines[line];
        end = doc_line_end(document, line);
        if (line > 0 && !blank_source_line(line - 1))
            text[count++] = newline;
    }
    for (i = 0; i < length; i++)
        text[count++] = (DocUnit){markup[i], 0};
    caret = start + count;
    if (standalone) {
        if (line + 1 == document->line_count || !blank_source_line(line + 1))
            text[count++] = newline;
        caret++;
    }
    return doc_replace_select(document, start, end, text, count, (Selection){caret, caret});
}

void source_paste_image(void)
{
    Image image = {0};
    WCHAR filename[MAX_PATH], asset[IMAGE_ASSET_NAME];
    DWORD error;
    if (presentation == EDITOR_READER)
        return;
    if (!image_clipboard(owner, &image, &error)) {
        MessageBoxW(owner, error == ERROR_INVALID_DATA ?
                    L"The clipboard bitmap could not be read. It may use an unsupported format or exceed the image size limit." :
                    L"The clipboard could not be opened.", L"Rhapsody", MB_OK | MB_ICONWARNING);
        return;
    }
    if (!*path && !save(FALSE))
        goto done;
    if (!image_save_asset(path, &image, filename, asset, &error)) {
        file_error(TRUE, L"pasted PNG in the document's assets folder", error, 0);
        goto done;
    }
    if (insert_image_link(asset)) {
        editor_refresh(editor);
    } else {
        DeleteFileW(filename);
        MessageBoxW(owner, L"The image link could not fit in the document.", L"Rhapsody", MB_OK | MB_ICONWARNING);
    }
done:
    image_dispose(&image);
}

BOOL source_can_close(void)
{
    int answer;
    if (!document || !doc_modified(document))
        return TRUE;
    answer = MessageBoxW(owner, L"Save changes to the current document?", L"Rhapsody",
                         MB_YESNOCANCEL | MB_ICONQUESTION);
    return answer == IDNO || (answer == IDYES && save(FALSE));
}

void source_open_path(const WCHAR *filename)
{
    WCHAR full[MAX_PATH];
    DWORD error, bad_byte, size = GetFullPathNameW(filename, ARRAYSIZE(full), full, NULL);
    if (!size || size >= ARRAYSIZE(full)) {
        file_error(FALSE, filename, ERROR_FILENAME_EXCED_RANGE, 0);
        return;
    }
    if (!source_can_close())
        return;
    if (!doc_open(document, full, &error, &bad_byte)) {
        file_error(FALSE, full, error, bad_byte);
        return;
    }
    lstrcpyW(path, full);
    editor_document_path(editor, path);
    dialect = load_dialect(path);
    remember_file(path);
    editor_reset(editor);
    set_presentation();
    SetFocus(editor);
}

void source_open_argument(const WCHAR *argument)
{
    WCHAR filename[MAX_PATH];
    int length;
    while (*argument == L' ' || *argument == L'\t')
        argument++;
    if (!*argument)
        return;
    length = lstrlenW(argument);
    while (length && (argument[length - 1] == L' ' || argument[length - 1] == L'\t'))
        length--;
    if (length > 1 && *argument == L'"' && argument[length - 1] == L'"') {
        argument++;
        length -= 2;
    }
    if (length >= MAX_PATH) {
        MessageBoxW(owner, L"The document path is too long.", L"Rhapsody", MB_OK | MB_ICONERROR);
        return;
    }
    if (length) {
        CopyMemory(filename, argument, (size_t)length * sizeof(WCHAR));
        filename[length] = 0;
        source_open_path(filename);
    }
}

static void new_document(void)
{
    Document *fresh;
    if (!source_can_close())
        return;
    fresh = malloc(sizeof(*fresh));
    if (!fresh || !doc_init(fresh)) {
        free(fresh);
        MessageBoxW(owner, L"Could not start a new document.", L"Rhapsody", MB_OK | MB_ICONERROR);
        return;
    }
    doc_dispose(document);
    *document = *fresh;
    free(fresh);
    path[0] = 0;
    editor_document_path(editor, path);
    dialect = default_dialect;
    editor_reset(editor);
    set_presentation();
    SetFocus(editor);
}

static void show_search(BOOL replace)
{
    if (find_dialog) {
        if (replacing == replace) {
            SetActiveWindow(find_dialog);
            return;
        }
        SendMessageW(find_dialog, WM_CLOSE, 0, 0);
    }
    ZeroMemory(&find_request, sizeof(find_request));
    find_request.lStructSize = sizeof(find_request);
    find_request.hwndOwner = owner;
    find_request.Flags = find_flags;
    find_request.lpstrFindWhat = find_text;
    find_request.wFindWhatLen = ARRAYSIZE(find_text);
    find_request.lpstrReplaceWith = replace_text;
    find_request.wReplaceWithLen = ARRAYSIZE(replace_text);
    replacing = replace;
    find_dialog = replace ? ReplaceTextW(&find_request) : FindTextW(&find_request);
    if (!find_dialog)
        MessageBoxW(owner, L"Windows could not open the search dialog.", L"Rhapsody", MB_OK | MB_ICONERROR);
}

static Search current_query(void)
{
    return (Search){find_text, lstrlenW(find_text), (find_flags & FR_MATCHCASE) != 0,
                    (find_flags & FR_WHOLEWORD) != 0};
}

static void find_next(BOOL forward)
{
    Search query = current_query();
    int where;
    if (!query.length) {
        if (!find_dialog)
            show_search(FALSE);
        return;
    }
    where = search_next(document, &query, forward);
    if (where < 0)
        MessageBoxW(find_dialog ? find_dialog : owner, L"Text not found.", L"Rhapsody", MB_OK | MB_ICONINFORMATION);
    else
        editor_select(editor, where, where + query.length);
}

static void replace_match(BOOL all)
{
    Search query = current_query();
    Selection selection = document->selection;
    int start = min(selection.anchor, selection.caret), end = max(selection.anchor, selection.caret);
    DocUnit *replacement;
    int count, hits;
    BOOL result = TRUE;
    WCHAR message[72];
    if (presentation == EDITOR_READER || !query.length)
        return;
    if (!doc_from_utf16(replace_text, lstrlenW(replace_text), document->default_eol, &replacement, &count))
        return;
    if (all) {
        hits = search_replace_all(document, &query, replacement, count);
        if (hits >= 0) {
            editor_refresh(editor);
            wsprintfW(message, hits == 1 ? L"%d replacement." : L"%d replacements.", hits);
            MessageBoxW(find_dialog, message, L"Rhapsody", MB_OK | MB_ICONINFORMATION);
        } else {
            result = FALSE;
        }
    } else {
        if (end - start == query.length && search_matches(document, &query, start)) {
            result = doc_replace(document, start, end, replacement, count, EDIT_ATOMIC);
            if (result)
                editor_refresh(editor);
        }
        if (result)
            find_next(TRUE);
    }
    free(replacement);
    if (!result)
        MessageBoxW(find_dialog, L"The replacement could not fit in memory or exceeds the document size limit.",
                    L"Rhapsody", MB_OK | MB_ICONERROR);
}

BOOL source_dialog_message(MSG *message)
{
    return find_dialog && IsDialogMessageW(find_dialog, message);
}

BOOL source_find_message(UINT message, LPARAM data)
{
    const FINDREPLACEW *request = (const FINDREPLACEW *)data;
    if (!find_message || message != find_message || request != &find_request)
        return FALSE;
    find_flags = request->Flags & (FR_DOWN | FR_MATCHCASE | FR_WHOLEWORD);
    if (request->Flags & FR_DIALOGTERM)
        find_dialog = NULL;
    else if (request->Flags & FR_REPLACEALL)
        replace_match(TRUE);
    else if (request->Flags & FR_REPLACE)
        replace_match(FALSE);
    else if (request->Flags & FR_FINDNEXT)
        find_next((find_flags & FR_DOWN) != 0);
    return TRUE;
}

BOOL source_command(UINT command)
{
    WCHAR filename[MAX_PATH] = {0};
    if (command >= IDM_RECENT_FIRST && command < IDM_RECENT_FIRST + RECENT_COUNT) {
        const WCHAR *item = recent[command - IDM_RECENT_FIRST];
        if (*item)
            source_open_path(item);
        return TRUE;
    }
    if (command >= IDM_HEADING_1 && command <= IDM_LINK) {
        unsigned long long before = document->revision;
        if (presentation == EDITOR_READER)
            return TRUE;
        if (format_apply(document, (FormatCommand)(command - IDM_HEADING_1), dialect)) {
            if (document->revision != before)
                editor_refresh(editor);
            SetFocus(editor);
        } else {
            MessageBoxW(owner, L"The formatting change could not fit in memory or exceeds the document size limit.",
                        L"Rhapsody", MB_OK | MB_ICONWARNING);
        }
        return TRUE;
    }
    switch (command) {
    case IDM_NEW:
        new_document();
        return TRUE;
    case IDM_OPEN:
        if (choose_file(FALSE, filename))
            source_open_path(filename);
        return TRUE;
    case IDM_SAVE:
    case IDM_SAVE_AS:
        save(command == IDM_SAVE_AS);
        return TRUE;
    case IDM_EXPORT_HTML:
    case IDM_EXPORT_HTML_ASSETS:
    case IDM_EXPORT_PDF:
        export_document(command);
        return TRUE;
    case IDM_PRINT:
        print_document(owner, document, dialect, path, *path ? base_name(path) : L"Untitled");
        return TRUE;
    case IDM_UNDO:
    case IDM_REDO:
        if (presentation != EDITOR_READER && doc_undo(document, command == IDM_REDO))
            editor_refresh(editor);
        return TRUE;
    case IDM_CUT: SendMessageW(editor, WM_CUT, 0, 0); return TRUE;
    case IDM_COPY: SendMessageW(editor, WM_COPY, 0, 0); return TRUE;
    case IDM_PASTE: SendMessageW(editor, WM_PASTE, 0, 0); return TRUE;
    case IDM_DELETE: SendMessageW(editor, WM_CLEAR, 0, 0); return TRUE;
    case IDM_SELECT_ALL:
        editor_select(editor, 0, doc_length(document));
        return TRUE;
    case IDM_FIND:
    case IDM_REPLACE:
        if (command == IDM_FIND || presentation != EDITOR_READER)
            show_search(command == IDM_REPLACE);
        return TRUE;
    case IDM_FIND_NEXT:
    case IDM_FIND_PREVIOUS:
        find_next(command == IDM_FIND_NEXT);
        return TRUE;
    case IDM_WRAP:
        wrap = !wrap;
        CheckMenuItem(GetMenu(owner), IDM_WRAP, MF_BYCOMMAND | (wrap ? MF_CHECKED : MF_UNCHECKED));
        editor_wrap(editor, wrap);
        return TRUE;
    case IDM_TYPEWRITER:
    case IDM_FOCUS_MODE: {
        BOOL *mode = command == IDM_TYPEWRITER ? &typewriter : &focus_mode;
        *mode = !*mode;
        CheckMenuItem(GetMenu(owner), command, MF_BYCOMMAND | (*mode ? MF_CHECKED : MF_UNCHECKED));
        editor_modes(editor, typewriter, focus_mode);
        return TRUE;
    }
    case IDM_SOURCE:
    case IDM_RENDERED:
    case IDM_READER:
        presentation = command == IDM_SOURCE ? EDITOR_SOURCE :
                       command == IDM_RENDERED ? EDITOR_RENDERED : EDITOR_READER;
        set_presentation();
        return TRUE;
    case IDM_COMMONMARK:
    case IDM_GFM:
    case IDM_PANDOC:
        dialect = (MarkdownDialect)(command - IDM_COMMONMARK);
        remember_dialect();
        set_presentation();
        return TRUE;
    }
    return FALSE;
}
