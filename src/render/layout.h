#ifndef RHAPSODY_LAYOUT_H
#define RHAPSODY_LAYOUT_H

#include "../markdown/markdown.h"

typedef struct { int run, offset; } InlinePosition;

typedef struct {
    InlinePosition first, stop, next;
    int start, end, indent, height, width;
    BOOL more;
} MarkdownRow;

typedef struct {
    void *context;
    int width, em, pad;
    int (*measure)(void *, const MarkdownBlock *, const MarkdownRun *, const WCHAR *, int);
    int (*height)(void *, const MarkdownBlock *);
    BOOL (*image_size)(void *, const Markdown *, const MarkdownRun *, int, SIZE *);
} RenderMetrics;

typedef struct {
    const MarkdownRun *run;
    const WCHAR *text;
    int count, x, width, height, start, end, y, line_height;
    BOOL clipped;
} PositionedText;

typedef void (*TextVisitor)(const PositionedText *, void *);

MarkdownRow markdown_layout_row(const Markdown *, const MarkdownBlock *, InlinePosition, const RenderMetrics *);
void markdown_visit_row(const Markdown *, const MarkdownBlock *, const MarkdownRow *,
                        const RenderMetrics *, TextVisitor, void *);
int markdown_hit(const Markdown *, const MarkdownBlock *, const MarkdownRow *, const RenderMetrics *, int x, int y);
int markdown_column_edge(const MarkdownBlock *, const MarkdownRow *, int column);

#endif
