#include "../src/document/document.h"
#include "../src/app/search.h"
#include <assert.h>
#include <stdio.h>

static Document doc;

static void write_bytes(const WCHAR *path, const BYTE *data, DWORD size)
{
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD written;
    assert(file != INVALID_HANDLE_VALUE);
    assert(WriteFile(file, data, size, &written, NULL) && written == size);
    assert(CloseHandle(file));
}

static void check_file(const WCHAR *path, const BYTE *expected, DWORD size)
{
    BYTE data[256];
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    DWORD read, i;
    assert(file != INVALID_HANDLE_VALUE);
    assert(ReadFile(file, data, sizeof(data), &read, NULL) && read == size);
    for (i = 0; i < size; i++)
        assert(data[i] == expected[i]);
    CloseHandle(file);
}

static void test_files(const WCHAR *input, const WCHAR *output)
{
    static const BYTE mixed[] = "\xef\xbb\xbf" "alpha\r\n"
        "caf\xc3\xa9\n" "\xf0\x9f\x98\x80\r" "alpha";
    static const BYTE replaced[] = "\xef\xbb\xbf" "X\r\n"
        "caf\xc3\xa9\n" "\xf0\x9f\x98\x80\r" "X";
    static const BYTE invalid[] = "ok\xed\xa0\x80";
    static const BYTE lf[] = "a\nb\n";
    static const BYTE extended[] = "a\nb\n\n";
    Search alpha = {L"alpha", 5, FALSE, TRUE};
    DocUnit replacement = {L'X', 0};
    DWORD error, offset;
    HANDLE lock;

    write_bytes(input, mixed, sizeof(mixed) - 1);
    assert(doc_open(&doc, input, &error, &offset));
    assert(doc.bom && doc.default_eol == EOL_CRLF && doc.line_count == 4 && doc.words == 4);
    assert(doc_next(&doc, doc.lines[2]) == doc.lines[2] + 2);
    assert(doc_previous(&doc, doc.lines[2] + 2) == doc.lines[2]);
    assert(search_next(&doc, &alpha, TRUE) == 0);
    assert(search_next(&doc, &alpha, FALSE) == doc.lines[3]);
    assert(doc_save(&doc, output, &error));
    check_file(output, mixed, sizeof(mixed) - 1);

    assert(search_replace_all(&doc, &alpha, &replacement, 1) == 2);
    assert(doc_modified(&doc) && doc.words == 4);
    lock = CreateFileW(output, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    assert(lock != INVALID_HANDLE_VALUE);
    assert(!doc_save(&doc, output, &error) && doc_modified(&doc));
    CloseHandle(lock);
    check_file(output, mixed, sizeof(mixed) - 1);
    assert(doc_save(&doc, output, &error));
    check_file(output, replaced, sizeof(replaced) - 1);
    assert(doc_undo(&doc, FALSE) && doc_modified(&doc));
    assert(doc_undo(&doc, TRUE) && !doc_modified(&doc));

    write_bytes(input, invalid, sizeof(invalid) - 1);
    assert(!doc_open(&doc, input, &error, &offset) && error == ERROR_NO_UNICODE_TRANSLATION && offset == 2);
    assert(doc_unit(&doc, 0).ch == L'X' && !doc_modified(&doc));
    write_bytes(input, lf, sizeof(lf) - 1);
    assert(doc_open(&doc, input, &error, &offset));
    assert(!doc.bom && doc.default_eol == EOL_LF && doc.line_count == 3);
    replacement = (DocUnit){L'\n', doc.default_eol};
    assert(doc_replace(&doc, 4, 4, &replacement, 1, EDIT_ATOMIC));
    assert(doc_save(&doc, output, &error));
    check_file(output, extended, sizeof(extended) - 1);
}

static void test_grouping(void)
{
    int i;
    DocUnit letter = {L'x', 0};
    doc_dispose(&doc);
    assert(doc_init(&doc));
    for (i = 0; i < 5; i++)
        assert(doc_replace(&doc, i, i, &letter, 1, EDIT_TYPING));
    assert(doc_length(&doc) == 5 && doc.history_count == 1 && doc.words == 1);
    doc_mark_saved(&doc);
    for (i = 5; i > 2; i--)
        assert(doc_replace(&doc, i - 1, i, NULL, 0, EDIT_BACKSPACE));
    assert(doc_length(&doc) == 2 && doc.history_count == 2);
    assert(doc_undo(&doc, FALSE) && doc_length(&doc) == 5 && !doc_modified(&doc));
    assert(doc_replace(&doc, 5, 5, &letter, 1, EDIT_TYPING));
    assert(!doc_undo(&doc, TRUE) && doc_length(&doc) == 6);
    assert(doc_undo(&doc, FALSE) && !doc_modified(&doc));
}

static unsigned int random_value(void)
{
    static unsigned int state = 17;
    state = state * 1664525u + 1013904223u;
    return state >> 8;
}

static void test_random_edits(void)
{
    WCHAR reference[2048] = {0};
    int pass, length = 0;
    doc_dispose(&doc);
    assert(doc_init(&doc));
    for (pass = 0; pass < 2000; pass++) {
        DocUnit insertion[6];
        int start = random_value() % (length + 1);
        int end = start + random_value() % (min(length - start, 5) + 1);
        int count = random_value() % ARRAYSIZE(insertion);
        int i, line = 1, words = 0;
        BOOL previous_word = FALSE;
        for (i = 0; i < count; i++) {
            WCHAR ch = L"ab \n"[random_value() % 4];
            insertion[i] = (DocUnit){ch, ch == L'\n' ? EOL_LF : 0};
        }
        assert(length + count < (int) ARRAYSIZE(reference));
        MoveMemory(reference + start + count, reference + end, (size_t)(length - end) * sizeof(WCHAR));
        for (i = 0; i < count; i++)
            reference[start + i] = insertion[i].ch;
        length += count - (end - start);
        assert(doc_replace(&doc, start, end, insertion, count, EDIT_ATOMIC));
        assert(doc_length(&doc) == length && doc.lines[0] == 0);
        for (i = 0; i < length; i++) {
            WCHAR ch = reference[i];
            BOOL word = ch == L'a' || ch == L'b';
            assert(doc_unit(&doc, i).ch == ch);
            if (ch == L'\n')
                assert(doc.lines[line++] == i + 1);
            words += word && !previous_word;
            previous_word = word;
        }
        assert(doc.line_count == line && doc.words == words);
    }
}

int main(void)
{
    WCHAR temporary[MAX_PATH], input[MAX_PATH], output[MAX_PATH];
    assert(GetTempPathW(ARRAYSIZE(temporary), temporary) > 0);
    assert(GetTempFileNameW(temporary, L"rhi", 0, input));
    assert(GetTempFileNameW(temporary, L"rho", 0, output));
    assert(doc_init(&doc));
    test_files(input, output);
    test_grouping();
    test_random_edits();
    doc_dispose(&doc);
    assert(DeleteFileW(input));
    assert(DeleteFileW(output));
    puts("Source document tests passed.");
    return 0;
}
