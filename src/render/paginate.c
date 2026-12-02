#include "paginate.h"

BOOL paginate_markdown(const Markdown *md, const PageTarget *target)
{
    int page = 1, y = 0, i;
    if (!target->begin(target->context, page))
        return FALSE;
    for (i = 0; i < md->block_count; i++) {
        const MarkdownBlock *block = &md->blocks[i];
        InlinePosition first = {block->first_run, 0};
        MarkdownRow row;
        do {
            row = markdown_layout_row(md, block, first, target->metrics);
            if (y && y + row.height > target->height) {
                if (!target->end(target->context, page))
                    return FALSE;
                if (page == target->last_page)
                    return TRUE;
                if (!target->begin(target->context, ++page))
                    return FALSE;
                y = 0;
            }
            if (!target->row(target->context, block, &row, y))
                return FALSE;
            y += row.height;
            first = row.next;
        } while (row.more);
        y += target->gap;
    }
    return target->end(target->context, page);
}
