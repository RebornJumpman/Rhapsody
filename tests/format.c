#include "../src/editor/format.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

static Document doc;

static void load(const WCHAR *source, int anchor, int caret)
{
    DocUnit *units;
    int count;
    doc_dispose(&doc);
    CHECK(doc_init(&doc));
    CHECK(doc_from_utf16(source, lstrlenW(source), EOL_LF, &units, &count));
    CHECK(doc_replace(&doc, 0, 0, units, count, EDIT_ATOMIC));
    free(units);
    doc.selection = (Selection){anchor, caret};
    doc_mark_saved(&doc);
}

static void check(const WCHAR *expected, int anchor, int caret)
{
    int i;
    CHECK(lstrlenW(expected) == doc_length(&doc));
    for (i = 0; i < doc_length(&doc); i++)
        CHECK(doc_unit(&doc, i).ch == expected[i]);
    CHECK(doc.selection.anchor == anchor && doc.selection.caret == caret);
}

static void apply(FormatCommand command)
{
    CHECK(format_apply(&doc, command, MD_COMMONMARK));
}

static void test_paragraph_commands(void)
{
    load(L"one\ntwo\nlast", 8, 0);
    doc.default_eol = EOL_CRLF;
    apply(FORMAT_NUMBERS);
    check(L"1. one\n2. two\nlast", 14, 3);
    CHECK(doc_unit(&doc, 6).eol == EOL_LF);
    CHECK(doc_undo(&doc, FALSE));
    check(L"one\ntwo\nlast", 8, 0);
    CHECK(!doc_modified(&doc));
    CHECK(doc_undo(&doc, TRUE));
    check(L"1. one\n2. two\nlast", 14, 3);
    apply(FORMAT_BULLETS);
    check(L"- one\n- two\nlast", 12, 2);
    apply(FORMAT_BULLETS);
    check(L"one\ntwo\nlast", 8, 0);
    apply(FORMAT_QUOTE);
    check(L"> one\n> two\nlast", 12, 2);
    apply(FORMAT_QUOTE);
    check(L"one\ntwo\nlast", 8, 0);
    load(L"> - ## Topic\n", 10, 10);
    apply(FORMAT_HEADING_4);
    check(L"> - #### Topic\n", 12, 12);
    doc_mark_saved(&doc);
    apply(FORMAT_HEADING_4);
    CHECK(!doc_modified(&doc));
}

static void test_inline_commands(void)
{
    load(L"two words", 9, 4);
    apply(FORMAT_BOLD);
    check(L"two **words**", 11, 6);
    CHECK(doc_undo(&doc, FALSE));
    check(L"two words", 9, 4);
    CHECK(doc_undo(&doc, TRUE));
    check(L"two **words**", 11, 6);
    apply(FORMAT_BOLD);
    check(L"two words", 9, 4);
    load(L" edge ", 0, 6);
    apply(FORMAT_ITALIC);
    check(L" *edge* ", 2, 6);
    load(L"", 0, 0);
    apply(FORMAT_BOLD);
    check(L"****", 2, 2);
    apply(FORMAT_BOLD);
    check(L"", 0, 0);
    load(L"`edge` tail", 0, 11);
    apply(FORMAT_CODE);
    check(L"`` `edge` tail ``", 3, 14);
    apply(FORMAT_CODE);
    check(L"`edge` tail", 0, 11);
    load(L"br[ack]et", 0, 9);
    apply(FORMAT_LINK);
    check(L"[br\\[ack\\]et](https://)", 14, 22);
    CHECK(doc_undo(&doc, FALSE));
    check(L"br[ack]et", 0, 9);
    load(L"", 0, 0);
    apply(FORMAT_LINK);
    check(L"[](https://)", 1, 1);
}

static void test_fences(void)
{
    load(L"raw ``` text\nsecond\nafter", 2, 19);
    doc.default_eol = EOL_CR;
    apply(FORMAT_FENCE);
    check(L"````\nraw ``` text\nsecond\n````\nafter", 7, 24);
    CHECK(doc_unit(&doc, 4).eol == EOL_CR && doc_unit(&doc, 17).eol == EOL_LF);
    apply(FORMAT_FENCE);
    check(L"raw ``` text\nsecond\nafter", 2, 19);
    load(L"~~~c\nhello\n~~~\n", 7, 7);
    apply(FORMAT_FENCE);
    check(L"hello\n", 2, 2);
    load(L"", 0, 0);
    apply(FORMAT_FENCE);
    check(L"```\n\n```", 4, 4);
}

int main(void)
{
    test_paragraph_commands();
    test_inline_commands();
    test_fences();
    doc_dispose(&doc);
    puts("Formatting commands, selections and atomic undo passed.");
    return 0;
}
