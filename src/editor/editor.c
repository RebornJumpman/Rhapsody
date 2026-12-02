#include "editor.h"
#include "../render/gdi.h"
#include <imm.h>
#include <stdlib.h>

#define WM_PARSE_MARKDOWN (WM_APP + 2)

static const WCHAR editor_class[] = L"RhapsodySource";

typedef struct {
    int start, end, next;
    BOOL wrapped;
} Row;

enum { ROW_CACHE_SIZE = 256 };

typedef struct {
    Row row;
    unsigned generation;
    int measured_width;
} CachedRow;

typedef struct {
    MarkdownRow row;
    int block;
    unsigned generation;
} CachedMarkdownRow;

typedef struct {
    Document *doc;
    HFONT font;
    HDC paint_dc;
    HBITMAP paint_bitmap;
    int paint_width, paint_height;
    UINT dpi;
    int zoom;
    int cell, row_height, pad;
    int top, origin_y, left, width, height, max_width, preferred_x;
    BOOL wrap, trailing, dragging;
    WCHAR pending_high;
    unsigned generation;
    CachedRow rows[ROW_CACHE_SIZE];
    Markdown markdown;
    GdiLayout gdi;
    ImageCache images;
    MarkdownDialect dialect;
    unsigned markdown_generation;
    CachedMarkdownRow markdown_rows[ROW_CACHE_SIZE];
    BOOL pretty, reader, parse_pending, parse_failed;
    BOOL typewriter, focus_mode;
    DWORD parse_us, layout_us;
} Editor;

typedef struct {
    Row raw;
    MarkdownRow rendered;
    int block;
} ViewRow;

typedef struct {
    Editor *editor;
    HDC dc;
    GdiPass gdi;
    RenderMetrics metrics;
    int active_block;
    int focus_start, focus_end;
    BOOL rendered;
} View;

static Editor *get_editor(HWND window)
{
    return (Editor *)GetWindowLongPtrW(window, GWLP_USERDATA);
}

static HDC editor_dc(HWND window, const Editor *editor)
{
    HDC dc = GetDC(window);
    SelectObject(dc, editor->font ? editor->font : GetStockObject(ANSI_FIXED_FONT));
    return dc;
}

static int cluster_text(const Editor *editor, int start, int end, WCHAR *text, int capacity)
{
    int offset;
    for (offset = start; offset < end && offset - start < capacity; offset++) {
        WCHAR ch = doc_unit(editor->doc, offset).ch;
        text[offset - start] = ch < 32 && ch != L'\t' ? 0xfffd : ch;
    }
    return offset - start;
}

static int advance(HDC dc, const Editor *editor, int start, int end, int x)
{
    WCHAR ch = doc_unit(editor->doc, start).ch;
    WCHAR buffer[32];
    SIZE size;
    int count;
    if (ch == L'\t') {
        int tab = 4 * editor->cell;
        return tab - x % tab;
    }
    if (ch >= 32 && ch < 127 && end == start + 1)
        return editor->cell;
    count = cluster_text(editor, start, end, buffer, ARRAYSIZE(buffer));
    return GetTextExtentPoint32W(dc, buffer, count, &size) ? max(1, size.cx) : editor->cell;
}

static Row measure_row(HDC dc, const Editor *editor, int start, int *measured_width)
{
    const Document *doc = editor->doc;
    int end = doc_line_end(doc, doc_line_at(doc, start));
    int offset = start, x = 0, last_space = start;
    int width = max(editor->cell, editor->width - 2 * editor->pad);
    while (offset < end) {
        int next = doc_next(doc, offset);
        int span = advance(dc, editor, offset, next, x);
        WCHAR ch = doc_unit(doc, offset).ch;
        if (editor->wrap && offset > start && x + span > width) {
            offset = last_space > start ? last_space : offset;
            return (Row){start, offset, offset, TRUE};
        }
        x += span;
        offset = next;
        if (ch == L' ' || ch == L'\t')
            last_space = offset;
    }
    *measured_width = x;
    return (Row){start, end, end < doc_length(doc) ? end + 1 : -1, FALSE};
}

static Row layout_row(HDC dc, Editor *editor, int start)
{
    unsigned index = ((unsigned)start * 2654435761u) >> 24;
    CachedRow *cached = &editor->rows[index];
    if (cached->generation != editor->generation || cached->row.start != start) {
        cached->measured_width = 0;
        cached->row = measure_row(dc, editor, start, &cached->measured_width);
        cached->generation = editor->generation;
    }
    if (!editor->wrap && cached->measured_width > editor->max_width)
        editor->max_width = cached->measured_width;
    return cached->row;
}

static Row row_at(HDC dc, Editor *editor, int offset, BOOL trailing)
{
    int first = editor->doc->lines[doc_line_at(editor->doc, offset)];
    Row row = layout_row(dc, editor, first);
    while (row.wrapped && (row.end < offset || (row.end == offset && !trailing)))
        row = layout_row(dc, editor, row.next);
    return row;
}

static Row previous_row(HDC dc, Editor *editor, Row row)
{
    if (row.start > 0)
        return row_at(dc, editor, doc_previous(editor->doc, row.start), FALSE);
    return row;
}

static int row_x(HDC dc, const Editor *editor, int start, int offset)
{
    int x = 0;
    while (start < offset) {
        int next = doc_next(editor->doc, start);
        x += advance(dc, editor, start, next, x);
        start = next;
    }
    return x;
}

static int row_offset(HDC dc, const Editor *editor, Row row, int x)
{
    int offset = row.start, column = 0;
    while (offset < row.end && column < x) {
        int next = doc_next(editor->doc, offset);
        int span = advance(dc, editor, offset, next, column);
        if (x - column < (span + 1) / 2)
            break;
        column += span;
        offset = next;
    }
    return offset;
}

static BOOL model_ready(const Editor *editor)
{
    return editor->markdown.source && editor->markdown.revision == editor->doc->revision &&
           editor->markdown.dialect == editor->dialect;
}

static BOOL rendered_ready(const Editor *editor)
{
    return editor->pretty && model_ready(editor);
}

static void queue_parse(HWND window, Editor *editor)
{
    if ((editor->pretty || editor->focus_mode) && !editor->parse_pending && !editor->parse_failed &&
        !model_ready(editor))
        editor->parse_pending = PostMessageW(window, WM_PARSE_MARKDOWN, 0, 0);
}

static void focus_range(View *view, int caret)
{
    const Document *doc = view->editor->doc;
    if (view->active_block >= 0) {
        const MarkdownBlock *block = &view->editor->markdown.blocks[view->active_block];
        view->focus_start = block->start;
        view->focus_end = block->end;
    } else {
        int line = doc_line_at(doc, caret);
        view->focus_start = doc->lines[line];
        view->focus_end = doc_line_end(doc, line) + 1;
    }
}

static void begin_view(View *view, Editor *editor, HDC dc)
{
    int caret = editor->doc->selection.caret;
    BOOL ready = model_ready(editor);
    view->editor = editor;
    view->dc = dc;
    view->active_block = -1;
    view->rendered = ready && editor->pretty;
    if (ready && !editor->reader && (editor->pretty || editor->focus_mode)) {
        int lookup = caret;
        if (lookup && lookup == doc_length(editor->doc) && doc_unit(editor->doc, lookup - 1).ch != L'\n')
            lookup--;
        view->active_block = markdown_block_at(&editor->markdown, lookup);
    }
    if (editor->focus_mode && !editor->reader)
        focus_range(view, caret);
    if (view->rendered)
        view->metrics = gdi_metrics(&view->gdi, &editor->gdi, dc, &editor->images,
                                    editor->width, editor->cell, editor->pad);
}

static int view_start(ViewRow row)
{
    return row.block < 0 ? row.raw.start : row.rendered.start;
}

static int view_height(const View *view, ViewRow row)
{
    const Editor *editor = view->editor;
    int gap = 0;
    if (row.block < 0)
        return editor->row_height;
    if (editor->reader && !row.rendered.more && row.block + 1 < editor->markdown.block_count &&
        editor->markdown.blocks[row.block].end < editor->markdown.blocks[row.block + 1].start)
        gap = editor->pad;
    return row.rendered.height + gap;
}

static MarkdownRow pretty_row(View *view, int block, InlinePosition first)
{
    Editor *editor = view->editor;
    unsigned hash = ((unsigned)first.run * 2654435761u + (unsigned)first.offset * 2246822519u) >> 24;
    CachedMarkdownRow *cache = &editor->markdown_rows[hash];
    if (cache->generation != editor->markdown_generation || cache->block != block ||
        cache->row.first.run != first.run || cache->row.first.offset != first.offset) {
        cache->block = block;
        cache->row = markdown_layout_row(&editor->markdown, &editor->markdown.blocks[block], first, &view->metrics);
        cache->generation = editor->markdown_generation;
    }
    return cache->row;
}

static int rendered_block(const View *view, int offset)
{
    const Markdown *md = &view->editor->markdown;
    int index;
    if (view->editor->reader)
        return view->rendered ? min(md->block_count - 1, markdown_lower_bound(md, offset)) : -1;
    index = view->rendered ? markdown_block_at(md, offset) : -1;
    return index == view->active_block ? -1 : index;
}

static ViewRow block_row(View *view, int block)
{
    ViewRow row = {.block = block};
    row.rendered = pretty_row(view, block, (InlinePosition){view->editor->markdown.blocks[block].first_run, 0});
    return row;
}

static ViewRow view_at(View *view, int offset, BOOL trailing)
{
    ViewRow row = {0};
    row.block = rendered_block(view, offset);
    if (row.block < 0) {
        row.raw = view->editor->reader ? (Row){.next = -1} : row_at(view->dc, view->editor, offset, trailing);
    } else {
        row = block_row(view, row.block);
        while (row.rendered.more && row.rendered.end <= offset)
            row.rendered = pretty_row(view, row.block, row.rendered.next);
    }
    return row;
}

static ViewRow view_boundary(View *view, int offset)
{
    ViewRow row = {0};
    row.block = rendered_block(view, offset);
    if (row.block < 0) {
        row.raw = layout_row(view->dc, view->editor, offset);
    } else {
        const MarkdownBlock *block = &view->editor->markdown.blocks[row.block];
        row.rendered = pretty_row(view, row.block, (InlinePosition){block->first_run, 0});
    }
    return row;
}

static BOOL view_next(View *view, ViewRow *row)
{
    int offset;
    if (row->block >= 0) {
        if (row->rendered.more) {
            row->rendered = pretty_row(view, row->block, row->rendered.next);
            return TRUE;
        }
        if (view->editor->reader) {
            if (row->block + 1 >= view->editor->markdown.block_count)
                return FALSE;
            *row = block_row(view, row->block + 1);
            return TRUE;
        }
        offset = view->editor->markdown.blocks[row->block].end;
        if (offset >= doc_length(view->editor->doc) &&
            (!offset || doc_unit(view->editor->doc, offset - 1).ch != L'\n'))
            return FALSE;
    } else {
        offset = row->raw.next;
        if (offset == -1)
            return FALSE;
    }
    *row = view_boundary(view, offset);
    return TRUE;
}

static ViewRow view_previous(View *view, ViewRow row)
{
    if (row.block >= 0) {
        const MarkdownBlock *block = &view->editor->markdown.blocks[row.block];
        InlinePosition first = {block->first_run, 0};
        if (row.rendered.first.run != first.run || row.rendered.first.offset) {
            MarkdownRow previous = pretty_row(view, row.block, first);
            while (previous.more && (previous.next.run != row.rendered.first.run ||
                                     previous.next.offset != row.rendered.first.offset))
                previous = pretty_row(view, row.block, previous.next);
            row.rendered = previous;
            return row;
        }
        if (view->editor->reader) {
            if (row.block > 0) {
                row = block_row(view, row.block - 1);
                while (row.rendered.more)
                    row.rendered = pretty_row(view, row.block, row.rendered.next);
            }
            return row;
        }
    } else if (!view->rendered) {
        row.raw = previous_row(view->dc, view->editor, row.raw);
        return row;
    }
    if (view_start(row) > 0)
        return view_at(view, doc_previous(view->editor->doc, view_start(row)), FALSE);
    return row;
}

static int view_hit(View *view, ViewRow row, int x, int y, BOOL *trailing)
{
    Editor *editor = view->editor;
    int offset;
    *trailing = FALSE;
    if (row.block >= 0)
        return markdown_hit(&editor->markdown, &editor->markdown.blocks[row.block], &row.rendered, &view->metrics, x, y);
    offset = row_offset(view->dc, editor, row.raw, x - editor->pad + editor->left);
    *trailing = row.raw.wrapped && offset == row.raw.end;
    return offset;
}

static int visible_rows(const Editor *editor)
{
    return max(1, (editor->height - 2 * editor->pad) / editor->row_height);
}

static void scrollbars(HWND window, Editor *editor, View *view, ViewRow first)
{
    SCROLLINFO info = {.cbSize = sizeof(info), .fMask = SIF_RANGE | SIF_PAGE | SIF_POS};
    ViewRow next = first;
    int remaining = max(1, editor->height - 2 * editor->pad - editor->origin_y);
    BOOL more;
    do {
        remaining -= view_height(view, next);
        more = view_next(view, &next);
    } while (remaining > 0 && more);
    info.nMax = doc_length(editor->doc);
    info.nPage = max(1, (more ? view_start(next) : info.nMax) - view_start(first));
    info.nPos = editor->top;
    SetScrollInfo(window, SB_VERT, &info, TRUE);
    info.nMax = editor->wrap || editor->reader ? 0 : max(editor->max_width, editor->left);
    info.nPage = max(1, editor->width - 2 * editor->pad);
    info.nPos = editor->left;
    SetScrollInfo(window, SB_HORZ, &info, TRUE);
}

static ViewRow position_caret(HWND window, Editor *editor, View *view, ViewRow first, BOOL reveal)
{
    if (editor->reader) {
        if (reveal && first.block >= 0) {
            ViewRow target = view_at(view, editor->doc->selection.caret, FALSE);
            ViewRow row = first;
            int remaining = editor->height - 2 * editor->pad;
            while (view_start(row) < view_start(target) && remaining > 0) {
                remaining -= view_height(view, row);
                if (!view_next(view, &row))
                    break;
            }
            if (view_start(target) < view_start(first) || remaining < view_height(view, target))
                return target;
        }
        return first;
    }
    Row caret = row_at(view->dc, editor, editor->doc->selection.caret, editor->trailing);
    int x = row_x(view->dc, editor, caret.start, editor->doc->selection.caret);
    int width = max(1, editor->width - 2 * editor->pad);
    int y = editor->origin_y, height = max(editor->row_height, editor->height - 2 * editor->pad);
    ViewRow row;
    if (reveal && editor->typewriter && !editor->dragging) {
        y = (height - editor->row_height) / 2;
        first = row = (ViewRow){.raw = caret, .block = -1};
        editor->origin_y = y;
        while (editor->origin_y > 0 && view_start(first) > 0) {
            ViewRow earlier = view_previous(view, first);
            if (view_start(earlier) >= view_start(first))
                break;
            first = earlier;
            editor->origin_y -= view_height(view, earlier);
        }
        goto place;
    }
    if (reveal && caret.start < view_start(first))
        first = view_boundary(view, caret.start);
    row = first;
    while ((row.block >= 0 || row.raw.start < caret.start) && y < height) {
        y += view_height(view, row);
        if (!view_next(view, &row))
            break;
    }
    if (reveal && y + editor->row_height > height) {
        editor->origin_y = 0;
        first = (ViewRow){.raw = caret, .block = -1};
        y = 0;
        while (view_start(first) > 0) {
            ViewRow earlier = view_previous(view, first);
            int previous_height = view_height(view, earlier);
            if (y + previous_height + editor->row_height > height || view_start(earlier) >= view_start(first))
                break;
            y += previous_height;
            first = earlier;
        }
        row = (ViewRow){.raw = caret, .block = -1};
    }
place:
    if (reveal && !editor->wrap) {
        if (x < editor->left)
            editor->left = x;
        else if (x >= editor->left + width)
            editor->left = x - width + 1;
    }
    if (GetFocus() == window) {
        if (row.block >= 0 || row.raw.start != caret.start || y + editor->row_height <= 0 || y >= height ||
            x < editor->left || x > editor->left + width)
            SetCaretPos(-10, -10);
        else
            SetCaretPos(editor->pad + x - editor->left, editor->pad + y);
    }
    return first;
}

static void refresh(HWND window, Editor *editor, BOOL reveal, BOOL notify)
{
    HDC dc = editor_dc(window, editor);
    View view;
    ViewRow first;
    begin_view(&view, editor, dc);
    first = view_at(&view, min(editor->top, doc_length(editor->doc)), FALSE);
    first = position_caret(window, editor, &view, first, reveal);
    if (!editor->reader || view.rendered)
        editor->top = view_start(first);
    scrollbars(window, editor, &view, first);
    ReleaseDC(window, dc);
    InvalidateRect(window, NULL, FALSE);
    if (notify)
        SendMessageW(GetParent(window), WM_EDITOR_CHANGED, 0, 0);
}

void editor_refresh(HWND window)
{
    Editor *editor = get_editor(window);
    editor->generation++;
    editor->max_width = 0;
    editor->preferred_x = -1;
    editor->trailing = FALSE;
    editor->parse_failed = FALSE;
    queue_parse(window, editor);
    refresh(window, editor, !editor->reader, TRUE);
}

void editor_reset(HWND window)
{
    Editor *editor = get_editor(window);
    editor->top = editor->left = editor->origin_y = 0;
    editor->pending_high = 0;
    markdown_dispose(&editor->markdown);
    image_cache_clear(&editor->images);
    editor->parse_us = editor->layout_us = 0;
    editor->markdown_generation++;
    editor_refresh(window);
}

BOOL editor_document_path(HWND window, const WCHAR *path)
{
    Editor *editor = get_editor(window);
    if (!image_cache_directory(&editor->images, path))
        return FALSE;
    editor->markdown_generation++;
    return TRUE;
}

static void set_selection(HWND window, Editor *editor, int anchor, int caret, BOOL trailing)
{
    doc_break_group(editor->doc);
    editor->doc->selection = (Selection){anchor, caret};
    editor->trailing = trailing;
    editor->pending_high = 0;
    refresh(window, editor, TRUE, TRUE);
}

void editor_select(HWND window, int anchor, int caret)
{
    Editor *editor = get_editor(window);
    editor->preferred_x = -1;
    set_selection(window, editor, anchor, caret, FALSE);
}

void editor_wrap(HWND window, BOOL wrap)
{
    Editor *editor = get_editor(window);
    editor->wrap = wrap;
    editor->left = 0;
    editor_refresh(window);
}

void editor_markdown(HWND window, EditorView view, MarkdownDialect dialect)
{
    Editor *editor = get_editor(window);
    BOOL rendered = view != EDITOR_SOURCE, reader = view == EDITOR_READER;
    if (editor->pretty == rendered && editor->reader == reader && editor->dialect == dialect)
        return;
    if (editor->reader != reader) {
        editor->pending_high = 0;
        editor->origin_y = editor->left = 0;
        if (GetFocus() == window) {
            if (reader) {
                DestroyCaret();
            } else {
                CreateCaret(window, NULL, max(1, MulDiv(1, editor->gdi.dpi, 96)), editor->row_height);
                ShowCaret(window);
            }
        }
    }
    editor->reader = reader;
    editor->pretty = rendered;
    editor->dialect = dialect;
    if (!rendered)
        image_cache_clear(&editor->images);
    if (!rendered && !editor->focus_mode) {
        markdown_dispose(&editor->markdown);
        editor->markdown_generation++;
    }
    if (reader) {
        editor->preferred_x = -1;
        editor->parse_failed = FALSE;
        queue_parse(window, editor);
        refresh(window, editor, FALSE, TRUE);
    } else {
        editor_refresh(window);
    }
}

void editor_modes(HWND window, BOOL typewriter, BOOL focus_mode)
{
    Editor *editor = get_editor(window);
    BOOL center = editor->typewriter != typewriter;
    editor->typewriter = typewriter;
    editor->focus_mode = focus_mode;
    if (!typewriter)
        editor->origin_y = 0;
    if (!focus_mode && !editor->pretty) {
        markdown_dispose(&editor->markdown);
        editor->markdown_generation++;
    }
    editor->parse_failed = FALSE;
    queue_parse(window, editor);
    refresh(window, editor, center, TRUE);
}

BOOL editor_markdown_timing(HWND window, DWORD *parse_us, DWORD *layout_us)
{
    Editor *editor = get_editor(window);
    *parse_us = editor->parse_us;
    *layout_us = editor->layout_us;
    return rendered_ready(editor);
}

static void update_metrics(HWND window, Editor *editor, BOOL reveal)
{
    UINT dpi = max(1, MulDiv(editor->dpi, editor->zoom, 100));
    HDC dc;
    TEXTMETRICW metrics = {0};
    SIZE cell = {0};
    HFONT old = editor->font;
    HFONT stock;

    editor->font = CreateFontW(-MulDiv(10, dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               DEFAULT_QUALITY, FIXED_PITCH | FF_MODERN, L"Courier New");
    if (!editor->reader && GetFocus() == window)
        DestroyCaret();
    if (old)
        DeleteObject(old);
    gdi_drop_fonts(&editor->gdi, dpi);
    editor->markdown_generation++;
    dc = GetDC(window);
    stock = SelectObject(dc, editor->font ? editor->font : GetStockObject(ANSI_FIXED_FONT));
    GetTextMetricsW(dc, &metrics);
    GetTextExtentPoint32W(dc, L"M", 1, &cell);
    SelectObject(dc, stock);
    ReleaseDC(window, dc);
    editor->cell = max(1, cell.cx);
    editor->pad = max(2, MulDiv(5, dpi, 96));
    editor->row_height = max(1, metrics.tmHeight + metrics.tmExternalLeading + MulDiv(2, dpi, 96));
    if (!editor->reader && GetFocus() == window) {
        CreateCaret(window, NULL, max(1, MulDiv(1, dpi, 96)), editor->row_height);
        ShowCaret(window);
    }
    editor->generation++;
    editor->max_width = editor->left = 0;
    editor->preferred_x = -1;
    editor->trailing = FALSE;
    refresh(window, editor, reveal, TRUE);
}

void editor_set_dpi(HWND window, UINT dpi)
{
    Editor *editor = get_editor(window);
    editor->dpi = dpi;
    update_metrics(window, editor, !editor->reader);
}

int editor_zoom_level(HWND window)
{
    return get_editor(window)->zoom;
}

void editor_zoom(HWND window, int direction)
{
    Editor *editor = get_editor(window);
    int zoom = max(EDITOR_ZOOM_MIN, min(EDITOR_ZOOM_MAX, editor->zoom + direction * 10));
    if (zoom != editor->zoom) {
        editor->zoom = zoom;
        update_metrics(window, editor, !editor->reader && editor->typewriter);
    }
}

static BOOL paint_row(HDC dc, const Editor *editor, Row row, int y, int low, int high, BOOL muted)
{
    int x = 0, offset = row.start;
    int right = editor->left + editor->width - editor->pad;
    COLORREF color = muted ? gdi_muted_text(COLOR_WINDOWTEXT, COLOR_WINDOW) : GetSysColor(COLOR_WINDOWTEXT);
    while (offset < row.end && x < right) {
        WCHAR text[128];
        WCHAR ch = doc_unit(editor->doc, offset).ch;
        int next = doc_next(editor->doc, offset);
        int span = advance(dc, editor, offset, next, x);
        int count = 0;
        BOOL selected = offset < high && next > low;
        if (ch >= 32 && ch < 127 && next == offset + 1) {
            text[count++] = ch;
            while (next < row.end && x + span < right && count < (int)ARRAYSIZE(text) &&
                   (next >= low && next < high) == selected) {
                ch = doc_unit(editor->doc, next).ch;
                if (ch < 32 || ch >= 127 || doc_next(editor->doc, next) != next + 1)
                    break;
                text[count++] = ch;
                span += editor->cell;
                next++;
            }
        } else if (ch != L'\t') {
            count = cluster_text(editor, offset, next, text, ARRAYSIZE(text));
        }
        if (x + span > editor->left) {
            RECT cell = {editor->pad + x - editor->left, y,
                         editor->pad + x + span - editor->left, y + editor->row_height};
            SetTextColor(dc, selected ? GetSysColor(COLOR_HIGHLIGHTTEXT) : color);
            SetBkColor(dc, GetSysColor(selected ? COLOR_HIGHLIGHT : COLOR_WINDOW));
            if (!ExtTextOutW(dc, cell.left, y, ETO_OPAQUE, &cell, count ? text : NULL, count, NULL))
                return FALSE;
        }
        x += span;
        offset = next;
    }
    if (!row.wrapped && row.next != -1 && low <= row.end && row.end < high) {
        RECT newline = {editor->pad + x - editor->left, y,
                        editor->pad + x - editor->left + editor->cell, y + editor->row_height};
        if (x < right && !FillRect(dc, &newline, GetSysColorBrush(COLOR_HIGHLIGHT)))
            return FALSE;
    }
    return TRUE;
}

static DWORD elapsed_us(LARGE_INTEGER start)
{
    LARGE_INTEGER finish, frequency;
    if (!start.QuadPart || !QueryPerformanceCounter(&finish) || !QueryPerformanceFrequency(&frequency) ||
        finish.QuadPart < start.QuadPart)
        return 0;
    return (DWORD)((finish.QuadPart - start.QuadPart) * 1000000 / frequency.QuadPart);
}

static void discard_paint_buffer(Editor *editor)
{
    if (editor->paint_dc)
        DeleteDC(editor->paint_dc);
    if (editor->paint_bitmap)
        DeleteObject(editor->paint_bitmap);
    editor->paint_dc = NULL;
    editor->paint_bitmap = NULL;
    editor->paint_width = editor->paint_height = 0;
}

static HDC paint_buffer(Editor *editor, HDC target, int width, int height)
{
    HBITMAP bitmap;
    if (width <= editor->paint_width && height <= editor->paint_height)
        return editor->paint_dc;
    if (!editor->paint_dc)
        editor->paint_dc = CreateCompatibleDC(target);
    if (!editor->paint_dc)
        return NULL;
    width = max(width, editor->paint_width);
    height = max(height, editor->paint_height);
    bitmap = CreateCompatibleBitmap(target, width, height);
    if (!bitmap)
        return NULL;
    if (!SelectObject(editor->paint_dc, bitmap)) {
        DeleteObject(bitmap);
        return NULL;
    }
    if (editor->paint_bitmap)
        DeleteObject(editor->paint_bitmap);
    editor->paint_bitmap = bitmap;
    editor->paint_width = width;
    editor->paint_height = height;
    return editor->paint_dc;
}

static BOOL paint_frame(HDC dc, Editor *editor, const RECT *dirty)
{
    int y = editor->pad + editor->origin_y;
    Selection selection = editor->doc->selection;
    int low = min(selection.anchor, selection.caret);
    int high = max(selection.anchor, selection.caret);
    HFONT old = SelectObject(dc, editor->font ? editor->font : GetStockObject(ANSI_FIXED_FONT));
    View view;
    ViewRow row;
    BOOL complete;
    LARGE_INTEGER began = {0};
    begin_view(&view, editor, dc);
    if (view.rendered)
        QueryPerformanceCounter(&began);
    complete = FillRect(dc, dirty, GetSysColorBrush(COLOR_WINDOW)) != 0;
    IntersectClipRect(dc, editor->pad, 0, editor->width - editor->pad, editor->height);
    row = view_at(&view, min(editor->top, doc_length(editor->doc)), FALSE);
    if (complete && y < dirty->bottom) {
        do {
            int height = view_height(&view, row);
            if (y + height > dirty->top) {
                BOOL muted = !editor->reader && editor->focus_mode &&
                             (view_start(row) < view.focus_start || view_start(row) >= view.focus_end);
                if (row.block < 0 && !editor->reader)
                    complete = paint_row(dc, editor, row.raw, y, low, high, muted);
                else if (row.block >= 0)
                    gdi_draw_markdown(&editor->markdown, &editor->markdown.blocks[row.block],
                                      &row.rendered, &view.metrics, y, low, high, muted);
            }
            y += height;
        } while (complete && y < dirty->bottom && view_next(&view, &row));
    }
    SelectObject(dc, old);
    if (view.rendered && dirty->bottom - dirty->top >= min(40, editor->height))
        editor->layout_us = elapsed_us(began);
    return complete && (!view.rendered || !view.gdi.failed);
}

static void paint(HWND window, Editor *editor)
{
    PAINTSTRUCT paint = {0};
    HDC target = BeginPaint(window, &paint);
    RECT *dirty = &paint.rcPaint;
    int width = dirty->right - dirty->left, height = dirty->bottom - dirty->top;
    if (target && width > 0 && height > 0) {
        HDC dc = paint_buffer(editor, target, width, height);
        int saved = dc ? SaveDC(dc) : 0;
        if (saved) {
            if (SetViewportOrgEx(dc, -dirty->left, -dirty->top, NULL) &&
                IntersectClipRect(dc, dirty->left, dirty->top, dirty->right, dirty->bottom) > NULLREGION &&
                paint_frame(dc, editor, dirty)) {
                BitBlt(target, dirty->left, dirty->top, width, height, dc, dirty->left, dirty->top, SRCCOPY);
            }
            RestoreDC(dc, saved);
        }
    }
    /* A failed buffer allocation leaves the previous frame intact. */
    EndPaint(window, &paint);
}

static void set_top(HWND window, Editor *editor, int amount)
{
    if (!amount)
        return;
    HDC dc = editor_dc(window, editor);
    View view;
    ViewRow row;
    int height = max(1, editor->height - 2 * editor->pad), hidden = 0;
    BOOL tall_table;
    begin_view(&view, editor, dc);
    row = view_at(&view, editor->top, FALSE);
    tall_table = row.block >= 0 && editor->markdown.blocks[row.block].kind == MARKDOWN_TABLE &&
                 row.rendered.height > height;
    if (tall_table)
        hidden = max(0, -editor->origin_y);
    while (amount) {
        if (amount > 0 && tall_table && hidden + height < row.rendered.height) {
            hidden = min(row.rendered.height - height, hidden + editor->row_height);
        } else if (amount < 0 && hidden) {
            hidden = max(0, hidden - editor->row_height);
        } else {
            if (amount > 0) {
                if (!view_next(&view, &row))
                    break;
            } else {
                ViewRow previous = view_previous(&view, row);
                if (view_start(previous) >= view_start(row))
                    break;
                row = previous;
            }
            tall_table = row.block >= 0 && editor->markdown.blocks[row.block].kind == MARKDOWN_TABLE &&
                         row.rendered.height > height;
            hidden = amount < 0 && tall_table ? row.rendered.height - height : 0;
        }
        amount += amount < 0 ? 1 : -1;
    }
    editor->top = view_start(row);
    editor->origin_y = -hidden;
    ReleaseDC(window, dc);
    refresh(window, editor, FALSE, FALSE);
}

static void scroll(HWND window, Editor *editor, UINT bar, UINT command)
{
    SCROLLINFO info = {.cbSize = sizeof(info), .fMask = SIF_TRACKPOS};
    int page = visible_rows(editor);
    if (command == SB_ENDSCROLL)
        return;
    if (bar == SB_VERT) {
        switch (command) {
        case SB_LINEUP: set_top(window, editor, -1); return;
        case SB_LINEDOWN: set_top(window, editor, 1); return;
        case SB_PAGEUP: set_top(window, editor, -page); return;
        case SB_PAGEDOWN: set_top(window, editor, page); return;
        case SB_TOP: editor->top = editor->origin_y = 0; break;
        case SB_BOTTOM: editor->origin_y = 0; editor->top = doc_length(editor->doc); break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION:
            GetScrollInfo(window, bar, &info);
            editor->top = info.nTrackPos;
            editor->origin_y = 0;
            break;
        }
    } else if (!editor->wrap && !editor->reader) {
        int width = max(1, editor->width - 2 * editor->pad);
        switch (command) {
        case SB_LINELEFT: editor->left -= 4 * editor->cell; break;
        case SB_LINERIGHT: editor->left += 4 * editor->cell; break;
        case SB_PAGELEFT: editor->left -= width; break;
        case SB_PAGERIGHT: editor->left += width; break;
        case SB_LEFT: editor->left = 0; break;
        case SB_RIGHT: editor->left = editor->max_width; break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION:
            GetScrollInfo(window, bar, &info);
            editor->left = info.nTrackPos;
            break;
        }
        editor->left = max(0, min(editor->left, editor->max_width - width + 1));
    }
    refresh(window, editor, FALSE, FALSE);
}

static void mouse_select(HWND window, Editor *editor, LPARAM coords, BOOL extend)
{
    int x = (short)LOWORD(coords), y = (short)HIWORD(coords);
    int remaining, offset;
    BOOL trailing;
    HDC dc;
    View view;
    ViewRow row;
    if (extend && y < 0)
        set_top(window, editor, -1);
    else if (extend && y >= editor->height)
        set_top(window, editor, 1);
    dc = editor_dc(window, editor);
    begin_view(&view, editor, dc);
    row = view_at(&view, editor->top, FALSE);
    remaining = max(0, min(y, editor->height - 1) - editor->pad - editor->origin_y);
    while (remaining >= view_height(&view, row)) {
        remaining -= view_height(&view, row);
        if (!view_next(&view, &row))
            break;
    }
    offset = view_hit(&view, row, x, remaining, &trailing);
    ReleaseDC(window, dc);
    editor->preferred_x = -1;
    set_selection(window, editor, extend ? editor->doc->selection.anchor : offset,
                  offset, trailing);
}

static int word_move(const Document *doc, int offset, BOOL right)
{
    int length = doc_length(doc);
    if (right) {
        while (offset < length && doc_word_char(doc_unit(doc, offset).ch))
            offset = doc_next(doc, offset);
        while (offset < length && !doc_word_char(doc_unit(doc, offset).ch))
            offset = doc_next(doc, offset);
    } else {
        while (offset && !doc_word_char(doc_unit(doc, offset - 1).ch))
            offset = doc_previous(doc, offset);
        while (offset && doc_word_char(doc_unit(doc, offset - 1).ch))
            offset = doc_previous(doc, offset);
    }
    return offset;
}

static void replace(HWND window, Editor *editor, int start, int end, const DocUnit *text, int count, int group)
{
    if (doc_replace(editor->doc, start, end, text, count, group))
        editor_refresh(window);
    else
        MessageBoxW(window, L"The edit could not fit in memory or exceeds the document size limit.",
                    L"Rhapsody", MB_OK | MB_ICONWARNING);
}

static void insert(HWND window, Editor *editor, const DocUnit *text, int count, int group)
{
    Selection selection = editor->doc->selection;
    replace(window, editor, min(selection.anchor, selection.caret),
            max(selection.anchor, selection.caret), text, count, group);
}

static void remove_selection(HWND window, Editor *editor, BOOL backward, BOOL word)
{
    Document *doc = editor->doc;
    Selection selection = doc->selection;
    int start = min(selection.anchor, selection.caret), end = max(selection.anchor, selection.caret);
    int group = EDIT_ATOMIC;
    if (start == end) {
        if (backward)
            start = word ? word_move(doc, start, FALSE) : doc_previous(doc, start);
        else
            end = word ? word_move(doc, end, TRUE) : doc_next(doc, end);
        if (!word)
            group = backward ? EDIT_BACKSPACE : EDIT_DELETE;
    }
    if (start != end)
        replace(window, editor, start, end, NULL, 0, group);
}

static void input_text(HWND window, Editor *editor, const WCHAR *text, int count)
{
    DocUnit *units;
    int length;
    if (!doc_from_utf16(text, count, editor->doc->default_eol, &units, &length)) {
        MessageBoxW(window, L"The text is too large to insert.", L"Rhapsody", MB_OK | MB_ICONWARNING);
        return;
    }
    if (length)
        insert(window, editor, units, length, EDIT_ATOMIC);
    free(units);
}

static void character(HWND window, Editor *editor, WCHAR ch)
{
    DocUnit units[2];
    int length = 0, group = EDIT_TYPING;
    if (ch >= 0xd800 && ch <= 0xdbff) {
        editor->pending_high = ch;
        return;
    }
    if (ch >= 0xdc00 && ch <= 0xdfff) {
        if (editor->pending_high)
            units[length++] = (DocUnit){editor->pending_high, 0};
        else
            ch = 0xfffd;
    }
    editor->pending_high = 0;
    if (ch == L'\r') {
        units[length++] = (DocUnit){L'\n', editor->doc->default_eol};
        group = EDIT_ATOMIC;
    } else if (ch == L'\t' || ch >= 32) {
        units[length++] = (DocUnit){ch, 0};
    }
    if (length)
        insert(window, editor, units, length, group);
}

static void composition_position(HWND window)
{
    HIMC context = ImmGetContext(window);
    if (context) {
        COMPOSITIONFORM form = {0};
        form.dwStyle = CFS_POINT;
        GetCaretPos(&form.ptCurrentPos);
        ImmSetCompositionWindow(context, &form);
        ImmReleaseContext(window, context);
    }
}

static BOOL composition_result(HWND window, Editor *editor)
{
    HIMC context = ImmGetContext(window);
    LONG bytes;
    WCHAR *text;
    BOOL handled = FALSE;
    if (!context)
        return FALSE;
    bytes = ImmGetCompositionStringW(context, GCS_RESULTSTR, NULL, 0);
    if (bytes > 0 && !(bytes % sizeof(WCHAR))) {
        text = malloc(bytes);
        if (text) {
            if (ImmGetCompositionStringW(context, GCS_RESULTSTR, text, bytes) == bytes) {
                input_text(window, editor, text, bytes / sizeof(WCHAR));
                handled = TRUE;
            }
            free(text);
        }
    }
    ImmReleaseContext(window, context);
    return handled;
}

static BOOL copy_selection(HWND window, Editor *editor)
{
    Selection selection = editor->doc->selection;
    int offset = min(selection.anchor, selection.caret), end = max(selection.anchor, selection.caret);
    HGLOBAL memory;
    WCHAR *text;
    int used = 0;
    BOOL copied = FALSE;
    if (offset == end || !OpenClipboard(window))
        return FALSE;
    memory = GlobalAlloc(GMEM_MOVEABLE, ((size_t)(end - offset) * 2 + 1) * sizeof(WCHAR));
    if (memory && (text = GlobalLock(memory)) != NULL) {
        for (; offset < end; offset++) {
            WCHAR ch = doc_unit(editor->doc, offset).ch;
            if (ch == L'\n')
                text[used++] = L'\r';
            text[used++] = ch ? ch : 0xfffd;
        }
        text[used] = 0;
        GlobalUnlock(memory);
        copied = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory) != NULL;
    }
    if (memory && !copied)
        GlobalFree(memory);
    CloseClipboard();
    return copied;
}

static void paste(HWND window, Editor *editor)
{
    HGLOBAL memory;
    const WCHAR *text;
    WCHAR *copy = NULL;
    SIZE_T length = 0;
    if (!OpenClipboard(window))
        return;
    memory = GetClipboardData(CF_UNICODETEXT);
    if (memory && (text = GlobalLock(memory)) != NULL) {
        SIZE_T maximum = min(GlobalSize(memory) / sizeof(WCHAR), DOC_LIMIT + 1);
        while (length < maximum && text[length])
            length++;
        if (length && length < maximum) {
            copy = malloc(length * sizeof(*copy));
            if (copy)
                CopyMemory(copy, text, length * sizeof(*copy));
        }
        GlobalUnlock(memory);
    }
    CloseClipboard();
    if (copy) {
        input_text(window, editor, copy, (int)length);
        free(copy);
    } else if (length) {
        MessageBoxW(window, L"The clipboard text could not be read.", L"Rhapsody", MB_OK | MB_ICONWARNING);
    }
}

static BOOL navigate(HWND window, Editor *editor, WPARAM key)
{
    Document *doc = editor->doc;
    Selection selection = doc->selection;
    int offset = selection.caret;
    BOOL shift = GetKeyState(VK_SHIFT) < 0, control = GetKeyState(VK_CONTROL) < 0;
    BOOL trailing = FALSE;
    if (editor->reader && !shift) {
        switch (key) {
        case VK_UP:
        case VK_DOWN:
            set_top(window, editor, key == VK_UP ? -1 : 1);
            return TRUE;
        case VK_PRIOR:
        case VK_NEXT:
            set_top(window, editor, (key == VK_PRIOR ? -1 : 1) * visible_rows(editor));
            return TRUE;
        case VK_HOME:
        case VK_END:
            scroll(window, editor, SB_VERT, key == VK_HOME ? SB_TOP : SB_BOTTOM);
            return TRUE;
        }
    }
    if (key == VK_LEFT || key == VK_RIGHT) {
        if (!shift && !control && selection.anchor != offset)
            offset = key == VK_LEFT ? min(selection.anchor, offset) : max(selection.anchor, offset);
        else if (control)
            offset = word_move(doc, offset, key == VK_RIGHT);
        else
            offset = key == VK_LEFT ? doc_previous(doc, offset) : doc_next(doc, offset);
        editor->preferred_x = -1;
    } else if (key == VK_HOME || key == VK_END || key == VK_UP || key == VK_DOWN ||
               key == VK_PRIOR || key == VK_NEXT) {
        HDC dc = editor_dc(window, editor);
        View view;
        ViewRow position;
        begin_view(&view, editor, dc);
        position = view_at(&view, offset, editor->trailing);
        if (!editor->reader && position.block >= 0)
            position = (ViewRow){.raw = row_at(dc, editor, offset, editor->trailing), .block = -1};
        if (key == VK_HOME || key == VK_END) {
            if (key == VK_HOME)
                offset = control ? 0 : view_start(position);
            else
                offset = control ? doc_length(doc) : position.block < 0 ? position.raw.end : position.rendered.end;
            trailing = key == VK_END && !control && position.block < 0 && position.raw.wrapped;
            editor->preferred_x = -1;
        } else {
            BOOL up = key == VK_UP || key == VK_PRIOR;
            int steps = key == VK_PRIOR || key == VK_NEXT ? visible_rows(editor) : 1;
            if (editor->preferred_x < 0)
                editor->preferred_x = position.block >= 0 ? editor->pad :
                                      editor->pad + row_x(dc, editor, position.raw.start, offset) - editor->left;
            while (steps--) {
                if (up) {
                    if (!view_start(position))
                        break;
                    position = view_previous(&view, position);
                } else if (!view_next(&view, &position)) {
                    break;
                }
            }
            offset = view_hit(&view, position, editor->preferred_x, 0, &trailing);
        }
        ReleaseDC(window, dc);
    } else if (key == VK_BACK || key == VK_DELETE) {
        if (!editor->reader)
            remove_selection(window, editor, key == VK_BACK, control);
        return TRUE;
    } else {
        return FALSE;
    }
    set_selection(window, editor, shift ? selection.anchor : offset, offset, trailing);
    return TRUE;
}

static LRESULT CALLBACK editor_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    Editor *editor = get_editor(window);
    if (message == WM_NCCREATE) {
        editor = calloc(1, sizeof(*editor));
        if (!editor)
            return FALSE;
        editor->doc = (Document *)((const CREATESTRUCTW *)lparam)->lpCreateParams;
        editor->wrap = TRUE;
        editor->zoom = 100;
        editor->row_height = editor->cell = 1;
        editor->generation = 1;
        editor->markdown_generation = 1;
        SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)editor);
    }
    if (!editor)
        return DefWindowProcW(window, message, wparam, lparam);
    switch (message) {
    case WM_NCDESTROY:
        discard_paint_buffer(editor);
        if (editor->font)
            DeleteObject(editor->font);
        gdi_drop_fonts(&editor->gdi, 96);
        image_cache_clear(&editor->images);
        markdown_dispose(&editor->markdown);
        free(editor);
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        break;
    case WM_ERASEBKGND:
        return TRUE;
    case WM_PAINT:
        paint(window, editor);
        return 0;
    case WM_DISPLAYCHANGE:
        discard_paint_buffer(editor);
        InvalidateRect(window, NULL, FALSE);
        return 0;
    case WM_PARSE_MARKDOWN:
        editor->parse_pending = FALSE;
        if ((editor->pretty || editor->focus_mode) && !model_ready(editor)) {
            LARGE_INTEGER began = {0};
            QueryPerformanceCounter(&began);
            editor->parse_failed = !markdown_parse(&editor->markdown, editor->doc, editor->dialect);
            editor->parse_us = elapsed_us(began);
            editor->markdown_generation++;
            refresh(window, editor, !editor->reader && GetFocus() == window, TRUE);
        }
        return 0;
    case WM_SIZE: {
        RECT client;
        GetClientRect(window, &client);
        if (editor->width != client.right || editor->height != client.bottom) {
            discard_paint_buffer(editor);
            if (editor->width != client.right) {
                editor->generation++;
                editor->markdown_generation++;
            }
            editor->width = client.right;
            editor->height = client.bottom;
            refresh(window, editor, !editor->reader && GetFocus() == window, FALSE);
        }
        return 0;
    }
    case WM_SETFOCUS:
        if (!editor->reader) {
            CreateCaret(window, NULL, max(1, MulDiv(1, editor->gdi.dpi, 96)), editor->row_height);
            ShowCaret(window);
        }
        refresh(window, editor, !editor->reader, TRUE);
        return 0;
    case WM_KILLFOCUS:
        DestroyCaret();
        editor->pending_high = 0;
        doc_break_group(editor->doc);
        return 0;
    case WM_IME_STARTCOMPOSITION:
        if (editor->reader)
            return 0;
        composition_position(window);
        break;
    case WM_IME_COMPOSITION:
        if (editor->reader)
            return 0;
        if ((lparam & GCS_RESULTSTR) && composition_result(window, editor)) {
            lparam &= ~GCS_RESULTSTR;
            if (!lparam)
                return 0;
        }
        break;
    case WM_KEYDOWN:
        if (navigate(window, editor, wparam))
            return 0;
        break;
    case WM_CHAR:
        if (!editor->reader && (GetKeyState(VK_CONTROL) >= 0 || GetKeyState(VK_MENU) < 0))
            character(window, editor, (WCHAR)wparam);
        return 0;
    case WM_LBUTTONDOWN:
        SetFocus(window);
        SetCapture(window);
        editor->dragging = TRUE;
        mouse_select(window, editor, lparam, (wparam & MK_SHIFT) != 0);
        return 0;
    case WM_MOUSEMOVE:
        if (editor->dragging)
            mouse_select(window, editor, lparam, TRUE);
        return 0;
    case WM_LBUTTONUP:
        if (editor->dragging) {
            editor->dragging = FALSE;
            ReleaseCapture();
            if (editor->typewriter && !editor->reader)
                refresh(window, editor, TRUE, FALSE);
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (editor->dragging) {
            editor->dragging = FALSE;
            if (editor->typewriter && !editor->reader)
                refresh(window, editor, TRUE, FALSE);
        }
        return 0;
    case WM_MOUSEWHEEL: {
        static int wheel;
        UINT lines = 3;
        wheel += (short)HIWORD(wparam);
        SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
        set_top(window, editor, -(wheel / WHEEL_DELTA) *
                (lines == WHEEL_PAGESCROLL ? visible_rows(editor) : (int)lines));
        wheel %= WHEEL_DELTA;
        return 0;
    }
    case WM_VSCROLL:
    case WM_HSCROLL:
        scroll(window, editor, message == WM_VSCROLL ? SB_VERT : SB_HORZ, LOWORD(wparam));
        return 0;
    case WM_COPY:
        return copy_selection(window, editor);
    case WM_CUT:
        if (!editor->reader && copy_selection(window, editor))
            remove_selection(window, editor, FALSE, FALSE);
        return 0;
    case WM_PASTE:
        if (editor->reader)
            return 0;
        if (IsClipboardFormatAvailable(CF_DIB))
            SendMessageW(GetParent(window), WM_EDITOR_PASTE_IMAGE, 0, 0);
        else
            paste(window, editor);
        return 0;
    case WM_CLEAR:
        if (!editor->reader && editor->doc->selection.anchor != editor->doc->selection.caret)
            remove_selection(window, editor, FALSE, FALSE);
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

BOOL editor_register(HINSTANCE instance)
{
    WNDCLASSW cls = {0};
    cls.hInstance = instance;
    cls.lpfnWndProc = editor_proc;
    cls.hCursor = LoadCursorW(NULL, IDC_IBEAM);
    cls.lpszClassName = editor_class;
    return RegisterClassW(&cls) != 0;
}

HWND editor_create(HWND parent, HINSTANCE instance, Document *doc, UINT dpi)
{
    HWND window = CreateWindowExW(WS_EX_CLIENTEDGE, editor_class, NULL,
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | WS_HSCROLL,
                                  0, 0, 0, 0, parent, NULL, instance, doc);
    if (window)
        editor_set_dpi(window, dpi);
    return window;
}
