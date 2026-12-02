#include "search.h"
#include <stdlib.h>
#include <string.h>

static WCHAR folded(WCHAR ch)
{
    return ch >= L'A' && ch <= L'Z' ? ch + (L'a' - L'A') : ch;
}

BOOL search_matches(const Document *doc, const Search *query, int offset)
{
    int i, end = offset + query->length, length = doc_length(doc);
    WCHAR candidate[SEARCH_TEXT_MAX];
    if (!query->length || offset < 0 || end > length)
        return FALSE;
    if (query->whole_word &&
        ((offset && doc_word_char(doc_unit(doc, offset - 1).ch)) ||
         (end < length && doc_word_char(doc_unit(doc, end).ch))))
        return FALSE;
    for (i = 0; i < query->length; i++) {
        WCHAR ch = doc_unit(doc, offset + i).ch, wanted = query->text[i];
        if (ch == wanted || (!query->match_case && folded(ch) == folded(wanted)))
            continue;
        if (query->match_case || (ch < 128 && wanted < 128))
            return FALSE;
        break;
    }
    if (i == query->length)
        return TRUE;
    for (i = 0; i < query->length; i++)
        candidate[i] = doc_unit(doc, offset + i).ch;
    return CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE, candidate, query->length,
                          query->text, query->length) == CSTR_EQUAL;
}

int search_next(const Document *doc, const Search *query, BOOL forward)
{
    Selection selection = doc->selection;
    int limit = doc_length(doc) - query->length;
    int offset, i;
    if (!query->length || limit < 0)
        return -1;
    offset = forward ? max(selection.anchor, selection.caret) : min(selection.anchor, selection.caret) - 1;
    if (offset > limit || offset < 0)
        offset = forward ? 0 : limit;
    for (i = 0; i <= limit; i++) {
        if (search_matches(doc, query, offset))
            return offset;
        if (forward)
            offset = offset == limit ? 0 : offset + 1;
        else
            offset = offset == 0 ? limit : offset - 1;
    }
    return -1;
}

int search_replace_all(Document *doc, const Search *query, const DocUnit *replacement, int count)
{
    int length = doc_length(doc), limit = length - query->length;
    int first = -1, last = -1, offset, hits = 0, used = 0;
    long long final_length;
    DocUnit *edited;
    BOOL success;
    if (!query->length)
        return 0;
    for (offset = 0; offset <= limit; ) {
        if (!search_matches(doc, query, offset)) {
            offset++;
            continue;
        }
        if (first < 0)
            first = offset;
        offset += query->length;
        last = offset;
        hits++;
    }
    if (!hits)
        return 0;
    final_length = (long long)length + (long long)hits * (count - query->length);
    if (final_length > DOC_LIMIT)
        return -1;
    final_length -= length - (last - first);
    edited = final_length ? malloc((size_t)final_length * sizeof(*edited)) : NULL;
    if (final_length && !edited)
        return -1;
    for (offset = first; offset < last; ) {
        if (search_matches(doc, query, offset)) {
            if (count)
                memcpy(edited + used, replacement, (size_t)count * sizeof(*edited));
            used += count;
            offset += query->length;
        } else {
            edited[used++] = doc_unit(doc, offset++);
        }
    }
    success = doc_replace(doc, first, last, edited, used, EDIT_ATOMIC);
    free(edited);
    return success ? hits : -1;
}
