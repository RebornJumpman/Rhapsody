#include "document.h"
#include <stdlib.h>
#include <string.h>

#define UNDO_BYTES (1024 * 1024)
#define GROUP_UNITS 256

static BOOL high_surrogate(WCHAR ch) { return ch >= 0xd800 && ch <= 0xdbff; }
static BOOL low_surrogate(WCHAR ch) { return ch >= 0xdc00 && ch <= 0xdfff; }

static BOOL combining(WCHAR ch)
{
    WORD kind = 0;
    return ch >= 0x300 && GetStringTypeW(CT_CTYPE3, &ch, 1, &kind) &&
           (kind & (C3_NONSPACING | C3_VOWELMARK)) != 0;
}

BOOL doc_word_char(WCHAR ch)
{
    WORD kind = 0;
    if (ch < 128)
        return (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z') ||
               (ch >= L'0' && ch <= L'9') || ch == L'_';
    return high_surrogate(ch) || low_surrogate(ch) || combining(ch) ||
           (GetStringTypeW(CT_CTYPE1, &ch, 1, &kind) && (kind & (C1_ALPHA | C1_DIGIT)));
}

int doc_length(const Document *doc)
{
    return doc->capacity - (doc->gap_end - doc->gap_start);
}

DocUnit doc_unit(const Document *doc, int offset)
{
    if (offset >= doc->gap_start)
        offset += doc->gap_end - doc->gap_start;
    return doc->units[offset];
}

int doc_next(const Document *doc, int offset)
{
    int length = doc_length(doc);
    if (offset >= length)
        return length;
    if (high_surrogate(doc_unit(doc, offset++).ch) && offset < length &&
        low_surrogate(doc_unit(doc, offset).ch))
        offset++;
    while (offset < length && doc_unit(doc, offset - 1).ch != L'\n' &&
           combining(doc_unit(doc, offset).ch))
        offset++;
    return offset;
}

int doc_previous(const Document *doc, int offset)
{
    if (!offset)
        return 0;
    offset--;
    while (offset && combining(doc_unit(doc, offset).ch) && doc_unit(doc, offset - 1).ch != L'\n')
        offset--;
    if (offset && low_surrogate(doc_unit(doc, offset).ch) &&
        high_surrogate(doc_unit(doc, offset - 1).ch))
        offset--;
    return offset;
}

static int expanded_capacity(int allocated, int need)
{
    int size = allocated < 64 ? 64 : allocated;
    while (size < need)
        size += size / 2;
    return size;
}

static BOOL reserve_lines(Document *doc, int need)
{
    int capacity;
    int *lines;
    if (need <= doc->line_capacity)
        return TRUE;
    capacity = expanded_capacity(doc->line_capacity, need);
    lines = realloc(doc->lines, (size_t)capacity * sizeof(*lines));
    if (!lines)
        return FALSE;
    doc->lines = lines;
    doc->line_capacity = capacity;
    return TRUE;
}

BOOL doc_init(Document *doc)
{
    memset(doc, 0, sizeof(*doc));
    doc->default_eol = EOL_CRLF;
    if (!reserve_lines(doc, 1))
        return FALSE;
    doc->line_count = 1;
    doc->lines[0] = 0;
    return TRUE;
}

static void discard(Edit *edit)
{
    free(edit->before);
    free(edit->after);
}

void doc_dispose(Document *doc)
{
    int i;
    for (i = 0; i < doc->history_count; i++)
        discard(&doc->history[i]);
    free(doc->lines);
    free(doc->units);
}

int doc_line_at(const Document *doc, int offset)
{
    int low = 0, high = doc->line_count;
    while (low + 1 < high) {
        int middle = low + (high - low) / 2;
        if (doc->lines[middle] <= offset)
            low = middle;
        else
            high = middle;
    }
    return low;
}

int doc_line_end(const Document *doc, int line)
{
    return line + 1 < doc->line_count ? doc->lines[line + 1] - 1 : doc_length(doc);
}

static BOOL reserve_units(Document *doc, int need)
{
    int capacity, tail;
    DocUnit *units;
    if (need <= doc->capacity)
        return TRUE;
    capacity = expanded_capacity(doc->capacity, need);
    units = realloc(doc->units, (size_t)capacity * sizeof(*units));
    if (!units)
        return FALSE;
    tail = doc->capacity - doc->gap_end;
    memmove(units + capacity - tail, units + doc->gap_end, (size_t)tail * sizeof(*units));
    doc->gap_end = capacity - tail;
    doc->capacity = capacity;
    doc->units = units;
    return TRUE;
}

static void move_gap(Document *doc, int start)
{
    int move = start - doc->gap_start;
    if (move < 0)
        memmove(doc->units + doc->gap_end + move, doc->units + start,
                (size_t)-move * sizeof(*doc->units));
    else if (move > 0)
        memmove(doc->units + doc->gap_start, doc->units + doc->gap_end,
                (size_t)move * sizeof(*doc->units));
    doc->gap_start = start;
    doc->gap_end += move;
}

static int words_between(const Document *doc, int start, int end)
{
    int offset, words = 0;
    BOOL previous = start && doc_word_char(doc_unit(doc, start - 1).ch);
    for (offset = start; offset < end; offset++) {
        BOOL current = doc_word_char(doc_unit(doc, offset).ch);
        words += current && !previous;
        previous = current;
    }
    return words;
}

static void release_unused_capacity(Document *doc)
{
    int length = doc_length(doc);
    if (doc->capacity >= 1024 * 1024 && length < doc->capacity / 4) {
        int capacity = expanded_capacity(0, length + 64);
        DocUnit *units;
        move_gap(doc, length);
        units = realloc(doc->units, (size_t)capacity * sizeof(*units));
        if (units) {
            doc->units = units;
            doc->gap_end = doc->capacity = capacity;
        }
    }
    if (doc->line_capacity >= 1024 * 1024 && doc->line_count < doc->line_capacity / 4) {
        int capacity = expanded_capacity(0, doc->line_count + 64);
        int *lines = realloc(doc->lines, (size_t)capacity * sizeof(*lines));
        if (lines) {
            doc->lines = lines;
            doc->line_capacity = capacity;
        }
    }
}

static BOOL change(Document *doc, int start, int end, const DocUnit *units, int count)
{
    int length = doc_length(doc);
    int suffix = end < length;
    int first = doc_line_at(doc, start) + 1;
    int last = doc_line_at(doc, end) + 1;
    int added = 0, offset, tail, delta = count - (end - start), before;

    for (offset = 0; offset < count; offset++)
        added += units[offset].ch == L'\n';
    if (length + delta > DOC_LIMIT || !reserve_units(doc, length + delta) ||
        !reserve_lines(doc, doc->line_count + added - (last - first)))
        return FALSE;

    before = words_between(doc, start, end + suffix);
    move_gap(doc, start);
    doc->gap_end += end - start;
    if (count)
        memcpy(doc->units + start, units, (size_t)count * sizeof(*units));
    doc->gap_start += count;
    doc->words += words_between(doc, start, start + count + suffix) - before;

    tail = doc->line_count - last;
    doc->line_count = first + added + tail;
    if (delta || added != last - first) {
        memmove(doc->lines + first + added, doc->lines + last, (size_t)tail * sizeof(*doc->lines));
        for (offset = first + added; offset < doc->line_count; offset++)
            doc->lines[offset] += delta;
    }
    for (offset = 0; offset < count && added; offset++) {
        if (units[offset].ch == L'\n') {
            doc->lines[first++] = start + offset + 1;
            added--;
        }
    }
    if (delta < 0)
        release_unused_capacity(doc);
    return TRUE;
}

static void evict_oldest(Document *doc)
{
    discard(&doc->history[0]);
    doc->history_count--;
    doc->history_cursor--;
    memmove(doc->history, doc->history + 1, (size_t)doc->history_count * sizeof(Edit));
}

static void trim_history(Document *doc)
{
    size_t used = 0;
    int i;
    for (i = doc->history_count - 1; i >= 0; i--) {
        const Edit *edit = &doc->history[i];
        used += (size_t)(edit->removed + edit->inserted) * sizeof(DocUnit);
        if (used > UNDO_BYTES) {
            int remove = i + 1;
            if (remove == doc->history_count)
                remove--;
            while (remove--)
                evict_oldest(doc);
            return;
        }
    }
}

static BOOL join_edit(Edit *last, Edit *edit)
{
    int extra = edit->inserted + edit->removed;
    int previous = last->inserted + last->removed;
    DocUnit *grown;
    if (!edit->group || last->group != edit->group || previous + extra > GROUP_UNITS ||
        last->new_selection.anchor != edit->old_selection.anchor ||
        last->new_selection.caret != edit->old_selection.caret)
        return FALSE;
    if (edit->group == EDIT_TYPING) {
        if (last->start + last->inserted != edit->start)
            return FALSE;
        grown = realloc(last->after, (size_t)(previous + extra) * sizeof(*grown));
        if (!grown)
            return FALSE;
        last->after = grown;
        memcpy(grown + previous, edit->after, (size_t)extra * sizeof(*grown));
    } else {
        if ((edit->group == EDIT_BACKSPACE && edit->start + extra != last->start) ||
            (edit->group == EDIT_DELETE && edit->start != last->start))
            return FALSE;
        grown = realloc(last->before, (size_t)(previous + extra) * sizeof(*grown));
        if (!grown)
            return FALSE;
        last->before = grown;
        if (edit->group == EDIT_BACKSPACE) {
            memmove(grown + extra, grown, (size_t)previous * sizeof(*grown));
            memcpy(grown, edit->before, (size_t)extra * sizeof(*grown));
            last->start = edit->start;
        } else {
            memcpy(grown + previous, edit->before, (size_t)extra * sizeof(*grown));
        }
    }
    last->removed += edit->removed;
    last->inserted += edit->inserted;
    last->new_selection = edit->new_selection;
    last->revision = edit->revision;
    return TRUE;
}

static BOOL replace_with_selection(Document *doc, int start, int end, const DocUnit *units, int count,
                                   int group, Selection selection)
{
    Edit edit = {0};
    int i;
    if (start == end && !count)
        return TRUE;
    if (count > DOC_LIMIT - (doc_length(doc) - (end - start))) {
        SetLastError(ERROR_FILE_TOO_LARGE);
        return FALSE;
    }
    edit.start = start;
    edit.removed = end - start;
    edit.inserted = count;
    edit.group = doc->selection.anchor == doc->selection.caret ? group : EDIT_ATOMIC;
    edit.old_selection = doc->selection;
    edit.new_selection = selection;
    edit.previous_revision = doc->revision;
    edit.revision = doc->next_revision + 1;
    if (edit.removed) {
        edit.before = malloc((size_t)edit.removed * sizeof(*edit.before));
        if (!edit.before)
            goto failed;
        for (i = 0; i < edit.removed; i++)
            edit.before[i] = doc_unit(doc, start + i);
    }
    if (count) {
        edit.after = malloc((size_t)count * sizeof(*edit.after));
        if (!edit.after)
            goto failed;
        memcpy(edit.after, units, (size_t)count * sizeof(*units));
    }
    if (!change(doc, start, end, units, count))
        goto failed;
    while (doc->history_count > doc->history_cursor)
        discard(&doc->history[--doc->history_count]);
    if (doc->history_count && join_edit(&doc->history[doc->history_count - 1], &edit)) {
        discard(&edit);
    } else {
        if (doc->history_count == UNDO_LIMIT)
            evict_oldest(doc);
        doc->history[doc->history_count++] = edit;
        doc->history_cursor++;
    }
    doc->revision = doc->next_revision = edit.revision;
    doc->selection = edit.new_selection;
    trim_history(doc);
    return TRUE;

failed:
    discard(&edit);
    SetLastError(ERROR_NOT_ENOUGH_MEMORY);
    return FALSE;
}

BOOL doc_replace(Document *doc, int start, int end, const DocUnit *units, int count, int group)
{
    Selection selection = {start + count, start + count};
    return replace_with_selection(doc, start, end, units, count, group, selection);
}

BOOL doc_replace_select(Document *doc, int start, int end, const DocUnit *units, int count, Selection selection)
{
    return replace_with_selection(doc, start, end, units, count, EDIT_ATOMIC, selection);
}

void doc_break_group(Document *doc)
{
    if (doc->history_cursor)
        doc->history[doc->history_cursor - 1].group = EDIT_ATOMIC;
}

BOOL doc_undo(Document *doc, BOOL redo)
{
    Edit *edit;
    if (redo ? doc->history_cursor == doc->history_count : !doc->history_cursor)
        return FALSE;
    edit = &doc->history[doc->history_cursor - !redo];
    if (!change(doc, edit->start, edit->start + (redo ? edit->removed : edit->inserted),
                redo ? edit->after : edit->before, redo ? edit->inserted : edit->removed))
        return FALSE;
    edit->group = EDIT_ATOMIC;
    doc->history_cursor += redo ? 1 : -1;
    doc->revision = redo ? edit->revision : edit->previous_revision;
    doc->selection = redo ? edit->new_selection : edit->old_selection;
    doc_break_group(doc);
    return TRUE;
}

void doc_mark_saved(Document *doc)
{
    doc->saved_revision = doc->revision;
    doc_break_group(doc);
}

BOOL doc_modified(const Document *doc)
{
    return doc->revision != doc->saved_revision;
}

BOOL doc_from_utf16(const WCHAR *text, int length, BYTE eol, DocUnit **units, int *count)
{
    int in, out = 0;
    DocUnit *result;
    if (length > DOC_LIMIT)
        return FALSE;
    result = length ? malloc((size_t)length * sizeof(*result)) : NULL;
    if (length && !result)
        return FALSE;
    for (in = 0; in < length; in++) {
        WCHAR ch = text[in];
        BYTE kind = 0;
        if (ch == L'\r' || ch == L'\n') {
            if (ch == L'\r' && in + 1 < length && text[in + 1] == L'\n')
                in++;
            ch = L'\n';
            kind = eol;
        } else if ((high_surrogate(ch) && (in + 1 == length || !low_surrogate(text[in + 1]))) ||
                   (low_surrogate(ch) && (!in || !high_surrogate(text[in - 1])))) {
            ch = 0xfffd;
        }
        result[out++] = (DocUnit){ch, kind};
    }
    *units = result;
    *count = out;
    return TRUE;
}

/* The decoder transfers its buffer only after the line index fits in memory. */
BOOL doc_load_units(Document *doc, DocUnit *units, int count)
{
    int i, lines = 1;
    for (i = 0; i < count; i++)
        lines += units[i].ch == L'\n';
    if (!reserve_lines(doc, lines))
        return FALSE;
    doc->units = units;
    doc->capacity = doc->gap_start = doc->gap_end = count;
    doc->words = words_between(doc, 0, count);
    for (i = 0; i < count; i++)
        if (units[i].ch == L'\n')
            doc->lines[doc->line_count++] = i + 1;
    return TRUE;
}
