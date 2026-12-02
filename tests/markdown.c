#include "../src/markdown/markdown.h"
#include "../src/render/layout.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#undef assert
#define assert(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

static Document doc;
static Markdown md;

static void load(const WCHAR *source, MarkdownDialect dialect)
{
    DocUnit *units;
    int count, i, last = 0;
    doc_dispose(&doc);
    assert(doc_init(&doc));
    assert(doc_from_utf16(source, lstrlenW(source), EOL_LF, &units, &count));
    assert(doc_replace(&doc, 0, 0, units, count, EDIT_ATOMIC));
    free(units);
    assert(markdown_parse(&md, &doc, dialect));
    assert(md.length == count && md.dialect == dialect);
    assert(md.nodes[md.root].kind == MD_NODE_DOCUMENT && md.nodes[md.root].parent == -1);
    for (i = 0; i < md.block_count; i++) {
        const MarkdownBlock *block = &md.blocks[i];
        int j;
        assert(block->start >= last && block->end > block->start && block->end <= count);
        assert(block->start == 0 || source[block->start - 1] == L'\n');
        assert(block->end == count || source[block->end - 1] == L'\n');
        assert(markdown_block_at(&md, block->start) == i);
        assert(markdown_block_at(&md, block->end - 1) == i);
        assert(md.nodes[block->node].block == i && md.nodes[block->node].kind == MD_NODE_LEAF);
        last = block->end;
        for (j = block->first_run; j < block->first_run + block->run_count; j++) {
            const MarkdownRun *run = &md.runs[j];
            assert(run->start >= block->start && run->end >= run->start && run->end <= block->end);
            assert(run->length >= 0);
            if (run->source)
                assert(run->end - run->start == run->length && run->text == run->start);
        }
    }
}

static int where(const WCHAR *text)
{
    const WCHAR *found = wcsstr(md.source, text);
    assert(found);
    return (int)(found - md.source);
}

static const MarkdownBlock *block_at(const WCHAR *text)
{
    int index = markdown_block_at(&md, where(text));
    assert(index >= 0);
    return &md.blocks[index];
}

static const MarkdownRun *find_run(const MarkdownBlock *block, const WCHAR *text)
{
    int index, len = lstrlenW(text);
    for (index = block->first_run; index < block->first_run + block->run_count; index++) {
        const MarkdownRun *run = &md.runs[index];
        if (run->length == len && !memcmp(markdown_text(&md, run), text, len * sizeof(WCHAR)))
            return run;
    }
    return NULL;
}

static void test_commonmark(void)
{
    const MarkdownBlock *block;
    const MarkdownRun *run;
    load(L"[reference]: https://example.org\n"
         L"Setext title\n============\n\n"
         L"- Outer\n  - inner *em*\n\n"
         L"> quote\nlazy continuation\n\n"
         L"~~~c\n  int value;\n~~~\n\n"
         L"---\n\n"
         L"A &amp; B \\* [label][reference] ![alt](pic.png)\n", MD_COMMONMARK);
    assert(markdown_block_at(&md, 0) == -1);
    block = block_at(L"Setext title");
    assert(block->kind == MARKDOWN_HEADING && block->level == 1 && block->end == where(L"\n\n-") + 1);
    block = block_at(L"inner");
    assert(block->list_depth == 2);
    assert(md.nodes[md.nodes[block->node].parent].kind == MD_NODE_ITEM);
    assert(find_run(block, L"em")->style & MD_ITALIC);
    assert(block_at(L"lazy continuation")->quote_depth == 1);
    block = block_at(L"~~~c");
    assert(block == block_at(L"~~~\n\n") && block->kind == MARKDOWN_CODE);
    assert(block_at(L"---")->kind == MARKDOWN_RULE);
    block = block_at(L"A &amp;");
    run = find_run(block, L"&");
    assert(run && run->start == where(L"&amp;") && run->end == run->start + 5);
    run = find_run(block, L"*");
    assert(run && run->start == where(L"\\*") && run->end == run->start + 2);
    run = find_run(block, L"label");
    assert(run && (run->style & MD_LINK) && run->destination_length == 19);
    run = find_run(block, L"alt");
    assert(run && (run->style & MD_PICTURE) && run->destination_length == 7);
}

static void test_gfm(void)
{
    const WCHAR *source = L"- [x] Done\n\n~~delete~~ https://example.org\n\n| A | B |\n| - | - |\n| x | y |\n| z |\n";
    const MarkdownBlock *block;
    const MarkdownRun *run;
    load(source, MD_GFM);
    assert(find_run(block_at(L"Done"), L"[x] "));
    assert(find_run(block_at(L"delete"), L"delete")->style & MD_STRIKE);
    run = find_run(block_at(L"delete"), L"https://example.org");
    assert(run && (run->style & MD_LINK));
    block = block_at(L"| A");
    assert(block->kind == MARKDOWN_TABLE && block->level == 2 && block == block_at(L"| z"));
    load(source, MD_COMMONMARK);
    assert(block_at(L"| A")->kind == MARKDOWN_PARAGRAPH);
}

static void test_pandoc(void)
{
    const MarkdownBlock *block;
    const MarkdownRun *run;
    load(L"---\ntitle: Example\n...\n\n"
         L"Reference[^one] and $x_1 + *y*$. Also `[^one]`.\n\n"
         L"Term *em*\n: **Meaning**\n    continuation\n: other\n\n"
         L"[^one]: An *annotation*\n    and more.\n\n"
         L"`literal colon\n: no definition`\n\n"
         L"Literal `code\n[^protected]: no footnote`.\n\n"
         L"$$\n\\alpha\n\n+ 1\n$$\n\n"
         L"~~~\n[^none]: literal\n$$\n~~~\n", MD_PANDOC);
    assert(block_at(L"title:")->kind == MARKDOWN_METADATA);
    assert(md.nodes[md.root].first_child == md.blocks[0].node);
    assert(md.title_start == where(L"Example") && md.title_end == md.title_start + 7);
    block = block_at(L"Reference");
    run = find_run(block, L"[1]");
    assert(run && run->kind == RUN_NOTE && run->start == where(L"[^one]"));
    run = find_run(block, L"$x_1 + *y*$");
    assert(run && (run->style & MD_MATH) && run->source);
    assert(find_run(block, L"[^one]")->style & MD_MONO);
    block = block_at(L"Term");
    assert(block->kind == MARKDOWN_DEFINITION && block == block_at(L"continuation"));
    assert(find_run(block, L"Meaning")->style & MD_BOLD);
    block = block_at(L"annotation");
    assert(block->kind == MARKDOWN_FOOTNOTE);
    assert(find_run(block, L"annotation")->style & MD_ITALIC);
    assert(block_at(L"\\alpha")->kind == MARKDOWN_MATH);
    assert(block_at(L"no definition")->kind == MARKDOWN_PARAGRAPH);
    assert(block_at(L"no footnote")->kind == MARKDOWN_PARAGRAPH);
    assert(block_at(L"[^none]: literal")->kind == MARKDOWN_CODE);
}

static int width(void *context, const MarkdownBlock *block, const MarkdownRun *run, const WCHAR *text, int count)
{
    (void)context;
    (void)block;
    (void)run;
    (void)text;
    (void)count;
    return 10;
}

static int height(void *context, const MarkdownBlock *block)
{
    (void)context;
    return block->kind == MARKDOWN_HEADING ? 28 : 14;
}

static void test_layout(void)
{
    RenderMetrics metrics = {NULL, 90, 10, 5, width, height, NULL};
    const MarkdownBlock *block;
    MarkdownRow row;
    load(L"## A &amp; B wraps onto another row\n", MD_COMMONMARK);
    block = &md.blocks[0];
    row = markdown_layout_row(&md, block, (InlinePosition){block->first_run, 0}, &metrics);
    assert(row.height == 28 && row.more && row.start == 0 && row.end > row.start);
    assert(markdown_hit(&md, block, &row, &metrics, 26, 0) == where(L"&amp;"));
    assert(markdown_hit(&md, block, &row, &metrics, 34, 0) == where(L"&amp;") + 5);
    row = markdown_layout_row(&md, block, row.next, &metrics);
    assert(row.start > 0);
}

static BOOL picture_size(void *context, const Markdown *model, const MarkdownRun *run, int width_limit, SIZE *size)
{
    (void)context;
    (void)model;
    (void)run;
    *size = (SIZE){min(50, width_limit), 32};
    return TRUE;
}

static void test_image_layout(void)
{
    RenderMetrics metrics = {NULL, 100, 10, 5, width, height, picture_size};
    const MarkdownBlock *block;
    const MarkdownRun *image;
    MarkdownRow row;
    load(L"A ![alt](assets/a&amp;b.png) tail\n", MD_COMMONMARK);
    block = &md.blocks[0];
    image = find_run(block, L"[");
    assert(image && image->kind == RUN_IMAGE);
    assert(image->start == where(L"![alt]") && image->end == where(L" tail"));
    assert(image->image_after > block->first_run && image->destination_length == 14);
    assert(!memcmp(md.strings + image->destination, L"assets/a&b.png", 14 * sizeof(WCHAR)));
    row = markdown_layout_row(&md, block, (InlinePosition){block->first_run, 0}, &metrics);
    assert(row.height == 37 && row.more);
    assert(markdown_hit(&md, block, &row, &metrics, 26, 0) == image->start);
    assert(markdown_hit(&md, block, &row, &metrics, 73, 0) == image->end);
    metrics.image_size = NULL;
    row = markdown_layout_row(&md, block, (InlinePosition){block->first_run, 0}, &metrics);
    assert(row.height == 14 && find_run(block, L"alt"));
}

typedef struct {
    int second_line_x, second_line_y, right_x, last_end;
} TableProbe;

static void table_piece(const PositionedText *piece, void *context)
{
    TableProbe *probe = context;
    if (piece->start == where(L"beta")) {
        probe->second_line_x = piece->x;
        probe->second_line_y = piece->y;
    }
    if (piece->start == where(L"99"))
        probe->right_x = piece->x;
    probe->last_end = max(probe->last_end, piece->end);
}

static void test_table_layout(void)
{
    RenderMetrics metrics = {NULL, 160, 10, 5, width, height, NULL};
    const MarkdownBlock *block;
    MarkdownRow header, body;
    TableProbe probe = {0};
    load(L"| Left | Right |\n| --- | ---: |\n| alpha beta gamma | 99 |\n", MD_GFM);
    block = &md.blocks[0];
    assert(block->kind == MARKDOWN_TABLE);
    header = markdown_layout_row(&md, block, (InlinePosition){block->first_run, 0}, &metrics);
    assert(header.more);
    body = markdown_layout_row(&md, block, header.next, &metrics);
    assert(!body.more && body.height >= 3 * 14);
    markdown_visit_row(&md, block, &body, &metrics, table_piece, &probe);
    assert(probe.second_line_y > 14 && probe.last_end == where(L"99") + 2);
    assert(probe.right_x + 20 == metrics.pad + body.width - metrics.pad);
    assert(markdown_hit(&md, block, &body, &metrics, probe.second_line_x + 1,
                        probe.second_line_y + 1) == where(L"beta"));
}

int main(void)
{
    test_commonmark();
    test_gfm();
    test_pandoc();
    test_layout();
    test_image_layout();
    test_table_layout();
    load(L"", MD_COMMONMARK);
    assert(md.block_count == 0);
    markdown_dispose(&md);
    doc_dispose(&doc);
    puts("Markdown source ranges, dialects and layout passed.");
    return 0;
}
