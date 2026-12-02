#include "document.h"
#include "file.h"
#include <stdlib.h>

BOOL doc_load_units(Document *doc, DocUnit *units, int count);

static BOOL decode_scalar(const BYTE *data, DWORD size, DWORD *index, DWORD *scalar)
{
    DWORD value = data[(*index)++], minimum;
    unsigned followers;
    if (value < 0x80) {
        *scalar = value;
        return TRUE;
    }
    if (value >= 0xc2 && value <= 0xdf) {
        followers = 1;
        minimum = 0x80;
        value &= 0x1f;
    } else if (value >= 0xe0 && value <= 0xef) {
        followers = 2;
        minimum = 0x800;
        value &= 0x0f;
    } else if (value >= 0xf0 && value <= 0xf4) {
        followers = 3;
        minimum = 0x10000;
        value &= 7;
    } else {
        return FALSE;
    }
    if (size - *index < followers)
        return FALSE;
    while (followers--) {
        BYTE extra = data[(*index)++];
        if ((extra & 0xc0) != 0x80)
            return FALSE;
        value = (value << 6) | (extra & 0x3f);
    }
    if (value < minimum || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff))
        return FALSE;
    *scalar = value;
    return TRUE;
}

static BOOL decode(Document *doc, const BYTE *data, DWORD size, DWORD *error, DWORD *bad_byte)
{
    DWORD index = 0;
    int count = 0, totals[4] = {0}, order[4] = {0}, seen = 0, i;
    DocUnit *units;
    BOOL result = FALSE;
    doc->bom = size >= 3 && data[0] == 0xef && data[1] == 0xbb && data[2] == 0xbf;
    if (doc->bom)
        index = 3;
    units = size > index ? malloc((size_t)min(size - index, DOC_LIMIT) * sizeof(*units)) : NULL;
    if (size > index && !units) {
        *error = ERROR_NOT_ENOUGH_MEMORY;
        return FALSE;
    }
    while (index < size) {
        DWORD start = index, scalar;
        BYTE kind = 0;
        if (!decode_scalar(data, size, &index, &scalar)) {
            *error = ERROR_NO_UNICODE_TRANSLATION;
            *bad_byte = start;
            goto done;
        }
        if (count == DOC_LIMIT || (scalar > 0xffff && count == DOC_LIMIT - 1)) {
            *error = ERROR_FILE_TOO_LARGE;
            goto done;
        }
        if (scalar == '\r' || scalar == '\n') {
            if (scalar == '\r' && index < size && data[index] == '\n') {
                index++;
                kind = EOL_CRLF;
            } else {
                kind = scalar == '\r' ? EOL_CR : EOL_LF;
            }
            if (!totals[kind]++)
                order[seen++] = kind;
            scalar = '\n';
        } else if (scalar > 0xffff) {
            scalar -= 0x10000;
            units[count++] = (DocUnit){(WCHAR)(0xd800 | (scalar >> 10)), 0};
            scalar = 0xdc00 | (scalar & 0x3ff);
        }
        units[count++] = (DocUnit){(WCHAR)scalar, kind};
    }
    if (seen) {
        doc->default_eol = (BYTE)order[0];
        for (i = 1; i < seen; i++)
            if (totals[order[i]] > totals[doc->default_eol])
                doc->default_eol = (BYTE)order[i];
    }
    if (count && count < (int)min(size - (doc->bom ? 3 : 0), DOC_LIMIT)) {
        DocUnit *smaller = realloc(units, (size_t)count * sizeof(*units));
        if (smaller)
            units = smaller;
    }
    result = doc_load_units(doc, units, count);
    if (result)
        units = NULL;
    else
        *error = ERROR_NOT_ENOUGH_MEMORY;
done:
    free(units);
    return result;
}

BOOL doc_open(Document *doc, const WCHAR *path, DWORD *error, DWORD *bad_byte)
{
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                              FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    DWORD size, consumed = 0, read;
    LARGE_INTEGER size64;
    BYTE *data = NULL;
    Document *loaded = NULL;
    BOOL success = FALSE;

    *error = ERROR_SUCCESS;
    *bad_byte = 0;
    if (file == INVALID_HANDLE_VALUE) {
        *error = GetLastError();
        return FALSE;
    }
    if (!GetFileSizeEx(file, &size64)) {
        *error = GetLastError();
        goto done;
    }
    if (size64.QuadPart > 3LL * DOC_LIMIT + 3) {
        *error = ERROR_FILE_TOO_LARGE;
        goto done;
    }
    size = (DWORD)size64.QuadPart;
    data = size ? malloc(size) : NULL;
    loaded = malloc(sizeof(*loaded));
    if ((size && !data) || !loaded || !doc_init(loaded)) {
        free(loaded);
        loaded = NULL;
        *error = ERROR_NOT_ENOUGH_MEMORY;
        goto done;
    }
    while (consumed < size) {
        if (!ReadFile(file, data + consumed, size - consumed, &read, NULL)) {
            *error = GetLastError();
            goto done;
        }
        if (!read) {
            *error = ERROR_HANDLE_EOF;
            goto done;
        }
        consumed += read;
    }
    success = decode(loaded, data, size, error, bad_byte);
    if (success) {
        doc_dispose(doc);
        *doc = *loaded;
    } else {
        doc_dispose(loaded);
    }
    free(loaded);
    loaded = NULL;
done:
    if (loaded) {
        doc_dispose(loaded);
        free(loaded);
    }
    free(data);
    CloseHandle(file);
    return success;
}

DWORD utf8_encode_scalar(BYTE *out, DWORD scalar)
{
    if (scalar < 0x80) {
        out[0] = (BYTE)scalar;
        return 1;
    }
    if (scalar < 0x800) {
        out[0] = (BYTE)(0xc0 | (scalar >> 6));
        out[1] = (BYTE)(0x80 | (scalar & 0x3f));
        return 2;
    }
    if (scalar < 0x10000) {
        out[0] = (BYTE)(0xe0 | (scalar >> 12));
        out[1] = (BYTE)(0x80 | ((scalar >> 6) & 0x3f));
        out[2] = (BYTE)(0x80 | (scalar & 0x3f));
        return 3;
    }
    out[0] = (BYTE)(0xf0 | (scalar >> 18));
    out[1] = (BYTE)(0x80 | ((scalar >> 12) & 0x3f));
    out[2] = (BYTE)(0x80 | ((scalar >> 6) & 0x3f));
    out[3] = (BYTE)(0x80 | (scalar & 0x3f));
    return 4;
}

static BOOL write_bytes(HANDLE file, const BYTE *data, DWORD size)
{
    DWORD written;
    while (size) {
        if (!WriteFile(file, data, size, &written, NULL))
            return FALSE;
        if (!written) {
            SetLastError(ERROR_WRITE_FAULT);
            return FALSE;
        }
        data += written;
        size -= written;
    }
    return TRUE;
}

static BOOL write_document(const Document *doc, HANDLE file)
{
    BYTE buffer[8192] = {0xef, 0xbb, 0xbf};
    DWORD size = doc->bom ? 3 : 0;
    int i, length = doc_length(doc);
    for (i = 0; i < length; i++) {
        DocUnit unit = doc_unit(doc, i);
        DWORD scalar = unit.ch;
        if (size > sizeof(buffer) - 4) {
            if (!write_bytes(file, buffer, size))
                return FALSE;
            size = 0;
        }
        if (scalar == '\n') {
            if (unit.eol != EOL_LF)
                buffer[size++] = '\r';
            if (unit.eol != EOL_CR)
                buffer[size++] = '\n';
            continue;
        }
        if (scalar >= 0xd800 && scalar <= 0xdbff) {
            DWORD low = i + 1 < length ? doc_unit(doc, i + 1).ch : 0;
            if (low < 0xdc00 || low > 0xdfff) {
                SetLastError(ERROR_NO_UNICODE_TRANSLATION);
                return FALSE;
            }
            i++;
            scalar = 0x10000 + ((scalar - 0xd800) << 10) + (low - 0xdc00);
        } else if (scalar >= 0xdc00 && scalar <= 0xdfff) {
            SetLastError(ERROR_NO_UNICODE_TRANSLATION);
            return FALSE;
        }
        size += utf8_encode_scalar(buffer + size, scalar);
    }
    return write_bytes(file, buffer, size);
}

HANDLE file_begin_replace(const WCHAR *path, WCHAR *temporary)
{
    static DWORD sequence;
    WCHAR *name;
    DWORD length = GetFullPathNameW(path, MAX_PATH, temporary, &name);
    int attempt;
    if (!length || length >= MAX_PATH || !name || name - temporary > MAX_PATH - 26) {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return INVALID_HANDLE_VALUE;
    }
    for (attempt = 0; attempt < 32; attempt++) {
        HANDLE file;
        wsprintfW(name, L"~rhp%08lX%08lX.tmp", GetCurrentProcessId(), GetTickCount() + sequence++);
        file = CreateFileW(temporary, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, NULL);
        if (file != INVALID_HANDLE_VALUE || GetLastError() != ERROR_FILE_EXISTS)
            return file;
    }
    return INVALID_HANDLE_VALUE;
}

BOOL file_finish_replace(HANDLE file, const WCHAR *temporary, const WCHAR *path, BOOL ready, DWORD *error)
{
    if (ready && !FlushFileBuffers(file)) {
        *error = GetLastError();
        ready = FALSE;
    }
    if (!CloseHandle(file) && ready) {
        ready = FALSE;
        *error = GetLastError();
    }
    if (ready && MoveFileExW(temporary, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return TRUE;
    if (ready)
        *error = GetLastError();
    DeleteFileW(temporary);
    return FALSE;
}

BOOL doc_save(Document *doc, const WCHAR *path, DWORD *error)
{
    WCHAR temporary[MAX_PATH];
    HANDLE file = file_begin_replace(path, temporary);
    BOOL written;
    if (file == INVALID_HANDLE_VALUE) {
        *error = GetLastError();
        return FALSE;
    }
    written = write_document(doc, file);
    *error = written ? ERROR_SUCCESS : GetLastError();
    if (!file_finish_replace(file, temporary, path, written, error))
        return FALSE;
    doc_mark_saved(doc);
    return TRUE;
}
