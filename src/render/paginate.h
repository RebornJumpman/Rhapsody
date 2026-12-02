#ifndef RHAPSODY_PAGINATE_H
#define RHAPSODY_PAGINATE_H

#include "layout.h"

typedef struct {
    const RenderMetrics *metrics;
    void *context;
    int height, gap;
    BOOL (*begin)(void *, int);
    BOOL (*row)(void *, const MarkdownBlock *, const MarkdownRow *, int);
    BOOL (*end)(void *, int);
    int last_page; /* Zero means the end of the document. */
} PageTarget;

BOOL paginate_markdown(const Markdown *md, const PageTarget *target);

#endif
