#include "image.h"
#include <stdlib.h>
#include <string.h>

enum { CACHE_DIMENSION = 768, CACHE_BYTES = 6 * 1024 * 1024 };

static int hex(WCHAR ch)
{
    if (ch >= L'0' && ch <= L'9')
        return ch - L'0';
    ch |= 32;
    return ch >= L'a' && ch <= L'f' ? ch - L'a' + 10 : -1;
}

static int percent(const WCHAR *reference, int length, int index)
{
    int a, b;
    if (length - index < 3 || reference[index] != L'%')
        return -1;
    a = hex(reference[index + 1]);
    b = hex(reference[index + 2]);
    return a < 0 || b < 0 ? -1 : (a << 4) | b;
}

static BOOL decode_path(const WCHAR *reference, int length, WCHAR *decoded)
{
    int offset = 0, used = 0;
    while (offset < length) {
        int byte = percent(reference, length, offset);
        if (byte < 0) {
            if (used == MAX_PATH - 1 || !reference[offset])
                return FALSE;
            decoded[used++] = reference[offset++];
        } else {
            char bytes[MAX_PATH], checked[MAX_PATH];
            int count = 0, wide, encoded;
            do {
                if (!byte || count == MAX_PATH)
                    return FALSE;
                bytes[count++] = (char)byte;
                offset += 3;
                byte = percent(reference, length, offset);
            } while (byte >= 0);
            wide = MultiByteToWideChar(CP_UTF8, 0, bytes, count, decoded + used, MAX_PATH - 1 - used);
            if (!wide || wide >= MAX_PATH - used)
                return FALSE;
            encoded = WideCharToMultiByte(CP_UTF8, 0, decoded + used, wide, checked, sizeof(checked), NULL, NULL);
            if (encoded != count || memcmp(bytes, checked, count))
                return FALSE;
            used += wide;
        }
    }
    decoded[used] = 0;
    return used > 0;
}

static BOOL drive_letter(WCHAR ch)
{
    ch |= 32;
    return ch >= L'a' && ch <= L'z';
}

static BOOL reserved_component(const WCHAR *text, int length)
{
    WCHAR name[5];
    int used = 0;
    while (used < length && text[used] != L'.')
        used++;
    while (used && text[used - 1] == L' ')
        used--;
    if (used > 4)
        return FALSE;
    memcpy(name, text, (size_t)used * sizeof(WCHAR));
    name[used] = 0;
    if (used == 3)
        return !lstrcmpiW(name, L"CON") || !lstrcmpiW(name, L"PRN") ||
               !lstrcmpiW(name, L"AUX") || !lstrcmpiW(name, L"NUL");
    if (used == 4 && ((name[3] >= L'0' && name[3] <= L'9') ||
                     name[3] == 0xb9 || name[3] == 0xb2 || name[3] == 0xb3)) {
        name[3] = 0;
        return !lstrcmpiW(name, L"COM") || !lstrcmpiW(name, L"LPT");
    }
    return FALSE;
}

static BOOL drive_path(const WCHAR *path, int length)
{
    return length >= 3 && drive_letter(path[0]) && path[1] == L':' && path[2] == L'\\';
}

static int share_root_length(const WCHAR *path)
{
    int server_end = 2, share_end;
    if (path[0] != L'\\' || path[1] != L'\\' || path[2] == L'.' || path[2] == L'?')
        return 0;
    while (path[server_end] && path[server_end] != L'\\')
        server_end++;
    if (server_end == 2 || !path[server_end])
        return 0;
    share_end = server_end + 1;
    while (path[share_end] && path[share_end] != L'\\')
        share_end++;
    return share_end > server_end + 1 && path[share_end] ? share_end : 0;
}

BOOL image_path(const WCHAR *directory, const WCHAR *reference, int length, WCHAR *absolute)
{
    WCHAR name[MAX_PATH], candidate[MAX_PATH], root[4];
    int i, part;
    BOOL drive;
    DWORD resolved;
    UINT type;
    if (length <= 0 || !decode_path(reference, length, name))
        return FALSE;
    for (i = 0; name[i]; i++)
        if (name[i] == L'/')
            name[i] = L'\\';
    drive = drive_path(name, i);
    if (!drive && (name[0] == L'\\' || !*directory))
        return FALSE;
    part = drive ? 3 : 0;
    for (i = part; name[i]; i++) {
        WCHAR ch = name[i];
        if (ch < 32 || ch == L':' || ch == L'<' || ch == L'>' || ch == L'"' ||
            ch == L'?' || ch == L'*' || ch == L'|')
            return FALSE;
        if (ch == L'\\') {
            if (reserved_component(name + part, i - part))
                return FALSE;
            part = i + 1;
        }
    }
    if (part == i || reserved_component(name + part, i - part))
        return FALSE;
    if (drive) {
        lstrcpyW(candidate, name);
    } else {
        int base = lstrlenW(directory);
        if (base + i >= MAX_PATH)
            return FALSE;
        lstrcpyW(candidate, directory);
        lstrcatW(candidate, name);
    }
    resolved = GetFullPathNameW(candidate, MAX_PATH, absolute, NULL);
    if (resolved < 3 || resolved >= MAX_PATH)
        return FALSE;
    if (!drive) {
        int share = share_root_length(directory);
        if (share)
            return share_root_length(absolute) == share &&
                   CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE, directory, share,
                                  absolute, share) == CSTR_EQUAL;
        return drive_path(directory, lstrlenW(directory)) && drive_path(absolute, resolved) &&
               (directory[0] | 32) == (absolute[0] | 32);
    }
    if (!drive_path(absolute, resolved))
        return FALSE;
    root[0] = absolute[0];
    root[1] = L':';
    root[2] = L'\\';
    root[3] = 0;
    type = GetDriveTypeW(root);
    return type == DRIVE_FIXED || type == DRIVE_REMOVABLE || type == DRIVE_CDROM || type == DRIVE_RAMDISK;
}

static void evict(ImageCache *cache, ImageSlot *slot)
{
    if (slot->bitmap.bgra) {
        cache->bytes -= (size_t)slot->bitmap.width * slot->bitmap.height * 4;
        free(slot->bitmap.bgra);
    }
    *slot = (ImageSlot){0};
}

void image_cache_clear(ImageCache *cache)
{
    int i;
    for (i = 0; i < IMAGE_CACHE_SLOTS; i++)
        if (cache->slots[i].used)
            evict(cache, &cache->slots[i]);
    cache->clock = 0;
}

void image_document_directory(const WCHAR *document, WCHAR *directory)
{
    WCHAR *name;
    directory[0] = 0;
    if (*document) {
        DWORD length = GetFullPathNameW(document, MAX_PATH, directory, &name);
        if (length && length < MAX_PATH && name)
            *name = 0;
        else
            directory[0] = 0;
    }
}

BOOL image_cache_directory(ImageCache *cache, const WCHAR *document)
{
    WCHAR directory[MAX_PATH];
    image_document_directory(document, directory);
    if (!lstrcmpiW(cache->directory, directory))
        return FALSE;
    image_cache_clear(cache);
    lstrcpyW(cache->directory, directory);
    return TRUE;
}

static ImageSlot *oldest(ImageCache *cache, const ImageSlot *except)
{
    ImageSlot *result = NULL;
    int i;
    for (i = 0; i < IMAGE_CACHE_SLOTS; i++) {
        ImageSlot *slot = &cache->slots[i];
        if (slot == except)
            continue;
        if (!result || slot->used < result->used)
            result = slot;
    }
    return result;
}

static BOOL make_bitmap(const Image *image, COLORREF background, ImageBitmap *bitmap)
{
    int width = image->width, height = image->height, x, y;
    BYTE *pixels, *target;
    if (max(width, height) > CACHE_DIMENSION) {
        if (width > height) {
            height = max(1, MulDiv(height, CACHE_DIMENSION, width));
            width = CACHE_DIMENSION;
        } else {
            width = max(1, MulDiv(width, CACHE_DIMENSION, height));
            height = CACHE_DIMENSION;
        }
    }
    pixels = malloc((size_t)width * height * 4);
    if (!pixels)
        return FALSE;
    target = pixels;
    for (y = 0; y < height; y++) {
        const BYTE *row = image->rgba + (size_t)(y * image->height / height) * image->width * 4;
        for (x = 0; x < width; x++, target += 4) {
            const BYTE *pixel = row + (x * image->width / width) * 4;
            unsigned alpha = pixel[3], back = 255 - alpha;
            target[0] = (BYTE)((pixel[2] * alpha + GetBValue(background) * back + 127) / 255);
            target[1] = (BYTE)((pixel[1] * alpha + GetGValue(background) * back + 127) / 255);
            target[2] = (BYTE)((pixel[0] * alpha + GetRValue(background) * back + 127) / 255);
            target[3] = 0;
        }
    }
    *bitmap = (ImageBitmap){width, height, image->width, image->height, pixels};
    return TRUE;
}

const ImageBitmap *image_cache_get(ImageCache *cache, const WCHAR *reference, int length)
{
    WCHAR absolute[MAX_PATH];
    COLORREF background = cache->white_background ? RGB(255, 255, 255) : GetSysColor(COLOR_WINDOW);
    ImageSlot *slot;
    Image image = {0};
    int i;
    if (length <= 0 || length >= MAX_PATH)
        return NULL;
    if (cache->background != background || cache->clock == 0xffffffffu) {
        image_cache_clear(cache);
        cache->background = background;
    }
    for (i = 0; i < IMAGE_CACHE_SLOTS; i++) {
        slot = &cache->slots[i];
        if (slot->used && lstrlenW(slot->path) == length && !memcmp(slot->path, reference, length * sizeof(WCHAR))) {
            slot->used = ++cache->clock;
            return slot->bitmap.bgra ? &slot->bitmap : NULL;
        }
    }
    slot = oldest(cache, NULL);
    evict(cache, slot);
    memcpy(slot->path, reference, length * sizeof(WCHAR));
    slot->used = ++cache->clock;
    if (image_path(cache->directory, reference, length, absolute) && image_decode_file(absolute, &image)) {
        if (make_bitmap(&image, background, &slot->bitmap)) {
            cache->bytes += (size_t)slot->bitmap.width * slot->bitmap.height * 4;
            while (cache->bytes > CACHE_BYTES)
                evict(cache, oldest(cache, slot));
        }
        image_dispose(&image);
    }
    return slot->bitmap.bgra ? &slot->bitmap : NULL;
}
