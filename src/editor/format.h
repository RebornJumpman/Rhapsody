#ifndef RHAPSODY_FORMAT_H
#define RHAPSODY_FORMAT_H

#include "../markdown/markdown.h"

typedef enum {
    FORMAT_HEADING_1, FORMAT_HEADING_2, FORMAT_HEADING_3,
    FORMAT_HEADING_4, FORMAT_HEADING_5, FORMAT_HEADING_6,
    FORMAT_BULLETS, FORMAT_NUMBERS, FORMAT_QUOTE, FORMAT_FENCE,
    FORMAT_BOLD, FORMAT_ITALIC, FORMAT_CODE, FORMAT_LINK
} FormatCommand;

BOOL format_apply(Document *doc, FormatCommand command, MarkdownDialect dialect);

#endif
