#include "image.h"
#include <stdlib.h>
#include <string.h>

#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_GIF
#define STBI_ONLY_BMP
#define STBI_NO_STDIO
#define STBI_NO_SIMD
#define STBI_NO_THREAD_LOCALS
#define STBI_MAX_DIMENSIONS IMAGE_MAX_DIMENSION
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include "../../third_party/stb/stb_image.h"

#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../../third_party/stb/stb_image_write.h"

BOOL image_dimensions(int width, int height)
{
    return width > 0 && height > 0 && width <= IMAGE_MAX_DIMENSION && height <= IMAGE_MAX_DIMENSION &&
           width <= IMAGE_MAX_PIXELS / height;
}

void image_dispose(Image *image)
{
    stbi_image_free(image->rgba);
    *image = (Image){0};
}

static BOOL supported_header(const BYTE *bytes)
{
    static const BYTE png[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    return !memcmp(bytes, png, sizeof(png)) ||
           (bytes[0] == 0xff && bytes[1] == 0xd8) ||
           (bytes[0] == 'B' && bytes[1] == 'M') ||
           !memcmp(bytes, "GIF87a", 6) || !memcmp(bytes, "GIF89a", 6);
}

BOOL image_decode_file(const WCHAR *path, Image *image)
{
    LARGE_INTEGER size;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                              FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    BYTE *data = NULL;
    BOOL ok = FALSE;
    int width, height, channels;
    DWORD read, used = 0, length;
    BYTE header[8];
    if (file == INVALID_HANDLE_VALUE)
        return FALSE;
    if ((GetFileType(file) & ~FILE_TYPE_REMOTE) != FILE_TYPE_DISK || !GetFileSizeEx(file, &size) ||
        size.QuadPart < (LONGLONG)sizeof(header) || size.QuadPart > IMAGE_FILE_LIMIT)
        goto done;
    if (!ReadFile(file, header, sizeof(header), &used, NULL) || used != sizeof(header) || !supported_header(header))
        goto done;
    length = (DWORD)size.QuadPart;
    data = malloc(length);
    if (!data)
        goto done;
    memcpy(data, header, sizeof(header));
    while (used < length) {
        if (!ReadFile(file, data + used, length - used, &read, NULL) || !read)
            goto done;
        used += read;
    }
    if (stbi_info_from_memory(data, length, &width, &height, &channels) && image_dimensions(width, height)) {
        BYTE *pixels = stbi_load_from_memory(data, length, &width, &height, &channels, STBI_rgb_alpha);
        if (pixels && image_dimensions(width, height)) {
            *image = (Image){width, height, pixels};
            ok = TRUE;
        } else {
            stbi_image_free(pixels);
        }
    }
done:
    free(data);
    CloseHandle(file);
    return ok;
}

typedef struct {
    HANDLE file;
    DWORD error;
} PngOutput;

BYTE *image_png_bytes(const Image *image, int *length)
{
    if (!image->rgba || !image_dimensions(image->width, image->height))
        return NULL;
    return stbi_write_png_to_mem(image->rgba, image->width * 4, image->width, image->height, 4, length);
}

static void write_png_bytes(void *context, void *data, int size)
{
    PngOutput *output = context;
    const BYTE *bytes = data;
    DWORD written;
    while (size > 0 && !output->error) {
        if (!WriteFile(output->file, bytes, size, &written, NULL))
            output->error = GetLastError();
        else if (!written)
            output->error = ERROR_WRITE_FAULT;
        else {
            bytes += written;
            size -= written;
        }
    }
}

BOOL image_write_png(HANDLE file, const Image *image, DWORD *error)
{
    PngOutput output = {file, ERROR_SUCCESS};
    if (!image->rgba || !image_dimensions(image->width, image->height)) {
        *error = ERROR_INVALID_DATA;
        return FALSE;
    }
    if (!stbi_write_png_to_func(write_png_bytes, &output, image->width, image->height, 4,
                                image->rgba, image->width * 4) && !output.error)
        output.error = ERROR_NOT_ENOUGH_MEMORY;
    *error = output.error;
    return !output.error;
}
