#include "pandoc.h"
#include <stdlib.h>
#include <string.h>

static BOOL leading(const Markdown *md, int start, int end, const WCHAR *prefix)
{
    int count = lstrlenW(prefix);
    return end - start >= count && memcmp(md->source + start, prefix, (size_t)count * sizeof(WCHAR)) == 0;
}

static BOOL delimiter(const Markdown *md, int start, int end, const WCHAR *value)
{
    while (end > start && (md->source[end - 1] == L' ' || md->source[end - 1] == L'\t'))
        end--;
    return end - start == lstrlenW(value) && leading(md, start, end, value);
}

BOOL pandoc_id(WCHAR ch)
{
    return (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') ||
           (ch >= L'0' && ch <= L'9') || ch == L'_' || ch == L'-' || ch == L'.';
}

static int after_line(const Document *doc, int line)
{
    return line + 1 < doc->line_count ? doc->lines[line + 1] : doc_length(doc);
}

BOOL pandoc_protect_code(Pandoc *pandoc, int start, int end)
{
    if (pandoc->code_count == pandoc->code_capacity) {
        int next = pandoc->code_capacity ? pandoc->code_capacity * 2 : 16;
        PandocRange *ranges = realloc(pandoc->code, (size_t)next * sizeof(*ranges));
        if (!ranges)
            return FALSE;
        pandoc->code = ranges;
        pandoc->code_capacity = next;
    }
    pandoc->code[pandoc->code_count++] = (PandocRange){start, end};
    return TRUE;
}

static BOOL in_inline_code(const Pandoc *pandoc, int offset)
{
    int low = 0, high = pandoc->code_count;
    while (low < high) {
        int middle = low + (high - low) / 2;
        if (pandoc->code[middle].end <= offset)
            low = middle + 1;
        else
            high = middle;
    }
    return low < pandoc->code_count && pandoc->code[low].start <= offset;
}

static BOOL protected_line(const Pandoc *pandoc, const Markdown *md, int start)
{
    int index = markdown_block_at(md, start);
    if (in_inline_code(pandoc, start))
        return TRUE;
    if (index >= 0) {
        const MarkdownBlock *block = &md->blocks[index];
        return block->kind == MARKDOWN_CODE || block->kind == MARKDOWN_HTML ||
               block->quote_depth || block->list_depth;
    }
    return FALSE;
}

static BOOL append_block(Pandoc *pandoc, Markdown *md, PandocBlock block)
{
    int i;
    if (pandoc->count == pandoc->capacity) {
        int next = pandoc->capacity ? pandoc->capacity * 2 : 8;
        PandocBlock *blocks = realloc(pandoc->blocks, (size_t)next * sizeof(*blocks));
        if (!blocks)
            return FALSE;
        pandoc->capacity = next;
        pandoc->blocks = blocks;
    }
    if (!pandoc->masked) {
        pandoc->masked = malloc(((size_t)md->length + 1) * sizeof(WCHAR));
        if (!pandoc->masked)
            return FALSE;
        memcpy(pandoc->masked, md->source, ((size_t)md->length + 1) * sizeof(WCHAR));
    }
    for (i = block.start; i < block.end; i++)
        if (pandoc->masked[i] != L'\n')
            pandoc->masked[i] = L' ';
    pandoc->blocks[pandoc->count++] = block;
    return TRUE;
}

static int after_indented(const Markdown *md, const Document *doc, int line)
{
    while (line < doc->line_count &&
           (leading(md, doc->lines[line], doc_line_end(doc, line), L"    ") ||
            leading(md, doc->lines[line], doc_line_end(doc, line), L"\t")))
        line++;
    return line;
}

static unsigned note_hash(const WCHAR *source, int start, int end)
{
    unsigned hash = 2166136261u;
    for (; start < end; start++)
        hash = (hash ^ source[start]) * 16777619u;
    return hash;
}

static int note_slot(const Pandoc *pandoc, const WCHAR *source, int start, int end)
{
    unsigned slot = note_hash(source, start, end) & (pandoc->note_slots - 1);
    while (pandoc->note_index[slot]) {
        const PandocBlock *item = &pandoc->blocks[pandoc->note_index[slot] - 1];
        if (end - start == item->label_end - item->label_start &&
            !memcmp(source + start, source + item->label_start, (size_t)(end - start) * sizeof(WCHAR)))
            break;
        slot = (slot + 1) & (pandoc->note_slots - 1);
    }
    return (int)slot;
}

int pandoc_note(Pandoc *pandoc, const WCHAR *source, int label, int end)
{
    int index;
    if (!pandoc->note_slots)
        return 0;
    index = pandoc->note_index[note_slot(pandoc, source, label, end)];
    if (!index)
        return 0;
    if (!pandoc->blocks[index - 1].number)
        pandoc->blocks[index - 1].number = ++pandoc->next_note;
    return pandoc->blocks[index - 1].number;
}

BOOL pandoc_prepare(Pandoc *pandoc, Markdown *md, const Document *doc)
{
    int line = 0, i, notes = 0;
    if (delimiter(md, 0, doc_line_end(doc, 0), L"---")) {
        for (i = 1; i < doc->line_count; i++) {
            int start = doc->lines[i], end = doc_line_end(doc, i);
            if (delimiter(md, start, end, L"---") || delimiter(md, start, end, L"...")) {
                if (!append_block(pandoc, md, (PandocBlock){MARKDOWN_METADATA, 0, after_line(doc, i), 0, 0, 0, 0}))
                    return FALSE;
                line = i + 1;
                break;
            }
        }
        for (i = 1; i + 1 < line; i++) {
            int start = doc->lines[i], end = doc_line_end(doc, i);
            if (leading(md, start, end, L"title:")) {
                start += 6;
                while (start < end && md->source[start] == L' ')
                    start++;
                md->title_start = start;
                md->title_end = end;
                break;
            }
        }
    }
    while (line < doc->line_count) {
        int start = doc->lines[line], end = doc_line_end(doc, line);
        int next = line + 1;
        int first_body = 0, label_start = 0, label_end = 0;
        MarkdownKind kind;
        if (start == end || protected_line(pandoc, md, start)) {
            line++;
            continue;
        }
        if (delimiter(md, start, end, L"$$")) {
            while (next < doc->line_count &&
                   !delimiter(md, doc->lines[next], doc_line_end(doc, next), L"$$"))
                next++;
            if (next == doc->line_count) {
                line++;
                continue;
            }
            next++;
            kind = MARKDOWN_MATH;
        } else if (leading(md, start, end, L"[^")) {
            label_start = label_end = start + 2;
            while (label_end < end && pandoc_id(md->source[label_end]))
                label_end++;
            if (label_end == label_start || !leading(md, label_end, end, L"]:")) {
                line++;
                continue;
            }
            first_body = label_end + 2;
            next = after_indented(md, doc, next);
            kind = MARKDOWN_FOOTNOTE;
            notes++;
        } else if (next < doc->line_count && !in_inline_code(pandoc, doc->lines[next]) &&
                   md->source[start] != L' ' && md->source[start] != L'\t' &&
                   leading(md, doc->lines[next], doc_line_end(doc, next), L": ")) {
            int owner = markdown_block_at(md, start);
            if (owner >= 0 && (md->blocks[owner].start != start || md->blocks[owner].kind != MARKDOWN_PARAGRAPH)) {
                line++;
                continue;
            }
            first_body = doc->lines[next] + 2;
            do {
                next = after_indented(md, doc, next + 1);
            } while (next < doc->line_count &&
                     !in_inline_code(pandoc, doc->lines[next]) &&
                     leading(md, doc->lines[next], doc_line_end(doc, next), L": "));
            kind = MARKDOWN_DEFINITION;
        } else {
            line++;
            continue;
        }
        if (!append_block(pandoc, md, (PandocBlock){kind, start, after_line(doc, next - 1),
                                                   label_start, label_end, first_body, 0}))
            return FALSE;
        line = next;
    }
    if (notes) {
        pandoc->note_slots = 8;
        while (pandoc->note_slots < notes * 2)
            pandoc->note_slots *= 2;
        pandoc->note_index = calloc(pandoc->note_slots, sizeof(int));
        if (!pandoc->note_index)
            return FALSE;
        for (i = 0; i < pandoc->count; i++) {
            PandocBlock *block = &pandoc->blocks[i];
            if (block->kind == MARKDOWN_FOOTNOTE) {
                int slot = note_slot(pandoc, md->source, block->label_start, block->label_end);
                if (!pandoc->note_index[slot])
                    pandoc->note_index[slot] = i + 1;
            }
        }
    }
    return TRUE;
}

void pandoc_dispose(Pandoc *pandoc)
{
    free(pandoc->masked);
    free(pandoc->blocks);
    free(pandoc->note_index);
    free(pandoc->code);
}
