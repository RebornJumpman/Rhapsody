#ifndef RHAPSODY_GDI_H
#define RHAPSODY_GDI_H

#include "layout.h"
#include "../image/image.h"

typedef struct {
    HFONT handle;
    int height;
    int ascii[95];
} GdiFont;

typedef struct {
    UINT dpi;
    GdiFont fonts[7][32];
} GdiLayout;

typedef struct {
    GdiLayout *layout;
    HDC dc;
    ImageCache *images;
    BOOL printing, failed;
    int image_height_limit;
} GdiPass;

RenderMetrics gdi_metrics(GdiPass *pass, GdiLayout *layout, HDC dc, ImageCache *images, int width, int em, int pad);
void gdi_drop_fonts(GdiLayout *layout, UINT dpi);
COLORREF gdi_muted_text(int foreground, int background);
void gdi_draw_markdown(const Markdown *md, const MarkdownBlock *block, const MarkdownRow *row,
                       const RenderMetrics *metrics, int y, int low, int high, BOOL muted);

#endif
