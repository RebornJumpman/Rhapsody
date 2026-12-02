#include "image.h"
#include <limits.h>
#include <stdlib.h>

static DWORD word(const BYTE *data)
{
    return (DWORD)data[0] | ((DWORD)data[1] << 8);
}

static DWORD dword(const BYTE *data)
{
    return word(data) | (word(data + 2) << 16);
}

typedef struct {
    DWORD mask, maximum;
    unsigned shift;
} Channel;

typedef struct {
    int width, height, bits, stride, palette_size, palette_stride;
    BOOL top_down;
    const BYTE *palette, *pixels;
    Channel channel[4];
} Dib;

static BOOL mask_info(Channel *channel, DWORD mask, int bits)
{
    DWORD field = mask;
    if (!field)
        return TRUE;
    if (bits == 16 && (mask & 0xffff0000UL))
        return FALSE;
    while (!(field & 1)) {
        field >>= 1;
        channel->shift++;
    }
    if (field & (field + 1))
        return FALSE;
    channel->mask = mask;
    channel->maximum = field;
    return TRUE;
}

static BOOL masks(Dib *dib, DWORD red, DWORD green, DWORD blue, DWORD alpha)
{
    if (!red || !green || !blue || (red & (green | blue | alpha)) ||
        (green & (blue | alpha)) || (blue & alpha))
        return FALSE;
    return mask_info(&dib->channel[0], red, dib->bits) && mask_info(&dib->channel[1], green, dib->bits) &&
           mask_info(&dib->channel[2], blue, dib->bits) && mask_info(&dib->channel[3], alpha, dib->bits);
}

static BOOL read_header(Dib *dib, const BYTE *start, size_t size)
{
    DWORD header, colors = 0, compression = BI_RGB;
    int height, planes;
    size_t offset;
    if (size < 12)
        return FALSE;
    header = dword(start);
    if (header > size)
        return FALSE;
    if (header == 12) {
        dib->width = word(start + 4);
        height = word(start + 6);
        planes = word(start + 8);
        dib->bits = word(start + 10);
        dib->palette_stride = 3;
    } else if (header == 40 || header == 52 || header == 56 || header == 108 || header == 124) {
        dib->width = (LONG)dword(start + 4);
        height = (LONG)dword(start + 8);
        planes = word(start + 12);
        dib->bits = word(start + 14);
        compression = dword(start + 16);
        colors = dword(start + 32);
        dib->palette_stride = 4;
    } else {
        return FALSE;
    }
    if (height == INT_MIN || planes != 1)
        return FALSE;
    dib->top_down = height < 0;
    dib->height = dib->top_down ? -height : height;
    if (!image_dimensions(dib->width, dib->height))
        return FALSE;
    if (dib->bits != 1 && dib->bits != 4 && dib->bits != 8 && dib->bits != 16 &&
        dib->bits != 24 && dib->bits != 32)
        return FALSE;

    offset = header;
    if (compression == BI_BITFIELDS || compression == 6) {
        DWORD alpha;
        int count = compression == 6 ? 4 : 3;
        if ((dib->bits != 16 && dib->bits != 32) ||
            (header == 40 ? size < (size_t)(40 + 4 * count) : header < (DWORD)(40 + 4 * count)))
            return FALSE;
        alpha = header >= 56 || count == 4 ? dword(start + 52) : 0;
        if (!masks(dib, dword(start + 40), dword(start + 44), dword(start + 48), alpha))
            return FALSE;
        if (header == 40)
            offset += 4 * count;
    } else if (compression != BI_RGB) {
        return FALSE;
    } else if (dib->bits == 16) {
        if (!masks(dib, 0x7c00, 0x03e0, 0x001f, 0))
            return FALSE;
    }
    if (dib->bits <= 8) {
        DWORD limit = 1u << dib->bits;
        if (!colors)
            colors = limit;
        if (colors > limit)
            return FALSE;
        dib->palette_size = colors;
    }
    if (colors > (size - offset) / dib->palette_stride)
        return FALSE;
    dib->palette = start + offset;
    offset += colors * dib->palette_stride;
    dib->stride = ((dib->width * dib->bits + 31) / 32) * 4;
    if ((size_t)dib->stride * dib->height > size - offset)
        return FALSE;
    dib->pixels = start + offset;
    return TRUE;
}

static BYTE component(DWORD color, const Channel *channel)
{
    DWORD value;
    if (!channel->mask)
        return 255;
    value = (color & channel->mask) >> channel->shift;
    if (channel->maximum == 255)
        return (BYTE)value;
    if (channel->maximum <= 65535)
        return (BYTE)((value * 255 + channel->maximum / 2) / channel->maximum);
    return (BYTE)(((unsigned long long)value * 255 + channel->maximum / 2) / channel->maximum);
}

BOOL image_decode_dib(const void *packed, size_t size, Image *image)
{
    Dib dib = {0};
    int x, y;
    BYTE *rgba, *pixel;
    if (!packed || !read_header(&dib, packed, size))
        return FALSE;
    rgba = malloc((size_t)dib.width * dib.height * 4);
    if (!rgba)
        return FALSE;
    pixel = rgba;
    for (y = 0; y < dib.height; y++) {
        const BYTE *row = dib.pixels + (size_t)(dib.top_down ? y : dib.height - y - 1) * dib.stride;
        for (x = 0; x < dib.width; x++, pixel += 4) {
            if (dib.bits <= 8) {
                int index = dib.bits == 8 ? row[x] :
                            dib.bits == 4 ? (row[x / 2] >> ((1 - (x & 1)) * 4)) & 15 :
                            (row[x / 8] >> (7 - (x & 7))) & 1;
                const BYTE *color;
                if (index >= dib.palette_size) {
                    free(rgba);
                    return FALSE;
                }
                color = dib.palette + index * dib.palette_stride;
                pixel[0] = color[2];
                pixel[1] = color[1];
                pixel[2] = color[0];
                pixel[3] = 255;
            } else if (dib.bits == 16 || dib.channel[0].mask) {
                DWORD color = dib.bits == 16 ? word(row + x * 2) : dword(row + x * 4);
                int i;
                for (i = 0; i < 4; i++)
                    pixel[i] = component(color, &dib.channel[i]);
            } else {
                const BYTE *color = row + x * (dib.bits / 8);
                pixel[0] = color[2];
                pixel[1] = color[1];
                pixel[2] = color[0];
                pixel[3] = 255;
            }
        }
    }
    *image = (Image){dib.width, dib.height, rgba};
    return TRUE;
}

BOOL image_clipboard(HWND owner, Image *image, DWORD *error)
{
    BOOL ok = FALSE;
    HGLOBAL handle;
    const void *packed;
    if (!OpenClipboard(owner)) {
        *error = GetLastError();
        return FALSE;
    }
    handle = GetClipboardData(CF_DIB);
    packed = handle ? GlobalLock(handle) : NULL;
    if (packed) {
        ok = image_decode_dib(packed, GlobalSize(handle), image);
        GlobalUnlock(handle);
    }
    CloseClipboard();
    *error = ok ? ERROR_SUCCESS : ERROR_INVALID_DATA;
    return ok;
}
