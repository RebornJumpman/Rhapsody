#ifndef RHAPSODY_PRINT_H
#define RHAPSODY_PRINT_H

#include "../markdown/markdown.h"

void print_document(HWND owner, const Document *document, MarkdownDialect dialect,
                    const WCHAR *source, const WCHAR *title);

/* The DC is owned by the caller. Output is NULL for a printer queue. */
typedef enum { PRINT_OK, PRINT_FAILED, PRINT_EMPTY_RANGE } PrintResult;
PrintResult print_markdown(HDC dc, HWND owner, const Markdown *md, const WCHAR *source,
                           const WCHAR *title, const WCHAR *output, int first, int last);

#endif
