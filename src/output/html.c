#include "output.h"
#include "../document/file.h"
#include <stdlib.h>

typedef struct CopiedImage {
    struct CopiedImage *next;
    WCHAR path[MAX_PATH];
} CopiedImage;

typedef struct {
    Output out;
    const Markdown *md;
    const WCHAR *target;
    WCHAR directory[MAX_PATH];
    CopiedImage *copied;
    BOOL embedded;
} Html;

static const char css[] =
    "body{font:16px/1.55 sans-serif;color:#202020;background:#fff;max-width:50em;margin:2em auto;padding:0 1em}"
    "h1,h2,h3,h4,h5,h6{line-height:1.2}a{color:#174878}img{max-width:100%;height:auto;vertical-align:middle}"
    "code,pre{font-family:monospace;background:#f2f2f2}pre{padding:.75em;overflow:auto}"
    "blockquote{border-left:3px solid #aaa;margin:1em 0;padding:0 1em}"
    "table{border-collapse:collapse}th,td{border:1px solid #aaa;padding:.25em .6em}th{background:#f2f2f2}"
    "li p{margin:.2em 0}dt{font-weight:bold}.math{white-space:pre-wrap}.footnote{font-size:.9em}";

static void escape(Output *out, const WCHAR *text, int count)
{
    int i = 0;
    while (i < count && !out->error) {
        DWORD ch = output_character(text, count, &i);
        switch (ch) {
        case '&': output_text(out, "&amp;"); break;
        case '<': output_text(out, "&lt;"); break;
        case '>': output_text(out, "&gt;"); break;
        case '"': output_text(out, "&quot;"); break;
        case '\'': output_text(out, "&#39;"); break;
        default: output_scalar(out, ch); break;
        }
    }
}

static BOOL safe_link(const WCHAR *url, int count)
{
    int i, colon = -1;
    if (!count || (count > 1 && url[0] == L'/' && url[1] == L'/'))
        return FALSE;
    for (i = 0; i < count; i++) {
        WCHAR ch = url[i];
        if (ch <= 32 || ch == L'\\' || ch == 127)
            return FALSE;
        if (ch == L':' && colon < 0)
            colon = i;
    }
    if (colon < 0)
        return TRUE;
    for (i = 0; i < colon; i++)
        if (url[i] == L'/' || url[i] == L'#' || url[i] == L'?')
            return TRUE;
    return (colon == 4 && CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE, url, colon, L"http", 4) == CSTR_EQUAL) ||
           (colon == 5 && CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE, url, colon, L"https", 5) == CSTR_EQUAL) ||
           (colon == 6 && CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE, url, colon, L"mailto", 6) == CSTR_EQUAL);
}

static void base64(Output *out, const BYTE *bytes, int size)
{
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    while (size > 0 && !out->error) {
        DWORD value = (DWORD)bytes[0] << 16;
        char encoded[4];
        if (size > 1) value |= (DWORD)bytes[1] << 8;
        if (size > 2) value |= bytes[2];
        encoded[0] = alphabet[value >> 18];
        encoded[1] = alphabet[(value >> 12) & 63];
        encoded[2] = size > 1 ? alphabet[(value >> 6) & 63] : '=';
        encoded[3] = size > 2 ? alphabet[value & 63] : '=';
        output_write(out, encoded, sizeof(encoded));
        if (size <= 3)
            break;
        size -= 3;
        bytes += 3;
    }
}

static void alt(Html *html, int first, int end)
{
    int i;
    for (i = first + 1; i < end - 1; i++) {
        const MarkdownRun *run = &html->md->runs[i];
        if (run->kind == RUN_BREAK)
            output_text(&html->out, " ");
        else if (run->length)
            escape(&html->out, markdown_text(html->md, run), run->length);
    }
}

static void picture(Html *html, int index)
{
    const MarkdownRun *run = &html->md->runs[index];
    Image image = {0};
    Output *out = &html->out;
    if (!output_image(html->md, run, html->directory, &image)) {
        output_text(out, "<span class=\"missing-image\">");
        alt(html, index, run->image_after);
        output_text(out, "</span>");
        return;
    }
    output_text(out, "<img alt=\"");
    alt(html, index, run->image_after);
    output_text(out, "\" src=\"");
    if (html->embedded) {
        int length = 0;
        BYTE *png = image_png_bytes(&image, &length);
        if (png) {
            output_text(out, "data:image/png;base64,");
            base64(out, png, length);
            free(png);
        } else {
            output_error(out, ERROR_NOT_ENOUGH_MEMORY);
        }
    } else if (!out->error) {
        CopiedImage *copy = malloc(sizeof(*copy));
        WCHAR name[IMAGE_ASSET_NAME];
        DWORD error;
        if (!copy) {
            output_error(out, ERROR_NOT_ENOUGH_MEMORY);
        } else if (!image_save_named_asset(html->target, &image, L"export", copy->path, name, &error)) {
            output_error(out, error);
            free(copy);
        } else {
            copy->next = html->copied;
            html->copied = copy;
            output_text(out, "assets/");
            escape(out, name, lstrlenW(name));
        }
    }
    output_text(out, "\">");
    image_dispose(&image);
}

static int note_number(const Markdown *md, const MarkdownRun *run)
{
    const WCHAR *text;
    int i, number = 0;
    if (run->kind != RUN_NOTE || run->length < 3)
        return 0;
    text = markdown_text(md, run);
    if (*text != L'[')
        return 0;
    for (i = 1; i < run->length && text[i] >= L'0' && text[i] <= L'9'; i++)
        number = number * 10 + text[i] - L'0';
    return i < run->length && text[i] == L']' ? number : 0;
}

static void styled(Html *html, const MarkdownRun *run, BOOL preformatted)
{
    Output *out = &html->out;
    const WCHAR *text = markdown_text(html->md, run);
    const WCHAR *url = run->destination >= 0 ? html->md->strings + run->destination : NULL;
    unsigned style = preformatted ? 0 : run->style;
    BOOL link = (style & MD_LINK) && url && safe_link(url, run->destination_length);
    int note = run->kind == RUN_NOTE && (style & MD_LINK) ? note_number(html->md, run) : 0;
    if (note)
        output_printf(out, "<sup><a href=\"#fn-%d\">", note);
    else if (link) {
        output_text(out, "<a href=\"");
        escape(out, url, run->destination_length);
        output_text(out, "\">");
    }
    if (style & MD_BOLD) output_text(out, "<strong>");
    if (style & MD_ITALIC) output_text(out, "<em>");
    if (style & MD_STRIKE) output_text(out, "<del>");
    if (style & MD_MONO) output_text(out, style & MD_MATH ? "<code class=\"math\">" : "<code>");
    escape(out, text, run->length);
    if (style & MD_MONO) output_text(out, "</code>");
    if (style & MD_STRIKE) output_text(out, "</del>");
    if (style & MD_ITALIC) output_text(out, "</em>");
    if (style & MD_BOLD) output_text(out, "</strong>");
    if (note) output_text(out, "</a></sup>");
    else if (link) output_text(out, "</a>");
}

static BOOL definition_marker(const Markdown *md, const MarkdownRun *run)
{
    return run->kind == RUN_TEXT && !run->source && run->length == 2 &&
           run->end - run->start == 2 && md->source[run->start] == L':' &&
           *markdown_text(md, run) == 0x2013;
}

static void runs(Html *html, int first, int count, MarkdownKind kind)
{
    Output *out = &html->out;
    int end = first + count, i;
    BOOL pre = kind == MARKDOWN_CODE || kind == MARKDOWN_HTML ||
               kind == MARKDOWN_METADATA || kind == MARKDOWN_MATH;
    BOOL definition = FALSE;
    if (kind == MARKDOWN_DEFINITION)
        output_text(out, "<dt>");
    for (i = first; i < end && !out->error; i++) {
        const MarkdownRun *run = &html->md->runs[i];
        if (run->kind == RUN_IMAGE && run->image_after > i && run->image_after <= end) {
            picture(html, i);
            i = run->image_after - 1;
        } else if (kind == MARKDOWN_DEFINITION && definition_marker(html->md, run)) {
            output_text(out, definition ? "</dd><dd>" : "</dt><dd>");
            definition = TRUE;
        } else if (run->kind == RUN_BREAK) {
            if (kind != MARKDOWN_DEFINITION || i + 1 == end || !definition_marker(html->md, &html->md->runs[i + 1]))
                output_text(out, pre ? "\n" : "<br>\n");
        } else if (run->length) {
            styled(html, run, pre);
        }
    }
    if (kind == MARKDOWN_DEFINITION)
        output_text(out, definition ? "</dd>" : "</dt>");
}

static void leaf(Html *html, const MarkdownBlock *block, BOOL opening)
{
    Output *out = &html->out;
    switch (block->kind) {
    case MARKDOWN_HEADING: output_printf(out, opening ? "<h%u>" : "</h%u>\n", (unsigned)block->level); break;
    case MARKDOWN_CODE: output_text(out, opening ? "<pre><code>" : "</code></pre>\n"); break;
    case MARKDOWN_HTML: output_text(out, opening ? "<pre class=\"raw-html\">" : "</pre>\n"); break;
    case MARKDOWN_METADATA: output_text(out, opening ? "<pre class=\"metadata\">" : "</pre>\n"); break;
    case MARKDOWN_MATH: output_text(out, opening ? "<pre class=\"math\">" : "</pre>\n"); break;
    case MARKDOWN_TABLE: output_text(out, opening ? "<table>\n" : "</table>\n"); break;
    case MARKDOWN_DEFINITION: output_text(out, opening ? "<dl>" : "</dl>\n"); break;
    case MARKDOWN_FOOTNOTE:
        if (opening) {
            int note = block->run_count ? note_number(html->md, &html->md->runs[block->first_run]) : 0;
            if (note)
                output_printf(out, "<aside class=\"footnote\" id=\"fn-%d\">", note);
            else
                output_text(out, "<aside class=\"footnote\">");
        } else {
            output_text(out, "</aside>\n");
        }
        break;
    case MARKDOWN_RULE: if (opening) output_text(out, "<hr>\n"); break;
    default: output_text(out, opening ? "<p>" : "</p>\n"); break;
    }
    if (opening && block->kind != MARKDOWN_TABLE && block->run_count) {
        int first = block->first_run;
        const MarkdownRun *run = &html->md->runs[first];
        int prefix = block->list_depth && run->start == run->end && (run->style & MD_BOLD);
        runs(html, first + prefix, block->run_count - prefix, block->kind);
    }
}

static void node_tag(Html *html, const MarkdownNode *node, BOOL opening)
{
    Output *out = &html->out;
    switch (node->kind) {
    case MD_NODE_QUOTE: output_text(out, opening ? "<blockquote>\n" : "</blockquote>\n"); break;
    case MD_NODE_UNORDERED: output_text(out, opening ? "<ul>\n" : "</ul>\n"); break;
    case MD_NODE_ORDERED:
        if (opening)
            output_printf(out, "<ol start=\"%d\">\n", node->detail);
        else
            output_text(out, "</ol>\n");
        break;
    case MD_NODE_ITEM:
        output_text(out, opening ? "<li>" : "</li>\n");
        if (opening && node->detail)
            output_text(out, node->detail == ' ' ? "<input type=\"checkbox\" disabled> " :
                                                  "<input type=\"checkbox\" disabled checked> ");
        break;
    case MD_NODE_LEAF: leaf(html, &html->md->blocks[node->block], opening); break;
    case MD_NODE_TABLE_HEAD: output_text(out, opening ? "<thead>\n" : "</thead>\n"); break;
    case MD_NODE_TABLE_BODY: output_text(out, opening ? "<tbody>\n" : "</tbody>\n"); break;
    case MD_NODE_TABLE_ROW: output_text(out, opening ? "<tr>" : "</tr>\n"); break;
    case MD_NODE_TABLE_HEADER:
    case MD_NODE_TABLE_CELL: {
        const char *tag = node->kind == MD_NODE_TABLE_HEADER ? "th" : "td";
        if (opening) {
            const char *alignment = node->detail == CELL_RIGHT ? "right" : node->detail == CELL_CENTER ? "center" : "left";
            output_printf(out, "<%s style=\"text-align:%s\">", tag, alignment);
            runs(html, node->first_run, node->run_count, MARKDOWN_TABLE);
        } else {
            output_printf(out, "</%s>", tag);
        }
        break;
    }
    default: break;
    }
}

static void tree(Html *html)
{
    const Markdown *md = html->md;
    int node = md->root;
    while (node >= 0 && !html->out.error) {
        node_tag(html, &md->nodes[node], TRUE);
        if (md->nodes[node].first_child >= 0) {
            node = md->nodes[node].first_child;
            continue;
        }
        for (;;) {
            int next = md->nodes[node].next_sibling;
            node_tag(html, &md->nodes[node], FALSE);
            node = next >= 0 ? next : md->nodes[node].parent;
            if (next >= 0 || node < 0)
                break;
        }
    }
}

BOOL export_html(const Markdown *md, const WCHAR *source, const WCHAR *target, BOOL embedded, DWORD *error)
{
    Html html = {0};
    WCHAR temporary[MAX_PATH];
    const WCHAR *title = L"Rhapsody document";
    int length = lstrlenW(title);
    BOOL success;
    if (md->title_end > md->title_start) {
        title = md->source + md->title_start;
        length = md->title_end - md->title_start;
    } else if (*source) {
        const WCHAR *cursor;
        title = source;
        for (cursor = source; *cursor; cursor++)
            if (*cursor == L'\\' || *cursor == L'/')
                title = cursor + 1;
        length = lstrlenW(title);
    }
    html.out.file = file_begin_replace(target, temporary);
    if (html.out.file == INVALID_HANDLE_VALUE) {
        *error = GetLastError();
        return FALSE;
    }
    html.md = md;
    html.target = target;
    html.embedded = embedded;
    image_document_directory(source, html.directory);
    output_text(&html.out, "<!doctype html>\n<html><head>"
                           "<meta http-equiv=\"Content-Type\" content=\"text/html; charset=utf-8\"><title>");
    escape(&html.out, title, length);
    output_text(&html.out, "</title>\n<style>");
    output_text(&html.out, css);
    output_text(&html.out, "</style></head><body>\n");
    tree(&html);
    output_text(&html.out, "</body></html>\n");
    success = output_flush(&html.out);
    *error = html.out.error;
    success = file_finish_replace(html.out.file, temporary, target, success, error);
    while (html.copied) {
        CopiedImage *item = html.copied;
        html.copied = item->next;
        if (!success)
            DeleteFileW(item->path);
        free(item);
    }
    return success;
}
