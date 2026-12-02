# Rhapsody design proposal

Rhapsody is an original native Win32 Markdown editor written in C99. Its main window uses a traditional menu, compact icon toolbar, sunken editor border, collapsible tree pane, and segmented status bar. It uses system colors and metrics, original small bitmap icons, and standard dialogs and common controls where appropriate. The document surface is a single custom Unicode GDI control. Source mode ships first. In the rendered view the block containing the caret opens as Markdown in place and the surrounding blocks stay rendered.

## Architecture

- One UI thread owns the document, windows, and caches. The message pump blocks while idle. Parsing and redraw run on demand, with duplicate requests coalesced into a posted message. The system caret supplies blinking. The application uses no idle polling, worker threads, or periodic timers.
- The document owns a UTF-16 gap buffer, a line-start index, newline metadata, a selection, and a bounded undo log. LF is the internal line separator. A side table records CRLF, LF, and lone CR per newline so mixed files round-trip. Inserted newlines use the dominant style, breaking ties by first occurrence, with CRLF for a new document. Undo restores newline kinds with the text. File I/O uses W APIs and a strict UTF-8 codec so malformed input can be rejected with a byte offset consistently across Windows versions. Save preserves the BOM choice and writes a temporary file in the same directory before committing. A failed save leaves the original document and modified state intact.
- Each document selects CommonMark, GFM, or the Pandoc subset. The proposed default is CommonMark. Save the selection per absolute path in user settings. Untitled documents keep their selection in memory until first save. The Markdown file needs no application-specific metadata.
- The semantic block tree feeds one layout engine. Its targets provide text metrics, clipping, text runs, fills, rules, and image drawing. The screen and printer use GDI. The PDF target supplies base-14 metrics and draws the same layout primitives in PDF coordinates. Each output wraps and paginates using its own available width and metrics. HTML serializes the semantic tree directly.
- A compact index stores source ranges and measured or estimated block heights. Prefix-height lookup finds the first visible block. Detail layout is computed for visible blocks and a small overscan window, then retained in a bounded cache. Large blocks use bounded layout fragments, such as table rows or code lines. Changes in width, font, DPI, or block content invalidate the affected entries. A source-offset scroll anchor limits jumps as height estimates are replaced or a block opens for editing.

## Editor behavior

**Caret and selection.** Store the anchor and caret as logical UTF-16 offsets in the gap buffer. Movement and deletion respect surrogate pairs, and a base character and its combining marks move together where supported. Use a Win32 caret, track preferred x for vertical movement, and preserve selection direction across wrapping, mode changes, and edits. Selection can cross rendered blocks and copies the exact Markdown source. Any block containing the caret uses raw layout. Keyboard input uses Unicode window messages and the default IME path for committed text. Position the IME composition window near the caret and make committed input one transaction. Complex shaping, bidirectional layout, and custom IME composition UI are outside v1.

**Undo and redo.** Record a replace operation as its start offset, removed and inserted text, newline metadata, and before/after selection. Coalesce adjacent typing or deletion while caret and command context agree. Paste, formatting shortcuts, IME commits, and Replace All get transaction boundaries. Editing after undo clears redo. A save-point revision marks the clean state and stays reliable when old history is evicted. Start with a 1 MiB ordinary history budget. A single larger transaction may occupy the history by itself so large paste and Replace All can still be undone. Document storage, parsing scratch, and caches stay proportional to the current document and viewport, with no retained document snapshots.

**Hit-testing.** Convert y through the height index to a block and visual row. Use GDI-measured advances to pick the nearest caret boundary in the row, accounting for wraps, tab stops, and surrogate pairs. A rendered run carries source mapping. Clicking it resolves to a source offset before the block changes height. Escapes and entities map to their source intervals, and synthetic glyphs like list bullets and image placeholders map to a nearby source boundary. Drag selection uses these same offsets. Restore the source scroll anchor when relayout opens a different block.

**Parser source ranges.** Use md4c 0.5.2 in UTF-16 mode against a contiguous snapshot whose offsets match the gap buffer. Its public callbacks lack general block ranges. Keep a small, separately documented vendor patch that reports source intervals from md4c's own line and block records and reports the originating source spans for normalized inline output. Capture starts before consumed prefixes and ends after closing fences or table delimiter rows. Preserve parser nesting and record physical-line ranges as well as displayed spans. The adapter fills uncovered ranges, including blank lines, reference definitions, and trailing whitespace, with source-backed rows. Paragraphs, headings, and code blocks can open individually. In tight lists use the owning item for text emitted without a paragraph callback. Tables open as a single editable unit. Source intervals stay half-open, ordered, and recoverable for an empty document and EOF. Establish the exact map with fixtures for nested lists, setext headings, lazy quote continuation, fences, tables, entities, and references.

Reparse the whole snapshot after an edit burst because reference definitions and container changes can affect distant blocks. Replace the parse result and map together for a single revision. While a revision is pending, use raw layout for changed ranges and reuse layout only where its source identity and semantics still match after parsing. Source mode can edit and save without waiting on a Markdown parse. Measure full-parse latency on the legacy VM before committing to the Phase 3 implementation. Keep the in-pane design and visible-fragment layout as the baseline.

## Dialects and commands

| Dialect | Proposed behavior |
| --- | --- |
| CommonMark | md4c's CommonMark mode |
| GFM | md4c's GitHub dialect flags for tables, task lists, strikethrough, and permissive autolinks |
| Pandoc subset | CommonMark plus a source-mapped adapter for the four extensions below |

The Pandoc adapter recognizes a leading YAML front matter block delimited by standalone `---` lines or closed by `...`. It preserves the entire block and recognizes simple top-level scalar fields such as `title`. Footnotes support named `[^id]` references, matching definitions, and indented continuation lines. Definition lists support a single-line term followed by one or more `: ` entries with indented continuation lines. Math supports unescaped single-line `$...$` and standalone `$$` delimiters for display blocks. The adapter retains original ranges for all four extensions, passes Markdown bodies to md4c, and leaves unresolved or ambiguous syntax as source. It protects fenced code, indented code, and inline code from extension recognition using parser ranges. Math delimiters and body survive export as literal text. HTML escapes them as needed to preserve the visible source.

| Shortcut | Command |
| --- | --- |
| Ctrl+1 through Ctrl+6 | Set heading level |
| Ctrl+Shift+U / Ctrl+Shift+O | Toggle bulleted / numbered list |
| Ctrl+Shift+Q / Ctrl+Shift+C | Toggle quote / fenced code block |
| Ctrl+B / Ctrl+I / Ctrl+E / Ctrl+K | Bold / italic / inline code / link |
| Ctrl+N / Ctrl+O / Ctrl+S / Ctrl+Shift+S | New / Open / Save / Save As |
| Ctrl+Z / Ctrl+Y | Undo / Redo |
| Ctrl+F / Ctrl+H / F3 / Shift+F3 | Find / Replace / Find next / Find previous |
| Ctrl+P | Print |
| F6 | Move focus between the tree and editor |

Formatting commands edit source in one transaction and operate in either view. Source and rendered are alternate views. Typewriter and Focus are independent toggles that can be used in either view. Typewriter centers the caret's visual row when the caret moves. Focus dims non-active paragraphs while keeping the selection legible.

## Images, file pane, and output

- Decode local PNG, JPEG, GIF (first frame), and BMP from memory, using Unicode paths and bounded decoded sizes and cache use. Paint inline with GDI and show alt text when an image is unavailable. Paste CF_DIB as a lossless PNG using a generated collision-safe name in the document's sibling `assets` directory. Prompt for a save location first for an untitled document. Write the asset before committing the Markdown edit, and keep it available for redo and references elsewhere. Prefer relative Markdown paths.
- Use the native tree view, populated on expansion. Open and Save dialogs preserve the file pane's current working directory. Watch the selected root with overlapped `ReadDirectoryChangesW` and a completion event integrated into the UI message wait. On unsupported volumes use `FindFirstChangeNotificationW` and re-enumerate populated branches after an event. On overflow refresh populated branches as well. Cancel outstanding requests on the issuing thread and retain buffer and event through completion when switching roots or closing. Collapse suspends the watch and reopening refreshes the populated branches.
- Export HTML with embedded CSS and local image data URIs by default, with an option to copy images beside the output and use relative URLs. Escape document text and attributes and restrict active URL schemes. Ship one built-in PDF writer with page objects, content streams, a cross-reference table, base-14 fonts with WinAnsi encoding, and miniz-compressed content and lossless image streams. Report when text cannot be encoded and allow the user to cancel or export with visible replacement characters. Later PDF work covers TrueType embedding and subsetting for Unicode. GDI printing uses the shared paginator and the printer driver's own font metrics.

## Libraries and licenses

| Dependency | Use | License |
| --- | --- | --- |
| [md4c 0.5.2](https://raw.githubusercontent.com/mity/md4c/release-0.5.2/src/md4c.h) | Core Markdown parser with local source-location instrumentation | MIT |
| [stb_image and stb_image_write](https://github.com/nothings/stb) | Image decoding and PNG clipboard assets, pinned to an upstream commit when vendored | MIT option |
| [miniz 3.0.2](https://github.com/richgel999/miniz/blob/3.0.2/LICENSE) | PDF DEFLATE compression | MIT |

Vendor only the files needed, record revisions and local patches, and preserve the license texts in source and in the executable's About/Notices resource. Rhapsody's own distribution license is a separate decision.

## Proposed source layout

```text
Rhapsody/
  DESIGN.md
  README.md                    build and usage instructions
  Makefile
  src/
    app/                       window, commands, dialogs, settings
    document/                  gap buffer, undo, UTF-8 and file I/O
    editor/                    custom control, selection, input and layout cache
    markdown/                  md4c adapter, semantic blocks, Pandoc subset
    render/                    layout, pagination, GDI drawing
    image/                     clipboard and local assets
    browser/                   file tree and change notifications
    output/                    HTML, PDF and printing
  res/                         icons, menus, strings, manifest and notices
  third_party/                 pinned C libraries, licenses and md4c patch
  tools/                       import auditor and host-side PE inventory tooling
  tests/                       round-trip, parser mapping and VM acceptance fixtures
  build/                       generated executable, import report and build metadata
```

## Build and Windows 2000 import gate

Build on a development host. Start with [MinGW-w64 GCC 8.1.0, i686, Win32 threads, DWARF, runtime v6](https://sourceforge.net/projects/mingw-w64/files/Toolchains%20targetting%20Win32/Personal%20Builds/mingw-builds/8.1.0/threads-win32/dwarf/i686-8.1.0-release-win32-dwarf-rt_v6-rev0.7z/download) as the candidate and pin the archive hash once verified. Use that toolchain's GCC, windres, objdump, and GNU Make, plus PowerShell for host-side audit. The planned build commands, available starting in Phase 1, are:

```powershell
$env:Path = 'C:\toolchains\mingw32\bin;' + $env:Path
gcc -dumpmachine
gcc -v
mingw32-make clean
mingw32-make
mingw32-make audit
```

Build the release executable as PE32 x86 GUI with `-std=c99 -Os -march=i686 -mno-sse -mno-sse2 -static -static-libgcc -municode -mwindows`, `UNICODE` and `_UNICODE`, and `_WIN32_WINNT=0x0500` and `WINVER=0x0500`. Set the PE OS and subsystem versions to 5.0. Statically link application, vendor, and compiler support code. Import only approved system DLLs, including the system `msvcrt.dll`. Confirm the compiler target and thread model in `gcc -v` and verify the actual runtime choice in the import report. The built application is `build/Rhapsody.exe`.

The default build runs `objdump -p` on the final executable and fails closed on unknown DLLs, imports by name or ordinal absent from the baseline, unapproved delay imports, or unexpected PE architecture and subsystem metadata. Build the baseline by extracting export inventories from the actual Windows 2000 SP4 VM system DLLs and record file versions and hashes. Keep inventories and provenance with the build tooling. Compare each import against the DLL that supplies it and resolve any forwarder against the baseline. An import added by the CRT startup code has the same gate as an application import. No static import exceptions are planned. If the toolchain candidate introduces incompatible imports, resolve them through compatible CRT/startup components or select a compatible i686 MSVCRT Win32 toolchain before shipping.

Embed a resource-1 comctl32 v6 activation manifest for XP and later, and use a control and message subset verified against comctl32 v5 on Windows 2000. Request modern DPI awareness before creating any windows via dynamically resolved `SetProcessDpiAwarenessContext`, falling back to dynamically resolved `SetProcessDpiAwareness` on 8.1 and `SetProcessDPIAware` on Vista and later. If none succeeds, use legacy system DPI behavior. Resolve newer DPI metric helpers dynamically, using GDI system DPI and scaled legacy metrics when unavailable. Review dynamically resolved APIs and exercise their fallback paths on the VM. Windows 9x is a separate future ANSI/MSLU target. [Microsoft DPI awareness documentation](https://learn.microsoft.com/en-us/windows/win32/hidpi/setting-the-default-dpi-awareness-for-a-process)

## Milestones and acceptance

| Phase | Deliverable and VM smoke test |
| --- | --- |
| 1 | Win32 window, menus, toolbar, status bar, v6 manifest, and import audit. Start and close on Windows 2000 SP4, check v5 controls, and verify keyboard navigation. |
| 2 | Source editor, basic IME input, open/save/save as, undo/redo, find/replace, status word count, and recent files. Verify Unicode, BOM, mixed line endings, and failed-save recovery. |
| 3 | Semantic block model, md4c, three dialects, source mapping, and in-pane rendered blocks. Verify caret placement and cross-block selection through marker changes and edits. Measure parse and relayout on the VM. |
| 4 | Formatting shortcuts and Typewriter and Focus toggles. Verify toggles combine with both views and formatting undoes as one edit. |
| 5 | Inline images and CF_DIB clipboard paste. Reopen a saved document and confirm relative PNG paths and undo/redo. |
| 6 | Collapsible lazy file tree and directory change notifications. Check create, rename, and delete, plus the notification fallback. |
| 7 | HTML export first, then built-in PDF export. Open output and verify styling, pagination, images, and WinAnsi behavior. |
| 8 | Printing through the common paginator. Verify print dialog, page ranges, pagination, and the result on a VM printer. |

Each phase passes a clean host build and the import gate, then runs in Windows 2000 SP4 or XP. Use the available Windows 2000 SP4 VM as the primary acceptance machine and XP+ to check visual styles and newer DPI paths when available. Report the actual idle working set for each phase, using the `WorkingSetSize` process counter or Task Manager's corresponding memory column after the window has settled. Use a fixed empty-document case and a representative Markdown fixture as soon as opening documents is available. Record VM OS, memory and CPU configuration, binary revision, and measurement method. Measure startup from process launch to the first usable window and report cold and warm runs. The targets are under 20 MB idle working set and under 2 seconds to a usable window on the target hardware. State the limits of any VM-based hardware comparison. Check thread count and idle CPU behavior as part of the phase report.

The toolchain, import baseline, and performance budgets remain to be verified against a real build. Implementation begins after approval of this proposal.
