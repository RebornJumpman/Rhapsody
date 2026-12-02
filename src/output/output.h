#ifndef RHAPSODY_OUTPUT_H
#define RHAPSODY_OUTPUT_H

#include "../markdown/markdown.h"
#include "../image/image.h"

typedef struct {
    HANDLE file;
    DWORD error;
    BYTE bytes[8192];
    DWORD offset, used;
} Output;

BOOL output_write(Output *out, const void *data, DWORD size);
BOOL output_text(Output *out, const char *text);
BOOL output_printf(Output *out, const char *format, ...);
BOOL output_flush(Output *out);
DWORD output_position(const Output *out);
void output_error(Output *out, DWORD code);
BOOL output_scalar(Output *out, DWORD scalar);
DWORD output_character(const WCHAR *text, int count, int *offset);
BOOL output_image(const Markdown *md, const MarkdownRun *run, const WCHAR *directory, Image *image);

BOOL export_html(const Markdown *md, const WCHAR *source, const WCHAR *target, BOOL embedded, DWORD *error);
int pdf_unencodable(const Markdown *md);
BOOL export_pdf(const Markdown *md, const WCHAR *source, const WCHAR *target, DWORD *error);

#endif
