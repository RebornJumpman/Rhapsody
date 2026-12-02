# md4c in Rhapsody

The four vendored source files and MIT license come from [md4c 0.5.2](https://github.com/mity/md4c/tree/release-0.5.2). The downloaded tag archive has SHA-256 `55D0111D48FB11883AAEE91465E642B8B640775A4D6993C2D0E7A8092758EF21`.

Build with `MD4C_USE_UTF16`. `source-ranges.patch` adds two optional callbacks to the private vendored ABI. `source_leaf` reports half-open ranges for leaf blocks, including tight-list paragraphs that have no normal paragraph callback. It retains the closing fence and setext underline in the source range and excludes consumed reference-definition lines. `source_position` exposes the originating interval for ordinary text, normalized text, inline marks, and table rows and cells. The patch also fixes a narrow literal passed to the UTF-16 mark matcher, copies complete UTF-16 code units for entity and NUL attributes, and initializes one variable for GCC 8.1.

The patch applies at the archive root with `git apply source-ranges.patch`. Rhapsody links the parser and entity lookup statically and embeds the MIT license under Help > Third-party notices.
