#include "gdi.h"
#include <string.h>

static GdiFont *font_for(GdiPass *pass, const MarkdownBlock *block, unsigned style)
{
    static const int point_sizes[] = {10, 19, 16, 14, 12, 11, 10};
    int level = block->kind == MARKDOWN_HEADING ? min(6, block->level) : 0;
    GdiFont *font;
    if (level)
        style |= MD_BOLD;
    if (block->kind == MARKDOWN_CODE || block->kind == MARKDOWN_HTML ||
        block->kind == MARKDOWN_MATH || block->kind == MARKDOWN_METADATA)
        style |= MD_MONO;
    style &= 31;
    font = &pass->layout->fonts[level][style];
    if (!font->height) {
        TEXTMETRICW metrics = {0};
        HGDIOBJ old;
        font->handle = CreateFontW(-MulDiv(point_sizes[level], pass->layout->dpi, 72), 0, 0, 0,
                                   style & MD_BOLD ? FW_BOLD : FW_NORMAL,
                                   (style & MD_ITALIC) != 0, (style & MD_LINK) != 0,
                                   (style & MD_STRIKE) != 0, DEFAULT_CHARSET,
                                   OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
                                   DEFAULT_PITCH, style & MD_MONO ? L"Courier New" : L"Tahoma");
        old = SelectObject(pass->dc, font->handle ? font->handle : GetStockObject(DEFAULT_GUI_FONT));
        GetTextMetricsW(pass->dc, &metrics);
        font->height = max(1, metrics.tmHeight + max(0, metrics.tmExternalLeading));
        if (!GetCharWidth32W(pass->dc, 32, 126, font->ascii)) {
            int i;
            for (i = 0; i < 95; i++) {
                WCHAR ch = (WCHAR)(32 + i);
                SIZE letter = {0};
                GetTextExtentPoint32W(pass->dc, &ch, 1, &letter);
                font->ascii[i] = max(1, letter.cx);
            }
        }
        SelectObject(pass->dc, old);
    }
    return font;
}

void gdi_drop_fonts(GdiLayout *layout, UINT dpi)
{
    int level, style;
    for (level = 0; level < 7; level++)
        for (style = 0; style < 32; style++)
            if (layout->fonts[level][style].handle)
                DeleteObject(layout->fonts[level][style].handle);
    memset(layout, 0, sizeof(*layout));
    layout->dpi = dpi;
}

static int text_width(void *context, const MarkdownBlock *block, const MarkdownRun *run,
                      const WCHAR *text, int size)
{
    GdiPass *pass = context;
    GdiFont *font = font_for(pass, block, run->style);
    SIZE extent = {0};
    HGDIOBJ old;
    if (size == 1 && text[0] >= 32 && text[0] < 127)
        return font->ascii[text[0] - 32];
    old = SelectObject(pass->dc, font->handle ? font->handle : GetStockObject(DEFAULT_GUI_FONT));
    GetTextExtentPoint32W(pass->dc, text, size, &extent);
    SelectObject(pass->dc, old);
    return extent.cx;
}

static int row_height(void *context, const MarkdownBlock *block)
{
    GdiPass *pass = context;
    int spacing = block->kind == MARKDOWN_HEADING ? 5 : block->kind == MARKDOWN_RULE ? 9 : 3;
    return font_for(pass, block, 0)->height + MulDiv(spacing, pass->layout->dpi, 96);
}

static const ImageBitmap *find_image(GdiPass *pass, const Markdown *md, const MarkdownRun *run)
{
    if (run->destination < 0 || !run->destination_length)
        return NULL;
    return image_cache_get(pass->images, md->strings + run->destination, run->destination_length);
}

static BOOL image_size(void *context, const Markdown *md, const MarkdownRun *run, int limit, SIZE *size)
{
    GdiPass *pass = context;
    const ImageBitmap *image = find_image(pass, md, run);
    int width, height, height_limit;
    if (!image)
        return FALSE;
    width = max(1, MulDiv(image->natural_width, pass->layout->dpi, 96));
    height = max(1, MulDiv(image->natural_height, pass->layout->dpi, 96));
    height_limit = max(1, MulDiv(360, pass->layout->dpi, 96));
    if (pass->image_height_limit)
        height_limit = min(height_limit, pass->image_height_limit);
    if (width > limit) {
        height = max(1, MulDiv(height, limit, width));
        width = limit;
    }
    if (height > height_limit) {
        width = max(1, MulDiv(width, height_limit, height));
        height = height_limit;
    }
    *size = (SIZE){width, height};
    return TRUE;
}

RenderMetrics gdi_metrics(GdiPass *pass, GdiLayout *layout, HDC dc, ImageCache *images, int width, int em, int pad)
{
    *pass = (GdiPass){layout, dc, images, FALSE, FALSE, 0};
    return (RenderMetrics){pass, width, em, pad, text_width, row_height, image_size};
}

typedef struct {
    GdiPass *pass;
    const Markdown *md;
    const MarkdownBlock *block;
    int y, low, high;
    COLORREF regular, link, placeholder;
} PaintRow;

static void draw_image(const PositionedText *piece, PaintRow *paint, BOOL selected)
{
    const ImageBitmap *image = find_image(paint->pass, paint->md, piece->run);
    HDC dc = paint->pass->dc;
    int top = paint->y + piece->y + (piece->line_height - piece->height) / 2;
    RECT bounds = {piece->x, top, piece->x + piece->width, top + piece->height};
    if (!RectVisible(dc, &bounds))
        return;
    if (image) {
        BITMAPINFO info = {0};
        int mode = SetStretchBltMode(dc, COLORONCOLOR);
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = image->width;
        info.bmiHeader.biHeight = -image->height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        if (StretchDIBits(dc, piece->x, top, piece->width, piece->height,
                          0, 0, image->width, image->height, image->bgra, &info, DIB_RGB_COLORS, SRCCOPY) <= 0)
            paint->pass->failed = TRUE;
        if (mode)
            SetStretchBltMode(dc, mode);
    }
    if (selected)
        FrameRect(dc, &bounds, GetSysColorBrush(COLOR_HIGHLIGHT));
}

COLORREF gdi_muted_text(int foreground, int background)
{
    COLORREF front = GetSysColor(foreground), back = GetSysColor(background);
    /* Keep 30% of the previous 50% contrast against the background. */
    return RGB((15 * GetRValue(front) + 85 * GetRValue(back) + 50) / 100,
               (15 * GetGValue(front) + 85 * GetGValue(back) + 50) / 100,
               (15 * GetBValue(front) + 85 * GetBValue(back) + 50) / 100);
}

static void draw_text(const PositionedText *piece, void *context)
{
    PaintRow *paint = context;
    HDC dc = paint->pass->dc;
    BOOL selected = paint->low < paint->high && piece->start < paint->high && piece->end > paint->low;
    if (piece->height) {
        draw_image(piece, paint, selected);
        return;
    }
    GdiFont *font = font_for(paint->pass, paint->block, piece->run->style);
    HGDIOBJ old = SelectObject(dc, font->handle ? font->handle : GetStockObject(DEFAULT_GUI_FONT));
    int top = paint->y + piece->y;
    RECT cell = {piece->x, top, piece->x + piece->width, top + piece->line_height};
    int text_y = top + max(0, (piece->line_height - font->height) / 2);
    UINT flags = selected ? ETO_OPAQUE : 0;
    COLORREF color = paint->regular;
    if (selected) {
        color = GetSysColor(COLOR_HIGHLIGHTTEXT);
        SetBkColor(dc, GetSysColor(COLOR_HIGHLIGHT));
    } else if (piece->run->style & MD_LINK) {
        color = paint->link;
    } else if ((piece->run->style & MD_PICTURE) || paint->block->kind == MARKDOWN_METADATA) {
        color = paint->placeholder;
    }
    SetTextColor(dc, color);
    if (piece->clipped)
        flags |= ETO_CLIPPED;
    if ((*piece->text != L'\t' || selected) &&
        !ExtTextOutW(dc, piece->x, text_y, flags, &cell,
                     *piece->text == L'\t' ? NULL : piece->text,
                     *piece->text == L'\t' ? 0 : piece->count, NULL))
        paint->pass->failed = TRUE;
    SelectObject(dc, old);
}

static void fill(GdiPass *pass, int left, int top, int right, int bottom, int color)
{
    RECT area = {left, top, right, bottom};
    HBRUSH brush = pass->printing ? GetStockObject(color == COLOR_BTNFACE ? LTGRAY_BRUSH : GRAY_BRUSH)
                                  : GetSysColorBrush(color);
    if (left < right && top < bottom && !FillRect(pass->dc, &area, brush))
        pass->failed = TRUE;
}

void gdi_draw_markdown(const Markdown *md, const MarkdownBlock *block, const MarkdownRow *row,
                       const RenderMetrics *metrics, int y, int low, int high, BOOL muted)
{
    GdiPass *pass = metrics->context;
    BOOL shaded = block->kind == MARKDOWN_CODE || block->kind == MARKDOWN_METADATA || block->kind == MARKDOWN_MATH ||
                  (block->kind == MARKDOWN_TABLE && row->first.run == block->first_run);
    int background = shaded ? COLOR_BTNFACE : COLOR_WINDOW;
    PaintRow paint = {pass, md, block, y, low, high,
                      muted ? gdi_muted_text(COLOR_WINDOWTEXT, background) : GetSysColor(COLOR_WINDOWTEXT),
                      muted ? gdi_muted_text(COLOR_HOTLIGHT, background) : GetSysColor(COLOR_HOTLIGHT),
                      muted ? gdi_muted_text(COLOR_GRAYTEXT, background) : GetSysColor(COLOR_GRAYTEXT)};
    int left = metrics->pad + row->indent;
    int right = left + row->width;
    int bottom = y + row->height;
    HDC dc = pass->dc;
    int old_mode = SetBkMode(dc, TRANSPARENT);
    if (pass->printing)
        paint.regular = paint.link = paint.placeholder = RGB(0, 0, 0);
    if (block->quote_depth) {
        int i, spacing = max(1, metrics->em * 2);
        for (i = metrics->pad; i + 2 < left && i < metrics->pad + block->quote_depth * spacing; i += spacing)
            fill(pass, i, y, i + 2, bottom, COLOR_3DSHADOW);
    }
    if (block->kind == MARKDOWN_RULE) {
        int center = y + row->height / 2;
        fill(pass, left, center, right, center + 1,
             low < high && block->start < high && block->end > low ? COLOR_HIGHLIGHT : COLOR_3DSHADOW);
    } else {
        if (block->kind == MARKDOWN_CODE || block->kind == MARKDOWN_METADATA || block->kind == MARKDOWN_MATH)
            fill(pass, left, y, right, bottom, COLOR_BTNFACE);
        if (block->kind == MARKDOWN_TABLE) {
            int column;
            if (row->first.run == block->first_run)
                fill(pass, left, y, right, bottom, COLOR_BTNFACE);
            fill(pass, left, y, right, y + 1, COLOR_3DSHADOW);
            if (!row->more)
                fill(pass, left, bottom - 1, right, bottom, COLOR_3DSHADOW);
            for (column = 0; column <= block->level; column++) {
                int x = left + markdown_column_edge(block, row, column);
                fill(pass, x, y, x + 1, bottom, COLOR_3DSHADOW);
            }
        }
        markdown_visit_row(md, block, row, metrics, draw_text, &paint);
    }
    SetBkMode(dc, old_mode);
}
