#include "markdown.h"
#include "pandoc.h"
#include "../../third_party/md4c/src/md4c.h"
#include "../../third_party/md4c/src/entity.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    unsigned number, next;
    WCHAR task;
    BOOL ordered, first;
} List;

typedef struct {
    Markdown *md;
    Pandoc *pandoc;
    const WCHAR *text;
    const int *offsets;
    int length, base, position, end, current, parent, quote;
    int list_count, list_capacity;
    List *lists;
    unsigned style, base_style, depth[7];
    int href, href_length, image, image_length, image_run, math_start;
    int math_depth, cell_end, cell_align, row_start, row_end, inline_code_start;
    BOOL table_header, ranges_only, fragment;
} Builder;

static BOOL grow(void **items, int *capacity, int needed, size_t item_size)
{
    int next;
    void *result;
    if (*capacity >= needed)
        return TRUE;
    next = *capacity ? *capacity : 16;
    while (next < needed)
        next += next / 2;
    if ((size_t)next > ((size_t)-1) / item_size)
        return FALSE;
    result = realloc(*items, (size_t)next * item_size);
    if (!result)
        return FALSE;
    *items = result;
    *capacity = next;
    return TRUE;
}

static int store(Markdown *md, const WCHAR *text, int length)
{
    int at = md->string_count;
    if (!length)
        return 0;
    if (length >= INT_MAX - at ||
        !grow((void **)&md->strings, &md->string_capacity, at + length, sizeof(WCHAR)))
        return -1;
    memcpy(md->strings + at, text, length * sizeof(WCHAR));
    md->string_count += length;
    return at;
}

static int add_block(Markdown *md, int start, int end, MarkdownKind kind)
{
    if (!grow((void **)&md->blocks, &md->block_capacity, md->block_count + 1, sizeof(MarkdownBlock)))
        return -1;
    md->blocks[md->block_count] = (MarkdownBlock){.start = start, .end = end, .kind = kind,
                                                .first_run = md->run_count, .node = -1};
    return md->block_count++;
}

static BOOL enter_node(Builder *builder, MarkdownNodeKind kind, int start, int end, int block, int detail)
{
    Markdown *md = builder->md;
    int index = md->node_count;
    if (builder->ranges_only || builder->fragment)
        return TRUE;
    if (!grow((void **)&md->nodes, &md->node_capacity, index + 1, sizeof(MarkdownNode)))
        return FALSE;
    md->nodes[index] = (MarkdownNode){.parent = builder->parent, .next_sibling = -1,
                                     .first_child = -1, .last_child = -1, .first_run = md->run_count,
                                     .start = start, .end = end, .block = block, .detail = detail, .kind = kind};
    if (builder->parent < 0) {
        md->root = index;
    } else {
        MarkdownNode *parent = &md->nodes[builder->parent];
        if (parent->last_child >= 0)
            md->nodes[parent->last_child].next_sibling = index;
        else
            parent->first_child = index;
        parent->last_child = index;
    }
    if (block >= 0)
        md->blocks[block].node = index;
    builder->parent = index;
    md->node_count++;
    return TRUE;
}

static void leave_node(Builder *builder)
{
    Markdown *md = builder->md;
    MarkdownNode *node;
    if (builder->ranges_only || builder->fragment)
        return;
    node = &md->nodes[builder->parent];
    node->run_count = md->run_count - node->first_run;
    builder->parent = node->parent;
    if (builder->parent >= 0 && node->start <= node->end) {
        MarkdownNode *parent = &md->nodes[builder->parent];
        parent->start = min(parent->start, node->start);
        parent->end = max(parent->end, node->end);
    }
}

static int run(Builder *builder, int kind, int start, int end, const WCHAR *text, int length, unsigned extra)
{
    Markdown *md = builder->md;
    MarkdownRun item = {0};
    if (builder->current < 0 || builder->ranges_only)
        return 0;
    item.start = start;
    item.end = end;
    item.kind = kind;
    item.length = length;
    item.style = builder->style | builder->base_style | extra | (builder->table_header ? MD_BOLD : 0);
    item.destination = -1;
    if (item.style & MD_PICTURE) {
        item.destination = builder->image;
        item.destination_length = builder->image_length;
    } else if (item.style & MD_LINK) {
        item.destination = builder->href;
        item.destination_length = builder->href_length;
    }
    if (length && end - start == length && !memcmp(md->source + start, text, length * sizeof(WCHAR))) {
        item.source = TRUE;
        item.text = start;
    } else {
        item.text = store(md, text, length);
        if (item.text < 0)
            return -1;
    }
    if (!grow((void **)&md->runs, &md->run_capacity, md->run_count + 1, sizeof(MarkdownRun)))
        return -1;
    md->runs[md->run_count++] = item;
    md->blocks[builder->current].run_count++;
    return 0;
}

static int start_offset(const Builder *builder, int offset)
{
    if (!builder->offsets)
        return builder->base + offset;
    if (offset < builder->length)
        return builder->offsets[offset];
    return builder->length ? builder->offsets[builder->length - 1] + 1 : builder->base;
}

static void position(MD_OFFSET start, MD_OFFSET end, void *data)
{
    Builder *builder = data;
    start = min(start, (MD_OFFSET)builder->length);
    end = min(end, (MD_OFFSET)builder->length);
    builder->position = start_offset(builder, start);
    builder->end = end <= start ? builder->position :
                   builder->offsets ? builder->offsets[end - 1] + 1 : builder->base + (int)end;
}

static MarkdownKind block_kind(MD_BLOCKTYPE kind)
{
    switch (kind) {
    case MD_BLOCK_H: return MARKDOWN_HEADING;
    case MD_BLOCK_HR: return MARKDOWN_RULE;
    case MD_BLOCK_CODE: return MARKDOWN_CODE;
    case MD_BLOCK_HTML: return MARKDOWN_HTML;
    case MD_BLOCK_TABLE: return MARKDOWN_TABLE;
    default: return MARKDOWN_PARAGRAPH;
    }
}

static int leaf(MD_BLOCKTYPE kind, MD_OFFSET start, MD_OFFSET end, int level, int entering, void *data)
{
    Builder *builder = data;
    MarkdownBlock *block;
    List *list;
    WCHAR prefix[24];
    int length;
    position(start, end, builder);
    if (!entering) {
        if (!builder->fragment) {
            leave_node(builder);
            builder->current = -1;
        } else if (!builder->ranges_only && end < (MD_OFFSET)builder->length) {
            return run(builder, RUN_BREAK, builder->end, builder->end, NULL, 0, 0);
        }
        return 0;
    }
    if (!builder->fragment)
        builder->current = add_block(builder->md, builder->position, builder->end, block_kind(kind));
    if (builder->current < 0)
        return -1;
    block = &builder->md->blocks[builder->current];
    if (!builder->fragment) {
        block->quote_depth = (unsigned short)min(builder->quote, 65535);
        block->list_depth = (unsigned short)min(builder->list_count, 65535);
        if (kind == MD_BLOCK_H || kind == MD_BLOCK_TABLE)
            block->level = (unsigned short)level;
        if (!enter_node(builder, MD_NODE_LEAF, block->start, block->end, builder->current, level))
            return -1;
    }
    if (!builder->list_count)
        return 0;
    list = &builder->lists[builder->list_count - 1];
    if (!list->first)
        return 0;
    list->first = FALSE;
    if (list->task)
        length = wsprintfW(prefix, L"[%c] ", list->task == L' ' ? L' ' : L'x');
    else if (list->ordered)
        length = wsprintfW(prefix, L"%u. ", list->number);
    else {
        prefix[0] = 0x2022;
        prefix[1] = L' ';
        length = 2;
    }
    return run(builder, RUN_TEXT, block->start, block->start, prefix, length, MD_BOLD);
}

static int enter_block(MD_BLOCKTYPE kind, void *detail, void *data)
{
    Builder *builder = data;
    switch (kind) {
    case MD_BLOCK_DOC:
        return enter_node(builder, MD_NODE_DOCUMENT, 0, builder->length, -1, 0) ? 0 : -1;
    case MD_BLOCK_UL:
    case MD_BLOCK_OL: {
        unsigned start = kind == MD_BLOCK_OL ? ((MD_BLOCK_OL_DETAIL *)detail)->start : 0;
        if (!grow((void **)&builder->lists, &builder->list_capacity, builder->list_count + 1, sizeof(List)))
            return -1;
        builder->lists[builder->list_count++] = (List){0, start, 0, kind == MD_BLOCK_OL, FALSE};
        if (!enter_node(builder, kind == MD_BLOCK_OL ? MD_NODE_ORDERED : MD_NODE_UNORDERED, INT_MAX, 0, -1, start))
            return -1;
        break;
    }
    case MD_BLOCK_LI:
        if (!enter_node(builder, MD_NODE_ITEM, INT_MAX, 0, -1, ((MD_BLOCK_LI_DETAIL *)detail)->task_mark))
            return -1;
        if (builder->list_count) {
            List *list = &builder->lists[builder->list_count - 1];
            MD_BLOCK_LI_DETAIL *item = detail;
            list->first = TRUE;
            list->number = list->next++;
            list->task = item->is_task ? item->task_mark : 0;
        }
        break;
    case MD_BLOCK_QUOTE:
        builder->quote++;
        if (!enter_node(builder, MD_NODE_QUOTE, INT_MAX, 0, -1, 0))
            return -1;
        break;
    case MD_BLOCK_THEAD:
    case MD_BLOCK_TBODY:
        return enter_node(builder, kind == MD_BLOCK_THEAD ? MD_NODE_TABLE_HEAD : MD_NODE_TABLE_BODY,
                          INT_MAX, 0, -1, 0) ? 0 : -1;
    case MD_BLOCK_TH:
    case MD_BLOCK_TD: {
        MD_ALIGN align = ((MD_BLOCK_TD_DETAIL *)detail)->align;
        builder->table_header = kind == MD_BLOCK_TH;
        builder->cell_end = builder->position >= builder->row_start ? builder->end : max(0, builder->row_end - 1);
        builder->cell_align = align == MD_ALIGN_CENTER ? CELL_CENTER : align == MD_ALIGN_RIGHT ? CELL_RIGHT : CELL_LEFT;
        if (!enter_node(builder, kind == MD_BLOCK_TH ? MD_NODE_TABLE_HEADER : MD_NODE_TABLE_CELL,
                        max(builder->row_start, builder->position), builder->cell_end, -1, builder->cell_align))
            return -1;
        break;
    }
    case MD_BLOCK_TR:
        builder->row_start = builder->position;
        builder->row_end = builder->end;
        if (!enter_node(builder, MD_NODE_TABLE_ROW, builder->position, builder->row_end, -1, 0))
            return -1;
        return run(builder, RUN_ROW, builder->position, builder->position, NULL, 0, 0);
    default:
        break;
    }
    return 0;
}

static int leave_block(MD_BLOCKTYPE kind, void *detail, void *data)
{
    Builder *builder = data;
    int result = 0;
    (void)detail;
    switch (kind) {
    case MD_BLOCK_QUOTE: builder->quote--; break;
    case MD_BLOCK_UL:
    case MD_BLOCK_OL: builder->list_count--; break;
    case MD_BLOCK_TH:
    case MD_BLOCK_TD:
        builder->table_header = FALSE;
        result = run(builder, RUN_CELL, builder->cell_end, builder->cell_end, NULL, 0, 0);
        if (!result && !builder->ranges_only && builder->current >= 0)
            builder->md->runs[builder->md->run_count - 1].alignment = (unsigned char)builder->cell_align;
        break;
    case MD_BLOCK_TR:
        result = run(builder, RUN_BREAK, max(0, builder->row_end - 1), builder->row_end, NULL, 0, 0);
        break;
    case MD_BLOCK_DOC:
    case MD_BLOCK_LI:
    case MD_BLOCK_THEAD:
    case MD_BLOCK_TBODY:
        break;
    default:
        return 0;
    }
    leave_node(builder);
    return result;
}

static int style_index(MD_SPANTYPE span)
{
    switch (span) {
    case MD_SPAN_STRONG: return 0;
    case MD_SPAN_EM: return 1;
    case MD_SPAN_CODE: return 2;
    case MD_SPAN_DEL: return 3;
    case MD_SPAN_A: return 4;
    case MD_SPAN_IMG: return 5;
    default: return -1;
    }
}

static int entity(const WCHAR *text, int length, WCHAR *decoded);

static int store_destination(Markdown *md, const MD_ATTRIBUTE *attribute, int *length)
{
    int offset = md->string_count;
    unsigned i;
    for (i = 0; attribute->size && attribute->substr_offsets[i] < attribute->size; i++) {
        int first = attribute->substr_offsets[i], last = attribute->substr_offsets[i + 1];
        const WCHAR *text = attribute->text + first;
        int size = last - first;
        WCHAR decoded[4];
        if (attribute->substr_types[i] == MD_TEXT_ENTITY) {
            int count = entity(text, size, decoded);
            if (count) {
                text = decoded;
                size = count;
            }
        } else if (attribute->substr_types[i] == MD_TEXT_NULLCHAR) {
            decoded[0] = 0;
            text = decoded;
            size = 1;
        }
        if (store(md, text, size) < 0)
            return -1;
    }
    *length = md->string_count - offset;
    return offset;
}

static int enter_span(MD_SPANTYPE kind, void *detail, void *data)
{
    Builder *builder = data;
    int style = style_index(kind);
    if (builder->ranges_only) {
        if (kind == MD_SPAN_CODE)
            builder->inline_code_start = builder->position;
        return 0;
    }
    if (kind == MD_SPAN_LATEXMATH || kind == MD_SPAN_LATEXMATH_DISPLAY) {
        if (!builder->math_depth++)
            builder->math_start = builder->position;
        return 0;
    }
    if (style >= 0) {
        builder->style |= 1u << style;
        builder->depth[style]++;
    }
    if (kind == MD_SPAN_A) {
        const MD_ATTRIBUTE *href = &((MD_SPAN_A_DETAIL *)detail)->href;
        builder->href = store_destination(builder->md, href, &builder->href_length);
        if (builder->href < 0)
            return -1;
    }
    if (kind == MD_SPAN_IMG && builder->depth[5] == 1) {
        const MD_ATTRIBUTE *source = &((MD_SPAN_IMG_DETAIL *)detail)->src;
        builder->image = store_destination(builder->md, source, &builder->image_length);
        if (builder->image < 0)
            return -1;
        builder->image_run = builder->current < 0 ? -1 : builder->md->run_count;
        return run(builder, RUN_IMAGE, builder->position, builder->position, L"[", 1, 0);
    }
    return 0;
}

static int leave_span(MD_SPANTYPE kind, void *detail, void *data)
{
    Builder *builder = data;
    int style = style_index(kind), result = 0;
    (void)detail;
    if (builder->ranges_only) {
        if (kind == MD_SPAN_CODE &&
            !pandoc_protect_code(builder->pandoc, builder->inline_code_start, builder->end))
            return -1;
        return 0;
    }
    if (kind == MD_SPAN_LATEXMATH || kind == MD_SPAN_LATEXMATH_DISPLAY) {
        if (!--builder->math_depth) {
            int start = builder->math_start, end = builder->end;
            const WCHAR *source = builder->md->source;
            int i, fragment = start;
            for (i = start; i < end; i++) {
                if (source[i] != L'\n')
                    continue;
                if (run(builder, RUN_TEXT, fragment, i, source + fragment, i - fragment, MD_MONO | MD_MATH) ||
                    run(builder, RUN_BREAK, i, i + 1, NULL, 0, 0))
                    return -1;
                fragment = i + 1;
            }
            if (fragment < end)
                return run(builder, RUN_TEXT, fragment, end, source + fragment, end - fragment, MD_MONO | MD_MATH);
        }
        return 0;
    }
    if (kind == MD_SPAN_IMG && builder->depth[5] == 1) {
        result = run(builder, RUN_TEXT, builder->position, builder->end, L"]", 1, 0);
        if (!result && builder->image_run >= 0) {
            MarkdownRun *image = &builder->md->runs[builder->image_run];
            image->end = builder->end;
            image->source = FALSE;
            image->image_after = builder->md->run_count;
        }
    }
    if (style >= 0 && !--builder->depth[style])
        builder->style &= ~(1u << style);
    return result;
}

static int scalar(WCHAR *output, unsigned value)
{
    if (!value || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff))
        value = 0xfffd;
    if (value <= 0xffff) {
        output[0] = (WCHAR)value;
        return 1;
    }
    value -= 0x10000;
    output[0] = (WCHAR)(0xd800 | (value >> 10));
    output[1] = (WCHAR)(0xdc00 | (value & 1023));
    return 2;
}

static int entity(const WCHAR *text, int length, WCHAR *decoded)
{
    char ascii[64];
    int i;
    const ENTITY *match;
    if (length < 3 || length > (int)sizeof(ascii))
        return 0;
    if (text[1] == L'#') {
        unsigned value = 0, base = 10;
        i = 2;
        if (text[i] == L'x' || text[i] == L'X') {
            base = 16;
            i++;
        }
        for (; i < length - 1; i++) {
            unsigned ch = text[i], digit;
            if (ch >= '0' && ch <= '9')
                digit = ch - '0';
            else if ((ch | 32) >= 'a' && (ch | 32) <= 'f')
                digit = (ch | 32) - 'a' + 10;
            else
                return 0;
            if (digit >= base)
                return 0;
            value = value * base + digit;
            if (value > 0x10ffff)
                return scalar(decoded, 0xfffd);
        }
        return scalar(decoded, value);
    }
    for (i = 0; i < length; i++) {
        if (text[i] > 127)
            return 0;
        ascii[i] = (char)text[i];
    }
    match = entity_lookup(ascii, length);
    if (match) {
        int count = scalar(decoded, match->codepoints[0]);
        if (match->codepoints[1])
            count += scalar(decoded + count, match->codepoints[1]);
        return count;
    }
    return 0;
}

static int text_with_notes(Builder *builder, const WCHAR *text, int length)
{
    int start = builder->position, i, last = 0;
    for (i = 0; i + 3 < length; i++) {
        int j, number, count;
        WCHAR label[24];
        if (text[i] != L'[' || text[i + 1] != L'^')
            continue;
        for (j = i + 2; j < length && pandoc_id(text[j]); j++)
            ;
        if (j == i + 2 || j == length || text[j] != L']')
            continue;
        number = pandoc_note(builder->pandoc, builder->md->source, start + i + 2, start + j);
        if (!number)
            continue;
        if (i > last && run(builder, RUN_TEXT, start + last, start + i, text + last, i - last, 0))
            return -1;
        count = wsprintfW(label, L"[%d]", number);
        if (run(builder, RUN_NOTE, start + i, start + j + 1, label, count, MD_LINK))
            return -1;
        i = j;
        last = j + 1;
    }
    return last < length ? run(builder, RUN_TEXT, start + last, start + length, text + last, length - last, 0) : 0;
}

static int emit_text(MD_TEXTTYPE kind, const MD_CHAR *text, MD_SIZE length, void *data)
{
    Builder *builder = data;
    int start = builder->position, end = builder->end;
    unsigned extra = kind == MD_TEXT_CODE || kind == MD_TEXT_HTML ? MD_MONO : 0;
    WCHAR decoded[4];
    if (builder->current < 0 || builder->ranges_only || builder->math_depth)
        return 0;
    if (kind == MD_TEXT_BR || (length == 1 && text[0] == L'\n' &&
                             (kind == MD_TEXT_CODE || kind == MD_TEXT_HTML)))
        return run(builder, RUN_BREAK, start, end, NULL, 0, 0);
    if (kind == MD_TEXT_SOFTBR)
        return run(builder, RUN_TEXT, start, end, L" ", 1, 0);
    if (kind == MD_TEXT_NULLCHAR) {
        decoded[0] = 0xfffd;
        return run(builder, RUN_TEXT, start, end, decoded, 1, 0);
    }
    if (kind == MD_TEXT_ENTITY) {
        int size = entity(text, length, decoded);
        if (size)
            return run(builder, RUN_TEXT, start, end, decoded, size, 0);
    }
    if (builder->pandoc && kind == MD_TEXT_NORMAL && !(builder->style & (MD_LINK | MD_PICTURE | MD_MONO)) &&
        end - start == (int)length && !memcmp(builder->md->source + start, text, length * sizeof(WCHAR)))
        return text_with_notes(builder, text, length);
    return run(builder, RUN_TEXT, start, end, text, length, extra);
}

static BOOL parse(Builder *builder, unsigned flags)
{
    MD_PARSER parser = {0};
    int code;
    parser.flags = flags;
    parser.enter_block = enter_block;
    parser.leave_block = leave_block;
    parser.enter_span = enter_span;
    parser.leave_span = leave_span;
    parser.text = emit_text;
    parser.source_leaf = leaf;
    parser.source_position = position;
    code = md_parse(builder->text, builder->length, &parser, builder);
    free(builder->lists);
    builder->lists = NULL;
    return code == 0;
}

static int physical_end(const Markdown *md, int offset, int limit)
{
    while (offset < limit && md->source[offset] != L'\n')
        offset++;
    return offset;
}

static BOOL spans_body(Builder *block, int start, int end, BOOL strip)
{
    Markdown *md = block->md;
    Builder body = {0};
    WCHAR *text;
    int *offsets;
    int next, line = start, used = 0;
    BOOL success;
    if (start >= end)
        return TRUE;
    text = malloc((size_t)(end - start) * sizeof(WCHAR));
    offsets = malloc((size_t)(end - start) * sizeof(int));
    if (!text || !offsets) {
        free(text);
        free(offsets);
        return FALSE;
    }
    while (line < end) {
        int content = line;
        next = physical_end(md, line, end);
        if (next < end)
            next++;
        if (line != start && strip)
            content += md->source[line] == L'\t' ? 1 : 4;
        while (content < next) {
            offsets[used] = content;
            text[used++] = md->source[content++];
        }
        line = next;
    }
    body.md = md;
    body.pandoc = block->pandoc;
    body.text = text;
    body.offsets = offsets;
    body.length = used;
    body.current = block->current;
    body.fragment = TRUE;
    body.base = start;
    body.base_style = block->base_style;
    success = parse(&body, MD_DIALECT_COMMONMARK | MD_FLAG_LATEXMATHSPANS);
    free(text);
    free(offsets);
    return success;
}

static int definition_end(const Markdown *md, int start, int end)
{
    int line = physical_end(md, start, end);
    while (line < end && ++line < end) {
        if (md->source[line] != L' ' && md->source[line] != L'\t')
            return line;
        line = physical_end(md, line, end);
    }
    return end;
}

static BOOL extension(Builder *builder, const PandocBlock *patch)
{
    Markdown *md = builder->md;
    int cursor;
    builder->current = add_block(md, patch->start, patch->end, patch->kind);
    if (builder->current < 0 || !enter_node(builder, MD_NODE_LEAF, patch->start, patch->end, builder->current, 0))
        return FALSE;
    if (patch->kind == MARKDOWN_FOOTNOTE) {
        int start = patch->first_body;
        if (patch->number) {
            WCHAR label[24];
            int length = wsprintfW(label, L"[%d] ", patch->number);
            if (run(builder, RUN_NOTE, patch->start, start, label, length, MD_BOLD))
                return FALSE;
        } else if (run(builder, RUN_NOTE, patch->start, start, md->source + patch->start, start - patch->start, MD_BOLD)) {
            return FALSE;
        }
        while (start < patch->end && md->source[start] == L' ')
            start++;
        return spans_body(builder, start, patch->end, TRUE);
    }
    if (patch->kind == MARKDOWN_DEFINITION) {
        int term_end = physical_end(md, patch->start, patch->end);
        builder->base_style = MD_BOLD;
        if (!spans_body(builder, patch->start, term_end, FALSE))
            return FALSE;
        builder->base_style = 0;
        if (run(builder, RUN_BREAK, term_end, term_end + 1, NULL, 0, 0))
            return FALSE;
        cursor = patch->first_body;
        while (cursor < patch->end) {
            int end = definition_end(md, cursor, patch->end);
            if (run(builder, RUN_TEXT, cursor - 2, cursor, L"\x2013 ", 2, 0) ||
                !spans_body(builder, cursor, end, TRUE))
                return FALSE;
            if (end < patch->end && run(builder, RUN_BREAK, end - 1, end, NULL, 0, 0))
                return FALSE;
            cursor = end + 2;
        }
        return TRUE;
    }
    cursor = patch->start;
    while (cursor < patch->end) {
        int end = physical_end(md, cursor, patch->end);
        if (end > cursor && run(builder, RUN_TEXT, cursor, end, md->source + cursor, end - cursor, MD_MONO))
            return FALSE;
        if (end < patch->end && run(builder, RUN_BREAK, end, end + 1, NULL, 0, 0))
            return FALSE;
        cursor = end + 1;
    }
    return TRUE;
}

static int compare_blocks(const void *left, const void *right)
{
    const MarkdownBlock *a = left, *b = right;
    return a->start - b->start;
}

static void order_extensions(Markdown *md, int core_tail)
{
    MarkdownNode *root = &md->nodes[md->root];
    int core = core_tail < 0 ? -1 : root->first_child;
    int extra = core_tail < 0 ? root->first_child : md->nodes[core_tail].next_sibling;
    int *next = &root->first_child;
    int i;
    if (core_tail >= 0)
        md->nodes[core_tail].next_sibling = -1;
    while (core >= 0 || extra >= 0) {
        int *slot = extra < 0 || (core >= 0 && md->nodes[core].start <= md->nodes[extra].start) ? &core : &extra;
        int node = *slot;
        *slot = md->nodes[node].next_sibling;
        *next = node;
        next = &md->nodes[node].next_sibling;
        root->last_child = node;
    }
    *next = -1;
    qsort(md->blocks, md->block_count, sizeof(MarkdownBlock), compare_blocks);
    for (i = 0; i < md->block_count; i++)
        md->nodes[md->blocks[i].node].block = i;
}

BOOL markdown_parse(Markdown *result, const Document *doc, MarkdownDialect dialect)
{
    Markdown md = {0};
    Pandoc pandoc = {0};
    Builder builder = {0};
    BOOL success = FALSE;
    int i, core_tail;
    unsigned flags = dialect == MD_GFM ? MD_DIALECT_GITHUB : MD_DIALECT_COMMONMARK;
    md.length = doc_length(doc);
    md.dialect = dialect;
    md.revision = doc->revision;
    md.source = malloc(((size_t)md.length + 1) * sizeof(WCHAR));
    if (!md.source)
        return FALSE;
    for (i = 0; i < md.length; i++)
        md.source[i] = doc_unit(doc, i).ch;
    md.source[md.length] = 0;
    builder.md = &md;
    builder.text = md.source;
    builder.length = md.length;
    builder.current = builder.parent = -1;
    if (dialect == MD_PANDOC) {
        builder.ranges_only = TRUE;
        builder.pandoc = &pandoc;
        if (!parse(&builder, flags) || !pandoc_prepare(&pandoc, &md, doc))
            goto done;
        md.block_count = 0;
        builder = (Builder){.md = &md, .pandoc = &pandoc, .text = pandoc.masked ? pandoc.masked : md.source,
                            .length = md.length, .current = -1, .parent = -1};
        flags |= MD_FLAG_LATEXMATHSPANS;
    }
    if (!parse(&builder, flags))
        goto done;
    builder.parent = md.root;
    core_tail = md.nodes[md.root].last_child;
    for (i = 0; i < pandoc.count; i++) {
        if (!extension(&builder, &pandoc.blocks[i]))
            goto done;
        leave_node(&builder);
    }
    if (pandoc.count)
        order_extensions(&md, core_tail);
    md.nodes[md.root].run_count = md.run_count;
    markdown_dispose(result);
    *result = md;
    success = TRUE;
done:
    if (!success)
        markdown_dispose(&md);
    pandoc_dispose(&pandoc);
    return success;
}

void markdown_dispose(Markdown *md)
{
    free(md->source);
    free(md->strings);
    free(md->blocks);
    free(md->runs);
    free(md->nodes);
    memset(md, 0, sizeof(*md));
}

int markdown_lower_bound(const Markdown *md, int offset)
{
    int low = 0, high = md->block_count;
    while (low < high) {
        int middle = low + (high - low) / 2;
        if (md->blocks[middle].end <= offset)
            low = middle + 1;
        else
            high = middle;
    }
    return low;
}

int markdown_block_at(const Markdown *md, int offset)
{
    int index = markdown_lower_bound(md, offset);
    return index < md->block_count && md->blocks[index].start <= offset ? index : -1;
}

const WCHAR *markdown_text(const Markdown *md, const MarkdownRun *run)
{
    return (run->source ? md->source : md->strings) + run->text;
}
