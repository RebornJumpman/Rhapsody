#ifndef RHAPSODY_MARKDOWN_H
#define RHAPSODY_MARKDOWN_H

#include "../document/document.h"

typedef enum { MD_COMMONMARK, MD_GFM, MD_PANDOC, MD_DIALECT_COUNT } MarkdownDialect;

typedef enum {
    MARKDOWN_PARAGRAPH, MARKDOWN_HEADING, MARKDOWN_CODE, MARKDOWN_RULE,
    MARKDOWN_TABLE, MARKDOWN_HTML, MARKDOWN_METADATA, MARKDOWN_FOOTNOTE,
    MARKDOWN_DEFINITION, MARKDOWN_MATH
} MarkdownKind;

enum {
    MD_BOLD = 1, MD_ITALIC = 2, MD_MONO = 4, MD_STRIKE = 8,
    MD_LINK = 16, MD_PICTURE = 32, MD_MATH = 64
};

enum { RUN_TEXT, RUN_BREAK, RUN_CELL, RUN_NOTE, RUN_ROW, RUN_IMAGE };
enum { CELL_LEFT, CELL_CENTER, CELL_RIGHT };

typedef struct {
    int start, end;
    int text, length;
    int destination, destination_length;
    int image_after;
    unsigned short style;
    unsigned char kind, source, alignment;
} MarkdownRun;

typedef struct {
    int start, end, first_run, run_count, node;
    MarkdownKind kind;
    unsigned short level, quote_depth, list_depth;
} MarkdownBlock;

typedef enum {
    MD_NODE_DOCUMENT, MD_NODE_QUOTE, MD_NODE_UNORDERED, MD_NODE_ORDERED, MD_NODE_ITEM, MD_NODE_LEAF,
    MD_NODE_TABLE_HEAD, MD_NODE_TABLE_BODY, MD_NODE_TABLE_ROW, MD_NODE_TABLE_HEADER, MD_NODE_TABLE_CELL
} MarkdownNodeKind;

typedef struct {
    int parent, first_child, last_child, next_sibling;
    int start, end, first_run, run_count, block, detail;
    MarkdownNodeKind kind;
} MarkdownNode;

typedef struct {
    WCHAR *source, *strings;
    MarkdownBlock *blocks;
    MarkdownRun *runs;
    MarkdownNode *nodes;
    int length, block_count, run_count, string_count;
    int block_capacity, run_capacity, string_capacity;
    int node_count, node_capacity, root;
    int title_start, title_end;
    unsigned long long revision;
    MarkdownDialect dialect;
} Markdown;

BOOL markdown_parse(Markdown *result, const Document *doc, MarkdownDialect dialect);
void markdown_dispose(Markdown *md);
int markdown_block_at(const Markdown *md, int offset);
int markdown_lower_bound(const Markdown *md, int offset);
const WCHAR *markdown_text(const Markdown *md, const MarkdownRun *run);

#endif
