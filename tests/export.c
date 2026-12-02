#include "../src/output/output.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); exit(1); \
} } while (0)

static Document doc;
static Markdown md;

static void build_model(const WCHAR *text, MarkdownDialect dialect)
{
    DocUnit *units;
    int count;
    doc_dispose(&doc);
    CHECK(doc_init(&doc));
    CHECK(doc_from_utf16(text, lstrlenW(text), EOL_LF, &units, &count));
    CHECK(doc_replace(&doc, 0, 0, units, count, EDIT_ATOMIC));
    free(units);
    CHECK(markdown_parse(&md, &doc, dialect));
}

static DWORD read_output(const WCHAR *path, char *data, DWORD size)
{
    DWORD read;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    CHECK(file != INVALID_HANDLE_VALUE);
    CHECK(ReadFile(file, data, size - 1, &read, NULL));
    data[read] = 0;
    CloseHandle(file);
    return read;
}

static void test_html(const WCHAR *directory)
{
    WCHAR target[MAX_PATH], source[MAX_PATH], assets[MAX_PATH];
    char data[32768], *uri, *end;
    DWORD error;
    wsprintfW(target, L"%s\\output.html", directory);
    CHECK(GetFullPathNameW(L"tests\\phase5.md", MAX_PATH, source, NULL));
    build_model(L"# Heading\n\n**bold** [safe](https://example.org/?a=1&amp;b=2) "
                L"[unsafe](javascript:alert) ![a &amp; b](assets/sample.png) "
                L"![gone](missing.png)\n\n> Quote\n\n"
                L"- [x] Done\n\n| Left | Right |\n| :--- | ---: |\n| one | two |\n\n"
                L"<script>no</script>\n", MD_GFM);
    CHECK(export_html(&md, source, target, TRUE, &error));
    read_output(target, data, sizeof(data));
    CHECK(strstr(data, "<style>") && strstr(data, "<h1>Heading</h1>") && strstr(data, "<table>"));
    CHECK(strstr(data, "<strong>bold</strong>") && strstr(data, "text-align:right"));
    CHECK(strstr(data, "a=1&amp;b=2") && !strstr(data, "javascript:") && !strstr(data, "<script>"));
    CHECK(strstr(data, "&lt;script&gt;") && strstr(data, "disabled checked"));
    CHECK(strstr(data, "alt=\"a &amp; b\" src=\"data:image/png;base64,iVBORw0KGgo"));
    CHECK(strstr(data, "class=\"missing-image\">gone"));

    CHECK(export_html(&md, source, target, FALSE, &error));
    read_output(target, data, sizeof(data));
    uri = strstr(data, "src=\"assets/export-");
    CHECK(uri);
    uri += 5;
    end = strchr(uri, '"');
    CHECK(end && !strstr(data, "data:image"));
    {
        WCHAR image_pathname[MAX_PATH];
        int base = wsprintfW(image_pathname, L"%s\\", directory);
        CHECK(end - uri < MAX_PATH - base);
        while (uri < end) {
            image_pathname[base++] = (WCHAR)(*uri == '/' ? '\\' : *uri);
            uri++;
        }
        image_pathname[base] = 0;
        CHECK(DeleteFileW(image_pathname));
    }
    wsprintfW(assets, L"%s\\assets", directory);
    CHECK(RemoveDirectoryW(assets) && DeleteFileW(target));

    build_model(L"---\ntitle: Caf\x00e9\n...\n\nSee[^n] $x < y$.\n\nTerm\n: Definition.\n\n"
                L"[^n]: Note body.\n", MD_PANDOC);
    CHECK(export_html(&md, L"", target, TRUE, &error));
    read_output(target, data, sizeof(data));
    CHECK(strstr(data, "<title>Caf\xc3\xa9</title>"));
    CHECK(strstr(data, "href=\"#fn-1\"") && strstr(data, "id=\"fn-1\""));
    CHECK(strstr(data, "<dl><dt><strong>Term</strong></dt><dd>Definition.</dd></dl>"));
    CHECK(strstr(data, "$x &lt; y$") && DeleteFileW(target));
}

static void test_pdf(const WCHAR *directory, BOOL samples)
{
    WCHAR target[MAX_PATH], source[MAX_PATH], markdown[19000];
    char data[65536], *xref, *start;
    DWORD size, error, i;
    int used;
    CHECK(GetFullPathNameW(L"tests\\phase5.md", MAX_PATH, source, NULL));
    used = wsprintfW(markdown, L"# Rhapsody PDF export\n\n"
                     L"WinAnsi sample: Caf\x00e9, \x20ac and \x2014. **Bold** and *italic* text.\n\n"
                     L"Fallback character: \xd83d\xde42\n\n"
                     L"![Color pattern with transparency](assets/sample.png)\n\n"
                     L"> Quoted text with styled output.\n\n| Item | Value |\n| :--- | ---: |\n| Left | Right |\n\n"
                     L"This paragraph is long enough to verify wrapping. The next sentence intentionally extends "
                     L"beyond the body width and ends with the text Last wrapped words.\n\n");
    for (i = 1; i <= 130; i++)
        used += wsprintfW(markdown + used, L"Paragraph %03lu. This sentence checks wrapping and pagination in the exported PDF.\n\n", i);
    build_model(markdown, MD_GFM);
    CHECK(pdf_unencodable(&md) == 1);
    wsprintfW(target, L"%s\\output.pdf", directory);
    CHECK(export_pdf(&md, source, target, &error));
    size = read_output(target, data, sizeof(data));
    for (i = 0; i < size; i++)
        if (!data[i]) data[i] = 1;
    CHECK(!memcmp(data, "%PDF-1.4", 8));
    CHECK(strstr(data, "/BaseFont /Courier") && strstr(data, "/WinAnsiEncoding"));
    CHECK(strstr(data, "/Subtype /Image") && strstr(data, "/SMask") && strstr(data, "/FlateDecode"));
    CHECK(strstr(data, "/Count ") && !strstr(data, "/Count 1 "));
    start = strstr(data, "startxref\n");
    CHECK(start);
    i = strtoul(start + 10, NULL, 10);
    CHECK(size >= 5 && i <= size - 5);
    xref = data + i;
    CHECK(!memcmp(xref, "xref\n", 5));
    CHECK(DeleteFileW(target));
    if (samples) {
        CHECK(export_pdf(&md, source, L"build\\sample-phase7.pdf", &error));
        CHECK(export_html(&md, source, L"build\\sample-phase7.html", TRUE, &error));
    }
    build_model(L"", MD_COMMONMARK);
    CHECK(export_pdf(&md, source, target, &error) && DeleteFileW(target));
}

int main(int argc, char **argv)
{
    WCHAR temporary[MAX_PATH], directory[MAX_PATH];
    DWORD length = GetTempPathW(MAX_PATH, temporary);
    CHECK(length && length < MAX_PATH);
    CHECK(GetTempFileNameW(temporary, L"rh7", 0, directory));
    CHECK(lstrlenW(directory) < MAX_PATH - 80);
    CHECK(DeleteFileW(directory) && CreateDirectoryW(directory, NULL));
    test_html(directory);
    test_pdf(directory, argc > 1 && !strcmp(argv[1], "--samples"));
    CHECK(RemoveDirectoryW(directory));
    doc_dispose(&doc);
    markdown_dispose(&md);
    puts("HTML export semantics, escaping, UTF-8 and image modes passed.");
    puts("PDF pagination, base-14 WinAnsi fonts, Flate streams, images and xref passed.");
    return 0;
}
