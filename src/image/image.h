#ifndef RHAPSODY_IMAGE_H
#define RHAPSODY_IMAGE_H

#include <windows.h>
#include <stddef.h>

enum {
    IMAGE_MAX_DIMENSION = 4096,
    IMAGE_MAX_PIXELS = 4 * 1024 * 1024,
    IMAGE_FILE_LIMIT = 24 * 1024 * 1024,
    IMAGE_ASSET_NAME = 48,
    IMAGE_CACHE_SLOTS = 24
};

typedef struct {
    int width, height;
    BYTE *rgba;
} Image;

typedef struct {
    int width, height, natural_width, natural_height;
    BYTE *bgra;
} ImageBitmap;

typedef struct {
    WCHAR path[MAX_PATH];
    ImageBitmap bitmap;
    unsigned used;
} ImageSlot;

typedef struct {
    WCHAR directory[MAX_PATH];
    ImageSlot slots[IMAGE_CACHE_SLOTS];
    unsigned clock;
    size_t bytes;
    COLORREF background;
    BOOL white_background;
} ImageCache;

BOOL image_dimensions(int width, int height);
void image_dispose(Image *image);
BOOL image_decode_file(const WCHAR *path, Image *image);
BOOL image_decode_dib(const void *packed, size_t size, Image *image);
BOOL image_clipboard(HWND owner, Image *image, DWORD *error);
BOOL image_write_png(HANDLE file, const Image *image, DWORD *error);
BYTE *image_png_bytes(const Image *image, int *length);
BOOL image_save_asset(const WCHAR *document, const Image *image, WCHAR *absolute, WCHAR *name, DWORD *error);
BOOL image_save_named_asset(const WCHAR *document, const Image *image, const WCHAR *prefix,
                            WCHAR *absolute, WCHAR *name, DWORD *error);
void image_document_directory(const WCHAR *document, WCHAR *directory);

BOOL image_path(const WCHAR *directory, const WCHAR *reference, int length, WCHAR *absolute);
BOOL image_cache_directory(ImageCache *cache, const WCHAR *document);
void image_cache_clear(ImageCache *cache);
const ImageBitmap *image_cache_get(ImageCache *cache, const WCHAR *reference, int length);

#endif
