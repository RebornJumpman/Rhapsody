#include "layout.h"
#include <limits.h>

static BOOL before(InlinePosition a, InlinePosition b)
{
    return a.run < b.run || (a.run == b.run && a.offset < b.offset);
}

static InlinePosition step(InlinePosition offset, const MarkdownRun *run, int size)
{
    if (offset.offset + size < run->length)
        offset.offset += size;
    else
        offset = (InlinePosition){offset.run + 1, 0};
    return offset;
}

static int source_position(const MarkdownRun *run, int offset, BOOL end)
{
    if (run->source)
        return run->start + offset;
    if (run->length > 1 && offset > 0 && offset * 2 < run->length)
        return run->start;
    return end || offset ? run->end : run->start;
}

static int cluster_size(const WCHAR *text, int available)
{
    int count = 1;
    if (available >= 2 && text[0] >= 0xd800 && text[0] <= 0xdbff &&
        text[1] >= 0xdc00 && text[1] <= 0xdfff)
        count = 2;
    while (count < available && text[count] >= 0x300) {
        WORD kind;
        if (!GetStringTypeW(CT_CTYPE3, text + count, 1, &kind) || !(kind & (C3_NONSPACING | C3_VOWELMARK)))
            break;
        count++;
    }
    return count;
}

static int glyph_width(const RenderMetrics *metrics, const MarkdownBlock *block, const MarkdownRun *run,
                       const WCHAR *text, int count, int x)
{
    if (*text == L'\t') {
        int tab = 4 * metrics->em;
        return tab - x % tab;
    }
    return max(1, metrics->measure(metrics->context, block, run, text, count));
}

int markdown_column_edge(const MarkdownBlock *block, const MarkdownRow *row, int column)
{
    return (int)((long long)row->width * column / max(1, block->level));
}

static BOOL measure_image(const Markdown *md, const MarkdownRun *run, int width,
                          const RenderMetrics *metrics, SIZE *size)
{
    return run->kind == RUN_IMAGE && run->image_after && width > 0 && metrics->image_size &&
           metrics->image_size(metrics->context, md, run, width, size);
}

typedef struct {
    InlinePosition end;
    int width, height;
} CellLine;

static PositionedText measure_piece(const Markdown *md, const MarkdownBlock *block, const RenderMetrics *metrics,
                                    InlinePosition at, int width, int x, InlinePosition *next)
{
    const MarkdownRun *run = &md->runs[at.run];
    const WCHAR *text = markdown_text(md, run) + at.offset;
    SIZE image;
    BOOL picture = measure_image(md, run, width, metrics, &image);
    int count = picture ? 0 : cluster_size(text, run->length - at.offset);
    int advance = picture ? image.cx : glyph_width(metrics, block, run, text, count, x);
    *next = picture ? (InlinePosition){run->image_after, 0} : step(at, run, count);
    return (PositionedText){run, text, count, 0, advance, picture ? image.cy : 0,
                            picture ? run->start : source_position(run, at.offset, FALSE),
                            picture ? run->end : source_position(run, at.offset + count, TRUE), 0, 0, FALSE};
}

static CellLine cell_line(const Markdown *md, const MarkdownBlock *block, const RenderMetrics *metrics,
                          InlinePosition first, int stop, int width, int base_height)
{
    CellLine line = {first, 0, base_height}, word_break = line;
    while (line.end.run < stop) {
        const MarkdownRun *run = &md->runs[line.end.run];
        InlinePosition next;
        PositionedText piece;
        if (!run->length) {
            line.end = step(line.end, run, 0);
            continue;
        }
        piece = measure_piece(md, block, metrics, line.end, width, line.width, &next);
        if (line.width && piece.width > width - line.width)
            return before(first, word_break.end) ? word_break : line;
        line.end = next;
        line.width += min(width, piece.width);
        line.height = max(line.height, piece.height);
        if (piece.height || *piece.text == L' ' || *piece.text == L'\t')
            word_break = line;
    }
    return line;
}

static int table_cells(const Markdown *md, const MarkdownBlock *block, const MarkdownRow *row,
                       const RenderMetrics *metrics, TextVisitor visitor, void *context)
{
    int first = row->first.run, stop = row->stop.run, column = 0;
    int base_height = max(1, metrics->height(metrics->context, block));
    int padding_y = max(1, metrics->pad / 2), height = base_height + padding_y;
    while (first < stop && column < block->level) {
        int marker = first;
        int left = markdown_column_edge(block, row, column);
        int width = markdown_column_edge(block, row, ++column) - left;
        int pad = min(metrics->pad, max(0, (width - 1) / 2));
        int available = width - 2 * pad, y = padding_y;
        InlinePosition offset = {first, 0};
        while (marker < stop && md->runs[marker].kind != RUN_CELL)
            marker++;
        while (available > 0 && offset.run < marker) {
            CellLine line = cell_line(md, block, metrics, offset, marker, available, base_height);
            if (visitor) {
                int alignment = marker == stop ? CELL_LEFT : md->runs[marker].alignment;
                int shift = alignment == CELL_LEFT ? 0 :
                            (available - line.width) / (alignment == CELL_CENTER ? 2 : 1);
                int used = 0;
                while (before(offset, line.end)) {
                    const MarkdownRun *run = &md->runs[offset.run];
                    PositionedText piece;
                    InlinePosition next;
                    if (!run->length) {
                        offset = step(offset, run, 0);
                        continue;
                    }
                    piece = measure_piece(md, block, metrics, offset, available, used, &next);
                    piece.x = metrics->pad + row->indent + left + pad + shift + used;
                    piece.clipped = piece.width > available - used;
                    piece.width = min(piece.width, available - used);
                    piece.y = y;
                    piece.line_height = line.height;
                    visitor(&piece, context);
                    used += piece.width;
                    offset = next;
                }
            }
            offset = line.end;
            y += line.height;
        }
        height = max(height, y);
        first = marker + 1;
    }
    return height + padding_y;
}

MarkdownRow markdown_layout_row(const Markdown *md, const MarkdownBlock *block, InlinePosition first,
                                const RenderMetrics *metrics)
{
    InlinePosition offset = first;
    InlinePosition last_space = first;
    int limit = block->first_run + block->run_count;
    int x = 0, space_height;
    MarkdownRow row = {0};
    row.first = first;
    row.start = first.run == block->first_run && !first.offset ? block->start :
                source_position(&md->runs[first.run], first.offset, FALSE);
    row.indent = min((block->quote_depth + block->list_depth) * metrics->em * 2, metrics->width / 3);
    row.width = max(metrics->em, metrics->width - row.indent - 2 * metrics->pad);
    row.height = max(1, metrics->height(metrics->context, block));
    if (block->kind == MARKDOWN_TABLE) {
        while (offset.run < limit && md->runs[offset.run].kind != RUN_BREAK)
            offset.run++;
        row.stop = offset;
        row.next = (InlinePosition){min(limit, offset.run + 1), 0};
        row.height = table_cells(md, block, &row, metrics, NULL, NULL);
        goto finish;
    }
    space_height = row.height;
    while (offset.run < limit) {
        const MarkdownRun *run = &md->runs[offset.run];
        const WCHAR *text;
        int size, width;
        SIZE image;
        BOOL picture;
        if (run->kind == RUN_BREAK) {
            row.stop = offset;
            row.next = step(offset, run, 0);
            goto finish;
        }
        if (!run->length) {
            offset = step(offset, run, run->length);
            continue;
        }
        picture = measure_image(md, run, row.width, metrics, &image);
        text = markdown_text(md, run) + offset.offset;
        size = picture ? 1 : cluster_size(text, run->length - offset.offset);
        width = picture ? image.cx : glyph_width(metrics, block, run, text, size, x);
        if (x && x + width > row.width) {
            if (before(first, last_space)) {
                offset = last_space;
                row.height = space_height;
            }
            break;
        }
        x += width;
        if (picture)
            row.height = max(row.height, image.cy + metrics->pad);
        offset = picture ? (InlinePosition){run->image_after, 0} : step(offset, run, size);
        if (picture || *text == L' ' || *text == L'\t') {
            last_space = offset;
            space_height = row.height;
        }
    }
    row.stop = row.next = offset;
finish:
    row.more = row.next.run < limit;
    row.end = row.more ? source_position(&md->runs[row.next.run], row.next.offset, FALSE) : block->end;
    return row;
}

void markdown_visit_row(const Markdown *md, const MarkdownBlock *block, const MarkdownRow *row,
                        const RenderMetrics *metrics, TextVisitor visitor, void *context)
{
    InlinePosition offset = row->first;
    int x = 0;
    if (block->kind == MARKDOWN_TABLE) {
        table_cells(md, block, row, metrics, visitor, context);
        return;
    }
    while (before(offset, row->stop)) {
        const MarkdownRun *run = &md->runs[offset.run];
        PositionedText piece;
        InlinePosition next;
        if (!run->length) {
            offset = step(offset, run, 0);
            continue;
        }
        piece = measure_piece(md, block, metrics, offset, row->width, x, &next);
        piece.x = row->indent + metrics->pad + x;
        piece.line_height = row->height;
        visitor(&piece, context);
        x += piece.width;
        offset = next;
    }
}

typedef struct {
    int x, y, found, distance, vertical;
} Hit;

static void hit_position(const PositionedText *piece, void *context)
{
    Hit *hit = context;
    BOOL after = hit->x - piece->x >= piece->width / 2;
    int distance = hit->x - (piece->x + (after ? piece->width : 0));
    if (distance < 0)
        distance = -distance;
    int vertical = max(piece->y - hit->y, hit->y - (piece->y + piece->line_height - 1));
    vertical = max(0, vertical);
    if (vertical < hit->vertical || (vertical == hit->vertical && distance < hit->distance)) {
        hit->vertical = vertical;
        hit->distance = distance;
        hit->found = after ? piece->end : piece->start;
    }
}

int markdown_hit(const Markdown *md, const MarkdownBlock *block, const MarkdownRow *row,
                 const RenderMetrics *metrics, int x, int y)
{
    Hit hit = {x, y, row->start, INT_MAX, INT_MAX};
    if (x > row->indent + metrics->pad)
        markdown_visit_row(md, block, row, metrics, hit_position, &hit);
    return min(block->end - (md->source[block->end - 1] == L'\n'), max(block->start, hit.found));
}
