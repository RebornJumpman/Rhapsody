#ifndef RHAPSODY_SEARCH_H
#define RHAPSODY_SEARCH_H

#include "../document/document.h"

enum { SEARCH_TEXT_MAX = 256 };

typedef struct {
    const WCHAR *text;
    int length;
    BOOL match_case, whole_word;
} Search;

BOOL search_matches(const Document *doc, const Search *query, int offset);
int search_next(const Document *doc, const Search *query, BOOL forward);
int search_replace_all(Document *doc, const Search *query, const DocUnit *replacement, int count);

#endif
