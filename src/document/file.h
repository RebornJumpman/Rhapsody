#ifndef RHAPSODY_FILE_H
#define RHAPSODY_FILE_H

#include <windows.h>

DWORD utf8_encode_scalar(BYTE *out, DWORD scalar);
HANDLE file_begin_replace(const WCHAR *path, WCHAR *temporary);
BOOL file_finish_replace(HANDLE file, const WCHAR *temporary, const WCHAR *path, BOOL ready, DWORD *error);

#endif
