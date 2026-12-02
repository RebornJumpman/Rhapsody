#include "output.h"
#include "../document/file.h"
#include "../render/paginate.h"
#include "../../third_party/miniz/miniz.h"
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PAGE_WIDTH = 6120, PAGE_HEIGHT = 7920, MARGIN = 480, FIRST_FONT = 3 };

typedef struct {
    int destination, length, object, width, height;
} Picture;

typedef struct {
    Output out;
    const Markdown *md;
    WCHAR directory[MAX_PATH];
    RenderMetrics metrics;
    DWORD *objects;
    int used, object_capacity;
    int *pages, pages_used, page_capacity;
    int *resources, resources_used, resource_capacity;
    Picture *pictures;
    int pictures_used, picture_capacity;
    BYTE *content;
    int content_used, content_capacity;
} Pdf;

static int winansi(DWORD value)
{
    static const WCHAR extra[32] = {
        0x20ac, 0, 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021,
        0x02c6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017d, 0,
        0, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014,
        0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0, 0x017e, 0x0178
    };
    int i;
    if ((value >= 32 && value < 127) || (value >= 160 && value <= 255))
        return value;
    if (value == '\t' || value == '\n')
        return ' ';
    for (i = 0; i < (int)ARRAYSIZE(extra); i++)
        if (extra[i] && value == extra[i])
            return 128 + i;
    return -1;
}

int pdf_unencodable(const Markdown *md)
{
    int i, missing = 0;
    for (i = 0; i < md->run_count; i++) {
        const MarkdownRun *run = &md->runs[i];
        int offset = 0;
        if (run->length) {
            const WCHAR *text = markdown_text(md, run);
            while (offset < run->length && missing < INT_MAX)
                missing += winansi(output_character(text, run->length, &offset)) < 0;
        }
    }
    return missing;
}

static BOOL reserve(Pdf *pdf, void **data, int *capacity, int count, size_t size)
{
    void *next;
    int needed = max(16, *capacity);
    if (count <= *capacity)
        return TRUE;
    while (needed < count) {
        if (needed > INT_MAX / 2) {
            output_error(&pdf->out, ERROR_FILE_TOO_LARGE);
            return FALSE;
        }
        needed *= 2;
    }
    if ((size_t)needed > (size_t)-1 / size) {
        output_error(&pdf->out, ERROR_FILE_TOO_LARGE);
        return FALSE;
    }
    next = realloc(*data, (size_t)needed * size);
    if (!next) {
        output_error(&pdf->out, ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    *data = next;
    *capacity = needed;
    return TRUE;
}

static int allocate_object(Pdf *pdf)
{
    if (!reserve(pdf, (void **)&pdf->objects, &pdf->object_capacity, pdf->used + 2, sizeof(DWORD)))
        return 0;
    pdf->objects[++pdf->used] = 0;
    return pdf->used;
}

static void object_start(Pdf *pdf, int id)
{
    pdf->objects[id] = output_position(&pdf->out);
    output_printf(&pdf->out, "%d 0 obj\n", id);
}

static int stream(Pdf *pdf, const BYTE *data, int count, const char *properties)
{
    static const BYTE empty[] = {0};
    size_t compressed_size = 0;
    BYTE *compressed;
    int id;
    if (pdf->out.error)
        return 0;
    compressed = tdefl_compress_mem_to_heap(count ? data : empty, count, &compressed_size,
                                           TDEFL_WRITE_ZLIB_HEADER | 128);
    if (!compressed) {
        output_error(&pdf->out, ERROR_NOT_ENOUGH_MEMORY);
        return 0;
    }
    id = allocate_object(pdf);
    if (id) {
        object_start(pdf, id);
        output_printf(&pdf->out, "<< /Length %lu /Filter /FlateDecode %s>>\nstream\n",
                      (unsigned long)compressed_size, properties);
        output_write(&pdf->out, compressed, compressed_size);
        output_text(&pdf->out, "\nendstream\nendobj\n");
    }
    free(compressed);
    return id;
}

static int image_object(Pdf *pdf, Image *image)
{
    int count = image->width * image->height, i, mask = 0;
    char properties[192];
    const char *common = "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8";
    char prefix[112];
    int length = _snprintf(prefix, sizeof(prefix), common, image->width, image->height);
    if (length < 0 || length >= (int)sizeof(prefix)) {
        output_error(&pdf->out, ERROR_INVALID_DATA);
        return 0;
    }
    for (i = 0; i < count; i++)
        if (image->rgba[i * 4 + 3] != 255)
            break;
    if (i < count) {
        BYTE *alpha = malloc(count);
        if (!alpha) {
            output_error(&pdf->out, ERROR_NOT_ENOUGH_MEMORY);
            return 0;
        }
        for (i = 0; i < count; i++)
            alpha[i] = image->rgba[i * 4 + 3];
        _snprintf(properties, sizeof(properties), "%s /ColorSpace /DeviceGray ", prefix);
        mask = stream(pdf, alpha, count, properties);
        free(alpha);
    }
    for (i = 0; i < count; i++)
        memmove(image->rgba + i * 3, image->rgba + i * 4, 3);
    if (mask)
        _snprintf(properties, sizeof(properties), "%s /ColorSpace /DeviceRGB /SMask %d 0 R ", prefix, mask);
    else
        _snprintf(properties, sizeof(properties), "%s /ColorSpace /DeviceRGB ", prefix);
    return stream(pdf, image->rgba, count * 3, properties);
}

static Picture *picture_for(Pdf *pdf, const MarkdownRun *run)
{
    const WCHAR *path;
    Picture *picture;
    Image image = {0};
    int i;
    if (pdf->out.error || run->destination < 0 || !run->destination_length)
        return NULL;
    path = pdf->md->strings + run->destination;
    for (i = 0; i < pdf->pictures_used; i++) {
        picture = &pdf->pictures[i];
        if (picture->length == run->destination_length &&
            !memcmp(path, pdf->md->strings + picture->destination, picture->length * sizeof(WCHAR)))
            return picture->object ? picture : NULL;
    }
    if (!reserve(pdf, (void **)&pdf->pictures, &pdf->picture_capacity, pdf->pictures_used + 1, sizeof(*picture)))
        return NULL;
    picture = &pdf->pictures[pdf->pictures_used++];
    *picture = (Picture){.destination = run->destination, .length = run->destination_length};
    if (!output_image(pdf->md, run, pdf->directory, &image))
        return NULL;
    picture->width = image.width;
    picture->height = image.height;
    picture->object = image_object(pdf, &image);
    image_dispose(&image);
    return picture->object ? picture : NULL;
}

static BOOL fit_picture(void *context, const Markdown *md, const MarkdownRun *run, int limit, SIZE *size)
{
    Picture *picture = picture_for(context, run);
    int width, height;
    (void)md;
    if (!picture)
        return FALSE;
    width = picture->width * 8;
    height = picture->height * 8;
    if (width > limit) {
        height = max(1, MulDiv(height, limit, width));
        width = limit;
    }
    if (height > 3800) {
        width = max(1, MulDiv(width, 3800, height));
        height = 3800;
    }
    *size = (SIZE){width, height};
    return TRUE;
}

static int font_size(const MarkdownBlock *block)
{
    static const int headings[] = {10, 20, 17, 15, 13, 12, 11};
    return block->kind == MARKDOWN_HEADING ? headings[min(6, block->level)] : 10;
}

static int measure(void *context, const MarkdownBlock *block, const MarkdownRun *run,
                   const WCHAR *text, int count)
{
    int offset = 0, characters = 0;
    (void)context;
    (void)run;
    while (offset < count) {
        output_character(text, count, &offset);
        characters++;
    }
    return font_size(block) * 6 * characters;
}

static int height(void *context, const MarkdownBlock *block)
{
    (void)context;
    return font_size(block) * 13 + 10;
}

static void content(Pdf *pdf, const char *data, int length)
{
    if (!pdf->out.error && length <= INT_MAX - pdf->content_used &&
        reserve(pdf, (void **)&pdf->content, &pdf->content_capacity, pdf->content_used + length, 1)) {
        memcpy(pdf->content + pdf->content_used, data, length);
        pdf->content_used += length;
    } else if (!pdf->out.error) {
        output_error(&pdf->out, ERROR_FILE_TOO_LARGE);
    }
}

static void command(Pdf *pdf, const char *format, ...)
{
    char data[256];
    int count;
    va_list args;
    va_start(args, format);
    count = _vsnprintf(data, sizeof(data), format, args);
    va_end(args);
    if (count < 0 || count >= (int)sizeof(data))
        output_error(&pdf->out, ERROR_INVALID_DATA);
    else
        content(pdf, data, count);
}

/* PDF positions use tenths of a point, printed without locale-dependent decimals. */
#define POINTS "%d.%d"
#define POINT(value) (value) / 10, (value) % 10

static void line(Pdf *pdf, int x1, int y1, int x2, int y2)
{
    command(pdf, POINTS " " POINTS " m " POINTS " " POINTS " l S\n",
            POINT(x1), POINT(y1), POINT(x2), POINT(y2));
}

typedef struct {
    Pdf *pdf;
    const MarkdownBlock *block;
    int y, start, end, baseline, font, size;
    unsigned decoration;
    BOOL text_open;
} RowPaint;

static void end_text(RowPaint *paint)
{
    if (!paint->text_open)
        return;
    content(paint->pdf, "> Tj ET\n", 8);
    if (paint->decoration & MD_LINK)
        line(paint->pdf, paint->start, paint->baseline - 12, paint->end, paint->baseline - 12);
    if (paint->decoration & MD_STRIKE)
        line(paint->pdf, paint->start, paint->baseline + paint->size * 3, paint->end,
             paint->baseline + paint->size * 3);
    paint->text_open = FALSE;
}

static BOOL add_resource(Pdf *pdf, int object)
{
    int i;
    for (i = 0; i < pdf->resources_used; i++)
        if (pdf->resources[i] == object)
            return TRUE;
    if (!reserve(pdf, (void **)&pdf->resources, &pdf->resource_capacity, pdf->resources_used + 1, sizeof(int)))
        return FALSE;
    pdf->resources[pdf->resources_used++] = object;
    return TRUE;
}

static void draw(const PositionedText *piece, void *context)
{
    static const char hex[] = "0123456789ABCDEF";
    RowPaint *paint = context;
    Pdf *pdf = paint->pdf;
    int x = MARGIN + piece->x;
    unsigned style = piece->run->style;
    int size = font_size(paint->block);
    int font = ((style & MD_BOLD) || paint->block->kind == MARKDOWN_HEADING) ? 1 : 0;
    int offset = 0;
    int top = PAGE_HEIGHT - paint->y - piece->y;
    int baseline = top - (piece->line_height + size * 6) / 2;
    if (piece->height) {
        Picture *image;
        int y = top - (piece->line_height + piece->height) / 2;
        end_text(paint);
        image = picture_for(pdf, piece->run);
        if (image && add_resource(pdf, image->object))
            command(pdf, "q " POINTS " 0 0 " POINTS " " POINTS " " POINTS " cm /Im%d Do Q\n",
                    POINT(piece->width), POINT(piece->height), POINT(x), POINT(y), image->object);
        return;
    }
    if (*piece->text == L'\t') {
        end_text(paint);
        return;
    }
    if (style & MD_ITALIC)
        font += 2;
    style &= MD_LINK | MD_STRIKE;
    if (!paint->text_open || paint->end != x || paint->font != font ||
        paint->decoration != style || paint->baseline != baseline) {
        end_text(paint);
        paint->baseline = baseline;
        command(pdf, "BT /F%d %d Tf 1 0 0 1 " POINTS " " POINTS " Tm <",
                font, size, POINT(x), POINT(paint->baseline));
        paint->text_open = TRUE;
        paint->font = font;
        paint->size = size;
        paint->start = x;
        paint->decoration = style;
    }
    paint->end = x + piece->width;
    while (offset < piece->count) {
        int value = winansi(output_character(piece->text, piece->count, &offset));
        char encoded[2];
        if (value < 0)
            value = '?';
        encoded[0] = hex[value >> 4];
        encoded[1] = hex[value & 15];
        content(pdf, encoded, sizeof(encoded));
    }
}

static BOOL page_begin(void *context, int number)
{
    Pdf *pdf = context;
    (void)number;
    pdf->content_used = pdf->resources_used = 0;
    return !pdf->out.error;
}

static BOOL page_row(void *context, const MarkdownBlock *block, const MarkdownRow *row, int offset)
{
    Pdf *pdf = context;
    RowPaint paint = {.pdf = pdf, .block = block, .y = MARGIN + offset};
    int left = MARGIN + pdf->metrics.pad + row->indent, right = left + row->width;
    int top = PAGE_HEIGHT - paint.y, bottom = top - row->height;
    if (block->kind == MARKDOWN_CODE || block->kind == MARKDOWN_METADATA || block->kind == MARKDOWN_MATH) {
        command(pdf, "q 0.95 g " POINTS " " POINTS " " POINTS " " POINTS " re f Q\n",
                POINT(left), POINT(bottom), POINT(row->width), POINT(row->height));
    }
    if (block->kind == MARKDOWN_RULE || block->quote_depth || block->kind == MARKDOWN_TABLE) {
        content(pdf, "q 0.55 G 0.5 w\n", 15);
        if (block->kind == MARKDOWN_RULE)
            line(pdf, left, (top + bottom) / 2, right, (top + bottom) / 2);
        if (block->quote_depth)
            line(pdf, left - pdf->metrics.em, top, left - pdf->metrics.em, bottom);
        if (block->kind == MARKDOWN_TABLE) {
            int column;
            line(pdf, left, top, right, top);
            line(pdf, left, bottom, right, bottom);
            for (column = 0; column < block->level; column++) {
                int x = left + markdown_column_edge(block, row, column);
                line(pdf, x, top, x, bottom);
            }
            line(pdf, right, top, right, bottom);
        }
        content(pdf, "Q\n", 2);
    }
    markdown_visit_row(pdf->md, block, row, &pdf->metrics, draw, &paint);
    end_text(&paint);
    return !pdf->out.error;
}

static BOOL page_end(void *context, int number)
{
    Pdf *pdf = context;
    int data = stream(pdf, pdf->content, pdf->content_used, "");
    int page, i;
    (void)number;
    if (!data || !reserve(pdf, (void **)&pdf->pages, &pdf->page_capacity, pdf->pages_used + 1, sizeof(int)))
        return FALSE;
    page = allocate_object(pdf);
    if (!page)
        return FALSE;
    pdf->pages[pdf->pages_used++] = page;
    object_start(pdf, page);
    output_printf(&pdf->out, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R\n",
                  PAGE_WIDTH / 10, PAGE_HEIGHT / 10, data);
    output_text(&pdf->out, "/Resources << /Font << /F0 3 0 R /F1 4 0 R /F2 5 0 R /F3 6 0 R >>");
    if (pdf->resources_used) {
        output_text(&pdf->out, " /XObject <<");
        for (i = 0; i < pdf->resources_used; i++)
            output_printf(&pdf->out, " /Im%d %d 0 R", pdf->resources[i], pdf->resources[i]);
        output_text(&pdf->out, " >>");
    }
    return output_text(&pdf->out, " >> >>\nendobj\n");
}

static void close_pdf(Pdf *pdf)
{
    DWORD xref;
    int i;
    object_start(pdf, 2);
    output_printf(&pdf->out, "<< /Type /Pages /Count %d /Kids [", pdf->pages_used);
    for (i = 0; i < pdf->pages_used; i++)
        output_printf(&pdf->out, " %d 0 R", pdf->pages[i]);
    output_text(&pdf->out, " ] >>\nendobj\n");
    xref = output_position(&pdf->out);
    output_printf(&pdf->out, "xref\n0 %d\n0000000000 65535 f \n", pdf->used + 1);
    for (i = 1; i <= pdf->used; i++)
        output_printf(&pdf->out, "%010lu 00000 n \n", pdf->objects[i]);
    output_printf(&pdf->out, "trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%lu\n%%%%EOF\n", pdf->used + 1, xref);
}

BOOL export_pdf(const Markdown *md, const WCHAR *source, const WCHAR *target, DWORD *error)
{
    static const char *fonts[] = {"Courier", "Courier-Bold", "Courier-Oblique", "Courier-BoldOblique"};
    Pdf pdf = {0};
    PageTarget pages = {&pdf.metrics, &pdf, PAGE_HEIGHT - 2 * MARGIN, 50, page_begin, page_row, page_end, 0};
    WCHAR temporary[MAX_PATH];
    BOOL success = FALSE;
    int i;
    pdf.out.file = file_begin_replace(target, temporary);
    if (pdf.out.file == INVALID_HANDLE_VALUE) {
        *error = GetLastError();
        return FALSE;
    }
    pdf.md = md;
    pdf.metrics = (RenderMetrics){&pdf, PAGE_WIDTH - 2 * MARGIN, 60, 30, measure, height, fit_picture};
    image_document_directory(source, pdf.directory);
    output_text(&pdf.out, "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n");
    for (i = 0; i < 6; i++)
        if (!allocate_object(&pdf))
            goto done;
    object_start(&pdf, 1);
    output_text(&pdf.out, "<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    for (i = 0; i < 4; i++) {
        object_start(&pdf, FIRST_FONT + i);
        output_printf(&pdf.out, "<< /Type /Font /Subtype /Type1 /BaseFont /%s /Encoding /WinAnsiEncoding >>\nendobj\n",
                      fonts[i]);
    }
    if (paginate_markdown(md, &pages)) {
        close_pdf(&pdf);
        success = output_flush(&pdf.out);
    }
done:
    *error = pdf.out.error ? pdf.out.error : success ? ERROR_SUCCESS : ERROR_INVALID_DATA;
    success = file_finish_replace(pdf.out.file, temporary, target, success, error);
    free(pdf.objects);
    free(pdf.pages);
    free(pdf.resources);
    free(pdf.pictures);
    free(pdf.content);
    return success;
}
