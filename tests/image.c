#include "../src/image/image.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

static void put(BYTE *bytes, DWORD value)
{
    int i;
    for (i = 0; i < 4; i++)
        bytes[i] = (BYTE)(value >> (8 * i));
}

static void dib_header(BYTE *bytes, DWORD size, int width, int height, int bits, DWORD kind)
{
    put(bytes, size);
    put(bytes + 4, width);
    put(bytes + 8, height);
    put(bytes + 12, 1 | ((DWORD)bits << 16));
    put(bytes + 16, kind);
}

static void test_dib(void)
{
    static const BYTE rgb[] = {
        255, 0, 0, 255, 0, 255, 0, 255,
        0, 0, 255, 255, 255, 255, 255, 255
    };
    BYTE dib[124 + 16] = {0};
    Image image = {0};
    dib_header(dib, 40, 2, 2, 24, BI_RGB);
    dib[40] = 255;
    dib[43] = dib[44] = dib[45] = 255;
    dib[50] = dib[52] = 255;
    CHECK(image_decode_dib(dib, 56, &image));
    CHECK(image.width == 2 && image.height == 2 && !memcmp(image.rgba, rgb, sizeof(rgb)));
    image_dispose(&image);
    CHECK(!image_decode_dib(dib, 55, &image));
    put(dib + 8, 0x80000000UL);
    CHECK(!image_decode_dib(dib, sizeof(dib), &image));

    ZeroMemory(dib, sizeof(dib));
    dib_header(dib, 40, 2, -1, 16, BI_BITFIELDS);
    put(dib + 40, 0xf800);
    put(dib + 44, 0x07e0);
    put(dib + 48, 0x001f);
    put(dib + 52, 0x07e0f800);
    CHECK(image_decode_dib(dib, 56, &image));
    CHECK(!memcmp(image.rgba, rgb, 8));
    image_dispose(&image);
    put(dib + 44, 0x8020);
    CHECK(!image_decode_dib(dib, 56, &image));

    ZeroMemory(dib, sizeof(dib));
    dib_header(dib, 124, 1, -1, 32, BI_BITFIELDS);
    put(dib + 40, 0x00ff0000);
    put(dib + 44, 0x0000ff00);
    put(dib + 48, 0x000000ff);
    put(dib + 52, 0xff000000);
    put(dib + 124, 0x6745210f);
    CHECK(image_decode_dib(dib, 128, &image));
    CHECK(image.rgba[0] == 0x45 && image.rgba[1] == 0x21 && image.rgba[2] == 0x0f && image.rgba[3] == 0x67);
    image_dispose(&image);

    ZeroMemory(dib, sizeof(dib));
    dib_header(dib, 40, 2, 1, 4, BI_RGB);
    put(dib + 32, 2);
    put(dib + 40, 0x00ff0000);
    put(dib + 44, 0x0000ff00);
    dib[48] = 0x01;
    CHECK(image_decode_dib(dib, 52, &image));
    CHECK(!memcmp(image.rgba, rgb, 8));
    image_dispose(&image);
    dib[48] = 0x12;
    CHECK(!image_decode_dib(dib, 52, &image));
}

static void test_assets(void)
{
    WCHAR temporary[MAX_PATH], directory[MAX_PATH], md[MAX_PATH], resolved[MAX_PATH];
    WCHAR first[MAX_PATH], second[MAX_PATH], name[IMAGE_ASSET_NAME], old_name[IMAGE_ASSET_NAME];
    WCHAR unicode[MAX_PATH], assets[MAX_PATH];
    BYTE rgba[] = {235, 30, 82, 255, 18, 55, 227, 102};
    Image source = {2, 1, rgba};
    Image read = {0};
    ImageCache cache = {0};
    const ImageBitmap *bitmap;
    DWORD error;
    CHECK(GetTempPathW(ARRAYSIZE(temporary), temporary) < ARRAYSIZE(temporary));
    CHECK(GetTempFileNameW(temporary, L"rhi", 0, directory));
    CHECK(DeleteFileW(directory) && CreateDirectoryW(directory, NULL));
    CHECK(lstrlenW(directory) < MAX_PATH - 60);
    wsprintfW(md, L"%s\\test.md", directory);
    wsprintfW(assets, L"%s\\assets", directory);
    CHECK(image_save_asset(md, &source, first, old_name, &error));
    CHECK(image_save_asset(md, &source, second, name, &error));
    CHECK(lstrcmpW(old_name, name) != 0);
    wsprintfW(unicode, L"%s\\caf%c art.png", assets, 0xe9);
    CHECK(MoveFileW(second, unicode));
    CHECK(image_cache_directory(&cache, md));
    CHECK(image_path(cache.directory, L"assets/caf%C3%A9%20art.png", 26, resolved));
    CHECK(!lstrcmpiW(resolved, unicode));
    CHECK(image_decode_file(resolved, &read));
    CHECK(read.width == source.width && read.height == source.height && !memcmp(read.rgba, rgba, sizeof(rgba)));
    image_dispose(&read);
    bitmap = image_cache_get(&cache, L"assets/caf%C3%A9%20art.png", 26);
    CHECK(bitmap && bitmap->width == 2 && bitmap->bgra[0] == 82 && bitmap->bgra[2] == 235);
    CHECK(!image_path(cache.directory, L"assets/CON.png", 14, resolved));
    CHECK(!image_path(cache.directory, L"https://example.org/a.png", 25, resolved));
    CHECK(!image_path(cache.directory, L"//server/share/a.png", 20, resolved));
    CHECK(!image_path(cache.directory, L"assets/%00x.png", 15, resolved));
    CHECK(!image_path(cache.directory, L"assets/real.png\0.hidden", 24, resolved));
    CHECK(!image_path(cache.directory, L"assets/%FF.png", 14, resolved));
    image_cache_clear(&cache);
    CHECK(cache.bytes == 0);
    CHECK(DeleteFileW(unicode) && DeleteFileW(first));
    CHECK(RemoveDirectoryW(assets) && RemoveDirectoryW(directory));
}

static void test_formats(void)
{
    const WCHAR *paths[] = {L"tests/assets/sample.png", L"tests/assets/sample.gif",
                            L"tests/assets/sample.bmp", L"tests/assets/sample photo.jpg"};
    int i;
    for (i = 0; i < (int)ARRAYSIZE(paths); i++) {
        Image image = {0};
        CHECK(image_decode_file(paths[i], &image));
        CHECK(image.width == 120 && image.height == 64);
        CHECK(image.rgba[3] == (i == 0 ? 0 : 255));
        image_dispose(&image);
    }
}

static void test_shared_paths(void)
{
    WCHAR path[MAX_PATH];
    const WCHAR share[] = L"\\\\vmhost\\shared\\phase5\\";
    const WCHAR mapped[] = L"Z:\\shared\\phase5\\";
    const WCHAR image[] = L"assets/sample.png";
    CHECK(image_path(share, image, ARRAYSIZE(image) - 1, path));
    CHECK(!lstrcmpW(path, L"\\\\vmhost\\shared\\phase5\\assets\\sample.png"));
    CHECK(image_path(mapped, image, ARRAYSIZE(image) - 1, path));
    CHECK(!lstrcmpW(path, L"Z:\\shared\\phase5\\assets\\sample.png"));
    CHECK(!image_path(mapped, L"//other-host/share/sample.png", ARRAYSIZE(L"//other-host/share/sample.png") - 1, path));
    CHECK(!image_path(share, L"https://example.org/image.png", ARRAYSIZE(L"https://example.org/image.png") - 1, path));
    CHECK(!image_path(L"\\\\?\\C:\\phase5\\", image, ARRAYSIZE(image) - 1, path));
}

int main(void)
{
    test_dib();
    test_assets();
    test_formats();
    test_shared_paths();
    puts("CF_DIB decoding, PNG assets, path handling and all four image formats passed.");
    return 0;
}
