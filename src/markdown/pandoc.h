#ifndef RHAPSODY_PANDOC_H
#define RHAPSODY_PANDOC_H

#include "markdown.h"

typedef struct {
    MarkdownKind kind;
    int start, end, label_start, label_end, first_body, number;
} PandocBlock;

typedef struct { int start, end; } PandocRange;

typedef struct {
    WCHAR *masked;
    PandocBlock *blocks;
    int count, capacity, next_note;
    int *note_index;
    int note_slots;
    PandocRange *code;
    int code_count, code_capacity;
} Pandoc;

BOOL pandoc_protect_code(Pandoc *pandoc, int start, int end);
BOOL pandoc_prepare(Pandoc *pandoc, Markdown *md, const Document *doc);
void pandoc_dispose(Pandoc *pandoc);
int pandoc_note(Pandoc *pandoc, const WCHAR *source, int label, int end);
BOOL pandoc_id(WCHAR ch);

#endif
