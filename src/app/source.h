#ifndef RHAPSODY_SOURCE_H
#define RHAPSODY_SOURCE_H

#include "../editor/editor.h"

BOOL source_attach(HWND frame, HWND editor, HWND status, Document *doc);
void source_update(void);
BOOL source_command(UINT command);
BOOL source_can_close(void);
BOOL source_dialog_message(MSG *message);
BOOL source_find_message(UINT message, LPARAM data);
void source_open_argument(const WCHAR *argument);
void source_open_path(const WCHAR *filename);
DWORD source_tree_path_change(const WCHAR *old_path, const WCHAR *new_path, BOOL commit);
void source_paste_image(void);

#endif
