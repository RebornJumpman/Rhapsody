#include "output.h"
#include "../document/file.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void output_error(Output *out, DWORD code)
{
    if (!out->error)
        out->error = code;
}

BOOL output_flush(Output *out)
{
    DWORD offset = 0;
    if (out->error)
        return FALSE;
    while (offset < out->used) {
        DWORD done;
        if (!WriteFile(out->file, out->bytes + offset, out->used - offset, &done, NULL)) {
            output_error(out, GetLastError());
            return FALSE;
        }
        if (!done) {
            output_error(out, ERROR_WRITE_FAULT);
            return FALSE;
        }
        offset += done;
    }
    out->offset += offset;
    out->used = 0;
    return TRUE;
}

BOOL output_write(Output *out, const void *data, DWORD size)
{
    const BYTE *bytes = data;
    if (out->error)
        return FALSE;
    if (size > MAXDWORD - output_position(out)) {
        output_error(out, ERROR_FILE_TOO_LARGE);
        return FALSE;
    }
    while (size) {
        DWORD count = min(size, (DWORD)sizeof(out->bytes) - out->used);
        if (!count) {
            if (!output_flush(out))
                return FALSE;
            continue;
        }
        memcpy(out->bytes + out->used, bytes, count);
        out->used += count;
        bytes += count;
        size -= count;
    }
    return TRUE;
}

DWORD output_position(const Output *out)
{
    return out->offset + out->used;
}

BOOL output_text(Output *out, const char *text)
{
    return output_write(out, text, strlen(text));
}

BOOL output_printf(Output *out, const char *format, ...)
{
    char text[256];
    int count;
    va_list args;
    va_start(args, format);
    count = _vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    if (count < 0 || count >= (int)sizeof(text)) {
        output_error(out, ERROR_INVALID_DATA);
        return FALSE;
    }
    return output_write(out, text, count);
}

DWORD output_character(const WCHAR *text, int count, int *offset)
{
    DWORD first = text[(*offset)++];
    if (first >= 0xd800 && first <= 0xdbff && *offset < count) {
        DWORD second = text[*offset];
        if (second >= 0xdc00 && second <= 0xdfff) {
            (*offset)++;
            return 0x10000 + ((first - 0xd800) << 10) + second - 0xdc00;
        }
    }
    return !first || (first >= 0xd800 && first <= 0xdfff) ? 0xfffd : first;
}

BOOL output_scalar(Output *out, DWORD scalar)
{
    BYTE utf8[4];
    DWORD size = utf8_encode_scalar(utf8, scalar);
    return output_write(out, utf8, size);
}

BOOL output_image(const Markdown *md, const MarkdownRun *run, const WCHAR *directory, Image *image)
{
    WCHAR path[MAX_PATH];
    return run->destination >= 0 && run->destination_length &&
           image_path(directory, md->strings + run->destination, run->destination_length, path) &&
           image_decode_file(path, image);
}
