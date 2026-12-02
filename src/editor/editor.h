#ifndef RHAPSODY_EDITOR_H
#define RHAPSODY_EDITOR_H

#include "../document/document.h"
#include "../markdown/markdown.h"

#define WM_EDITOR_CHANGED (WM_APP + 1)
#define WM_EDITOR_PASTE_IMAGE (WM_APP + 3)

typedef enum { EDITOR_SOURCE, EDITOR_RENDERED, EDITOR_READER } EditorView;
enum { EDITOR_ZOOM_MIN = 50, EDITOR_ZOOM_MAX = 250 };

BOOL editor_register(HINSTANCE instance);
HWND editor_create(HWND parent, HINSTANCE instance, Document *doc, UINT dpi);
void editor_set_dpi(HWND window, UINT dpi);
void editor_zoom(HWND window, int direction);
int editor_zoom_level(HWND window);
void editor_reset(HWND window);
BOOL editor_document_path(HWND window, const WCHAR *path);
void editor_select(HWND window, int anchor, int caret);
void editor_refresh(HWND window);
void editor_wrap(HWND window, BOOL wrap);
void editor_markdown(HWND window, EditorView view, MarkdownDialect dialect);
void editor_modes(HWND window, BOOL typewriter, BOOL focus_mode);
BOOL editor_markdown_timing(HWND window, DWORD *parse_us, DWORD *layout_us);

#endif
