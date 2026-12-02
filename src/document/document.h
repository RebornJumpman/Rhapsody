#ifndef RHAPSODY_DOCUMENT_H
#define RHAPSODY_DOCUMENT_H

#include <windows.h>

enum { EOL_CRLF = 1, EOL_LF, EOL_CR };
enum { EDIT_ATOMIC, EDIT_TYPING, EDIT_BACKSPACE, EDIT_DELETE };
enum { DOC_LIMIT = 32 * 1024 * 1024, UNDO_LIMIT = 256 };

typedef struct {
    WCHAR ch;
    BYTE eol;
} DocUnit;

typedef struct {
    int anchor, caret;
} Selection;

typedef struct {
    int start, removed, inserted, group;
    DocUnit *before, *after;
    Selection old_selection, new_selection;
    unsigned long long previous_revision, revision;
} Edit;

typedef struct {
    DocUnit *units;
    int capacity, gap_start, gap_end;
    int *lines;
    int line_count, line_capacity, words;
    BYTE default_eol;
    BOOL bom;
    Selection selection;
    Edit history[UNDO_LIMIT];
    int history_count, history_cursor;
    unsigned long long revision, saved_revision, next_revision;
} Document;

BOOL doc_init(Document *doc);
void doc_dispose(Document *doc);
int doc_length(const Document *doc);
DocUnit doc_unit(const Document *doc, int offset);
int doc_line_at(const Document *doc, int offset);
int doc_line_end(const Document *doc, int line);
BOOL doc_word_char(WCHAR ch);
int doc_next(const Document *doc, int offset);
int doc_previous(const Document *doc, int offset);
BOOL doc_replace(Document *doc, int start, int end, const DocUnit *units, int count, int group);
BOOL doc_replace_select(Document *doc, int start, int end, const DocUnit *units, int count, Selection selection);
BOOL doc_undo(Document *doc, BOOL redo);
void doc_break_group(Document *doc);
void doc_mark_saved(Document *doc);
BOOL doc_modified(const Document *doc);
BOOL doc_from_utf16(const WCHAR *text, int length, BYTE eol, DocUnit **units, int *count);

BOOL doc_open(Document *doc, const WCHAR *path, DWORD *error, DWORD *bad_byte);
BOOL doc_save(Document *doc, const WCHAR *path, DWORD *error);

#endif
