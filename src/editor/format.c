#include "format.h"
#include <stdlib.h>

typedef struct {
    DocUnit *units;
    int count, capacity;
    BYTE newline;
} Text;

typedef struct {
    int start, end, first, last;
} LineRange;

static WCHAR character(const Document *doc, int offset)
{
    return doc_unit(doc, offset).ch;
}

static BOOL reserve(Text *text, int extra)
{
    int limit = text->count + extra, capacity = max(64, text->capacity);
    DocUnit *units;
    if (limit > DOC_LIMIT)
        return FALSE;
    if (limit <= text->capacity)
        return TRUE;
    while (capacity < limit)
        capacity = min(DOC_LIMIT, capacity + capacity / 2);
    units = realloc(text->units, (size_t)capacity * sizeof(*units));
    if (!units)
        return FALSE;
    text->units = units;
    text->capacity = capacity;
    return TRUE;
}

static BOOL append_source(Text *text, const Document *doc, int from, int to)
{
    if (!reserve(text, to - from))
        return FALSE;
    while (from < to)
        text->units[text->count++] = doc_unit(doc, from++);
    return TRUE;
}

static BOOL append_character(Text *text, WCHAR ch, int count)
{
    DocUnit unit = {ch, ch == L'\n' ? text->newline : 0};
    if (!reserve(text, count))
        return FALSE;
    while (count--)
        text->units[text->count++] = unit;
    return TRUE;
}

static BOOL append_literal(Text *text, const WCHAR *literal, int count)
{
    int i;
    if (!reserve(text, count))
        return FALSE;
    for (i = 0; i < count; i++)
        text->units[text->count++] = (DocUnit){literal[i], 0};
    return TRUE;
}

static LineRange selected_lines(const Document *doc)
{
    int low = min(doc->selection.anchor, doc->selection.caret);
    int high = max(doc->selection.anchor, doc->selection.caret);
    int first = doc_line_at(doc, low), last = doc_line_at(doc, high - (high > low));
    return (LineRange){doc->lines[first], doc_line_end(doc, last), first, last};
}

static BOOL horizontal(WCHAR ch)
{
    return ch == L' ' || ch == L'\t';
}

static int skip_space(const Document *doc, int offset, int end)
{
    while (offset < end && horizontal(character(doc, offset)))
        offset++;
    return offset;
}

static int quote_marker(const Document *doc, int start, int end)
{
    if (start < end && character(doc, start) == L'>') {
        start++;
        if (start < end && horizontal(character(doc, start)))
            start++;
    }
    return start;
}

static int list_marker(const Document *doc, int offset, int end, FormatCommand *kind)
{
    int start = offset;
    WCHAR ch;
    if (offset == end)
        return start;
    ch = character(doc, offset);
    if (ch == L'-' || ch == L'+' || ch == L'*') {
        offset++;
        *kind = FORMAT_BULLETS;
    } else {
        while (offset < end && offset - start < 9 &&
               character(doc, offset) >= L'0' && character(doc, offset) <= L'9')
            offset++;
        if (offset == start || offset == end ||
            (character(doc, offset) != L'.' && character(doc, offset) != L')'))
            return start;
        offset++;
        *kind = FORMAT_NUMBERS;
    }
    if (offset < end && !horizontal(character(doc, offset)))
        return start;
    if (offset < end)
        offset++;
    return offset;
}

static int after_quotes(const Document *doc, int start, int end)
{
    int after;
    while ((after = quote_marker(doc, start, end)) != start)
        start = skip_space(doc, after, end);
    return start;
}

static int heading_marker(const Document *doc, int offset, int end)
{
    int start = offset;
    while (offset < end && character(doc, offset) == L'#')
        offset++;
    if (offset == start || offset - start > 6 || (offset < end && !horizontal(character(doc, offset))))
        return start;
    return skip_space(doc, offset, end);
}

static BOOL remove_markers(const Document *doc, LineRange lines, FormatCommand command)
{
    int line;
    BOOL found = FALSE;
    if (command <= FORMAT_HEADING_6)
        return FALSE;
    for (line = lines.first; line <= lines.last; line++) {
        int end = doc_line_end(doc, line);
        int original = doc->lines[line], start = skip_space(doc, original, end), next;
        FormatCommand current = FORMAT_HEADING_1;
        if (start == end && lines.first != lines.last)
            continue;
        if (command == FORMAT_QUOTE) {
            if (quote_marker(doc, start, end) == start)
                return FALSE;
        } else {
            start = after_quotes(doc, start, end);
            next = list_marker(doc, start, end, &current);
            if (next == start || current != command)
                return FALSE;
        }
        found = TRUE;
    }
    return found;
}

static void remap(int original, int start, int end, int count, int delta, int *mapped)
{
    if (original >= end)
        *mapped += count - (end - start);
    else if (original >= start)
        *mapped = start + delta + count;
}

static BOOL same_prefix(const Document *doc, int start, int end, const WCHAR *prefix, int count)
{
    int i;
    if (end - start != count)
        return FALSE;
    for (i = 0; i < count; i++)
        if (character(doc, start + i) != prefix[i])
            return FALSE;
    return TRUE;
}

static BOOL change_lines(Document *doc, FormatCommand command, Text *text)
{
    LineRange lines = selected_lines(doc);
    Selection selection = doc->selection;
    BOOL remove = remove_markers(doc, lines, command), changed = FALSE;
    int line, number = 1, cursor = lines.start, delta = 0;
    for (line = lines.first; line <= lines.last; line++) {
        int end = doc_line_end(doc, line), original = doc->lines[line];
        int start = skip_space(doc, original, end), old_end, count = 0;
        WCHAR prefix[20];
        FormatCommand current;
        if (command != FORMAT_QUOTE && start == end && lines.first != lines.last)
            continue;
        if (command == FORMAT_QUOTE) {
            old_end = quote_marker(doc, start, end);
            if (!remove && old_end == start) {
                prefix[0] = L'>';
                prefix[1] = L' ';
                count = 2;
            } else if (!remove) {
                continue;
            }
        } else {
            start = after_quotes(doc, start, end);
            if (command <= FORMAT_HEADING_6) {
                int i;
                start = skip_space(doc, list_marker(doc, start, end, &current), end);
                old_end = heading_marker(doc, start, end);
                for (i = 0; i <= (int)command; i++)
                    prefix[count++] = L'#';
                prefix[count++] = L' ';
            } else {
                old_end = list_marker(doc, start, end, &current);
                if (!remove && command == FORMAT_BULLETS) {
                    prefix[0] = L'-';
                    prefix[1] = L' ';
                    count = 2;
                } else if (!remove) {
                    count = wsprintfW(prefix, L"%d. ", number++);
                }
            }
        }
        if (same_prefix(doc, start, old_end, prefix, count))
            continue;
        if (!append_source(text, doc, cursor, start) || !append_literal(text, prefix, count))
            return FALSE;
        remap(doc->selection.anchor, start, old_end, count, delta, &selection.anchor);
        remap(doc->selection.caret, start, old_end, count, delta, &selection.caret);
        delta += count - (old_end - start);
        cursor = old_end;
        changed = TRUE;
    }
    if (!changed)
        return TRUE;
    return append_source(text, doc, cursor, lines.end) &&
           doc_replace_select(doc, lines.start, lines.end, text->units, text->count, selection);
}

static BOOL marker(const Document *doc, int at, int count, WCHAR ch)
{
    int i;
    if (at < 0 || at + count > doc_length(doc))
        return FALSE;
    for (i = 0; i < count; i++)
        if (character(doc, at + i) != ch)
            return FALSE;
    return TRUE;
}

static int marker_length(const Document *doc, int start, int end, WCHAR ch)
{
    int at = start;
    while (at < end && character(doc, at) == ch)
        at++;
    return at - start;
}

static int longest_marker(const Document *doc, int start, int end, WCHAR ch)
{
    int longest = 0, current = 0;
    while (start < end) {
        current = character(doc, start++) == ch ? current + 1 : 0;
        longest = max(longest, current);
    }
    return longest;
}

static Selection oriented(const Document *doc, int low, int high)
{
    return doc->selection.anchor <= doc->selection.caret ? (Selection){low, high} : (Selection){high, low};
}

static BOOL remove_inline(Document *doc, Text *text, int start, int end, int open, int close, int trim)
{
    int from = start + open + trim, to = end - close - trim;
    if (to < from)
        return TRUE;
    return append_source(text, doc, from, to) &&
           doc_replace_select(doc, start, end, text->units, text->count,
                              oriented(doc, start, start + text->count));
}

static BOOL exact_markers(const Document *doc, int at, int size, WCHAR ch)
{
    return marker(doc, at, size, ch) && !marker(doc, at - 1, 1, ch) && !marker(doc, at + size, 1, ch);
}

static BOOL inline_format(Document *doc, FormatCommand command, Text *text)
{
    int start = min(doc->selection.anchor, doc->selection.caret);
    int end = max(doc->selection.anchor, doc->selection.caret);
    int size = command == FORMAT_BOLD ? 2 : 1, trim = 0;
    WCHAR ch = command == FORMAT_CODE ? L'`' : L'*';
    if (command != FORMAT_CODE && start != end) {
        while (start < end && (horizontal(character(doc, start)) || character(doc, start) == L'\n'))
            start++;
        while (end > start && (horizontal(character(doc, end - 1)) || character(doc, end - 1) == L'\n'))
            end--;
        if (start == end)
            return TRUE;
    }
    if (start == end) {
        int left = start, right = end;
        while (left > 0 && character(doc, left - 1) == ch)
            left--;
        while (right < doc_length(doc) && character(doc, right) == ch)
            right++;
        if (start - left == size && right - end == size)
            return remove_inline(doc, text, left, right, size, size, 0);
    } else {
        if (command == FORMAT_CODE) {
            int left = start, right = end, open, close;
            while (left && character(doc, left - 1) == ch)
                left--;
            while (right < doc_length(doc) && character(doc, right) == ch)
                right++;
            if (start > left && start - left == right - end)
                return remove_inline(doc, text, left, right, start - left, right - end, 0);
            if (start > 0 && end < doc_length(doc) &&
                character(doc, start - 1) == L' ' && character(doc, end) == L' ') {
                left = start - 1;
                right = end + 1;
                while (left && character(doc, left - 1) == ch)
                    left--;
                while (right < doc_length(doc) && character(doc, right) == ch)
                    right++;
                open = start - 1 - left;
                if (open > 0 && open == right - end - 1 && longest_marker(doc, start, end, ch) < open)
                    return remove_inline(doc, text, left, right, open, open, 1);
            }
            open = marker_length(doc, start, end, ch);
            if (open && character(doc, end - 1) == ch) {
                close = 0;
                while (end - close > start && character(doc, end - close - 1) == ch)
                    close++;
                if (open == close && end - start > open + close) {
                    BOOL padded = character(doc, start + open) == L' ' && character(doc, end - close - 1) == L' ';
                    int body = start + open;
                    while (body < end - close && character(doc, body) == L' ')
                        body++;
                    if (longest_marker(doc, start + open, end - close, ch) < open)
                        return remove_inline(doc, text, start, end, open, close, padded && body < end - close);
                }
            }
            size = longest_marker(doc, start, end, ch) + 1;
            if (character(doc, start) == ch || character(doc, end - 1) == ch) {
                trim = 1;
            } else if (character(doc, start) == L' ' && character(doc, end - 1) == L' ') {
                int non_space = start;
                while (non_space < end && character(doc, non_space) == L' ')
                    non_space++;
                trim = non_space < end;
            }
        } else if (exact_markers(doc, start - size, size, ch) && exact_markers(doc, end, size, ch)) {
            return remove_inline(doc, text, start - size, end + size, size, size, 0);
        } else if (end - start > 2 * size && exact_markers(doc, start, size, ch) &&
                   exact_markers(doc, end - size, size, ch)) {
            return remove_inline(doc, text, start, end, size, size, 0);
        }
    }
    return append_character(text, ch, size) && append_character(text, L' ', trim) &&
           append_source(text, doc, start, end) && append_character(text, L' ', trim) &&
           append_character(text, ch, size) &&
           doc_replace_select(doc, start, end, text->units, text->count,
                              oriented(doc, start + size + trim, end + size + trim));
}

static BOOL link(Document *doc, Text *text)
{
    int start = min(doc->selection.anchor, doc->selection.caret);
    int end = max(doc->selection.anchor, doc->selection.caret);
    int at, destination, slash = 0;
    Selection selection;
    if (!append_character(text, L'[', 1))
        return FALSE;
    for (at = start; at < end; at++) {
        WCHAR ch = character(doc, at);
        if ((ch == L'[' || ch == L']') && !(slash % 2) && !append_character(text, L'\\', 1))
            return FALSE;
        if (!append_source(text, doc, at, at + 1))
            return FALSE;
        slash = ch == L'\\' ? slash + 1 : 0;
    }
    if ((slash % 2) && !append_character(text, L'\\', 1))
        return FALSE;
    destination = start + text->count + 2;
    selection = start == end ? (Selection){start + 1, start + 1} : oriented(doc, destination, destination + 8);
    return append_literal(text, L"](https://)", 11) &&
           doc_replace_select(doc, start, end, text->units, text->count, selection);
}

static BOOL fence_block(const Document *doc, LineRange lines, MarkdownDialect dialect, LineRange *fence)
{
    Markdown md = {0};
    int index, after, start, end, open, close;
    WCHAR ch;
    BOOL found = FALSE;
    if (!markdown_parse(&md, doc, dialect))
        return FALSE;
    index = markdown_block_at(&md, lines.start);
    if (index < 0 || md.blocks[index].kind != MARKDOWN_CODE || md.blocks[index].end < lines.end)
        goto done;
    fence->start = md.blocks[index].start;
    after = md.blocks[index].end;
    fence->first = doc_line_at(doc, fence->start);
    fence->last = doc_line_at(doc, after - 1);
    fence->end = doc_line_end(doc, fence->last);
    if (fence->first == fence->last)
        goto done;
    end = doc_line_end(doc, fence->first);
    start = skip_space(doc, fence->start, end);
    if (start == end)
        goto done;
    ch = character(doc, start);
    if (ch != L'`' && ch != L'~')
        goto done;
    open = marker_length(doc, start, end, ch);
    start = skip_space(doc, doc->lines[fence->last], fence->end);
    close = marker_length(doc, start, fence->end, ch);
    found = open >= 3 && close >= open && skip_space(doc, start + close, fence->end) == fence->end;
done:
    markdown_dispose(&md);
    return found;
}

static BOOL toggle_fence(Document *doc, MarkdownDialect dialect, Text *text)
{
    LineRange lines = selected_lines(doc), fence;
    Selection selection = doc->selection;
    int size;
    if (fence_block(doc, lines, dialect, &fence)) {
        int first = doc->lines[fence.first + 1], last = max(first, doc->lines[fence.last] - 1);
        selection.anchor = fence.start + min(last, max(first, selection.anchor)) - first;
        selection.caret = fence.start + min(last, max(first, selection.caret)) - first;
        return append_source(text, doc, first, last) &&
               doc_replace_select(doc, fence.start, fence.end, text->units, text->count, selection);
    }
    size = max(3, longest_marker(doc, lines.start, lines.end, L'`') + 1);
    selection.anchor += size + 1;
    selection.caret += size + 1;
    return append_character(text, L'`', size) && append_character(text, L'\n', 1) &&
           append_source(text, doc, lines.start, lines.end) && append_character(text, L'\n', 1) &&
           append_character(text, L'`', size) &&
           doc_replace_select(doc, lines.start, lines.end, text->units, text->count, selection);
}

BOOL format_apply(Document *doc, FormatCommand command, MarkdownDialect dialect)
{
    Text text = {.newline = doc->default_eol};
    BOOL result;
    if (command <= FORMAT_QUOTE)
        result = change_lines(doc, command, &text);
    else if (command == FORMAT_FENCE)
        result = toggle_fence(doc, dialect, &text);
    else if (command == FORMAT_LINK)
        result = link(doc, &text);
    else
        result = inline_format(doc, command, &text);
    free(text.units);
    return result;
}
