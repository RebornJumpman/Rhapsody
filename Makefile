CC := gcc
WINDRES := windres
OBJDUMP := objdump
POWERSHELL := powershell.exe -NoProfile -ExecutionPolicy Bypass -File

CPPFLAGS := -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0500 -DWINVER=0x0500 -D_WIN32_IE=0x0500 -DMD4C_USE_UTF16
CFLAGS := -std=c99 -Os -march=i686 -mno-sse -mno-sse2 -Wall -Wextra -Werror
LDFLAGS := -static -static-libgcc -municode -mwindows -Wl,--major-os-version,5,--minor-os-version,0,--major-subsystem-version,5,--minor-subsystem-version,0
LDLIBS := -lcomctl32 -lcomdlg32 -limm32 -ladvapi32 -lgdi32
MARKDOWN_OBJECTS := build/markdown.o build/pandoc.o build/md4c.o build/entity.o
IMAGE_OBJECTS := build/codec.o build/dib.o build/asset.o build/image-cache.o
BROWSER_OBJECTS := build/browser.o build/watch.o
MINIZ_FLAGS := -DMINIZ_NO_STDIO -DMINIZ_NO_ARCHIVE_APIS -DMINIZ_NO_ZLIB_APIS -DMINIZ_NO_TIME
MINIZ_HEADERS := $(wildcard third_party/miniz/*.h)
OUTPUT_OBJECTS := build/output.o build/html.o build/pdf.o build/paginate.o build/miniz.o build/miniz-tdef.o
OBJECTS := build/main.o build/about.o build/source.o build/search.o build/editor.o build/format.o build/document.o build/file.o $(MARKDOWN_OBJECTS) $(IMAGE_OBJECTS) $(BROWSER_OBJECTS) $(OUTPUT_OBJECTS) build/print.o build/layout.o build/gdi.o build/rhapsody-res.o

BASELINE ?= tools/win2000-sp4.json
VM_DLLS ?= win2000-sp4

.PHONY: all compile audit baseline test clean
all: audit

compile: build/Rhapsody.exe

build:
	@if not exist build mkdir build

build/main.o: src/app/main.c src/app/about.h src/app/source.h src/editor/editor.h src/document/document.h src/markdown/markdown.h src/browser/browser.h src/browser/watch.h res/resource.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/about.o: src/app/about.c src/app/about.h res/resource.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/source.o: src/app/source.c src/app/source.h src/app/search.h src/editor/editor.h src/editor/format.h src/document/document.h src/markdown/markdown.h src/image/image.h src/output/output.h src/output/print.h res/resource.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/search.o: src/app/search.c src/app/search.h src/document/document.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/editor.o: src/editor/editor.c src/editor/editor.h src/document/document.h src/markdown/markdown.h src/render/layout.h src/render/gdi.h src/image/image.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/format.o: src/editor/format.c src/editor/format.h src/document/document.h src/markdown/markdown.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/document.o: src/document/document.c src/document/document.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/file.o: src/document/file.c src/document/document.h src/document/file.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/markdown.o: src/markdown/markdown.c src/markdown/markdown.h src/markdown/pandoc.h src/document/document.h third_party/md4c/src/md4c.h third_party/md4c/src/entity.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/pandoc.o: src/markdown/pandoc.c src/markdown/pandoc.h src/markdown/markdown.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/md4c.o: third_party/md4c/src/md4c.c third_party/md4c/src/md4c.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wno-sign-compare -c $< -o $@

build/entity.o: third_party/md4c/src/entity.c third_party/md4c/src/entity.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/layout.o: src/render/layout.c src/render/layout.h src/markdown/markdown.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/gdi.o: src/render/gdi.c src/render/gdi.h src/render/layout.h src/markdown/markdown.h src/image/image.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/codec.o: src/image/codec.c src/image/image.h third_party/stb/stb_image.h third_party/stb/stb_image_write.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -fno-strict-aliasing -Wno-unused-function -Wno-unused-variable -c $< -o $@

build/dib.o: src/image/dib.c src/image/image.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/asset.o: src/image/asset.c src/image/image.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/image-cache.o: src/image/cache.c src/image/image.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/browser.o: src/browser/browser.c src/browser/browser.h src/browser/watch.h res/resource.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/watch.o: src/browser/watch.c src/browser/watch.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/output.o: src/output/output.c src/output/output.h src/document/file.h src/markdown/markdown.h src/image/image.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/html.o: src/output/html.c src/output/output.h src/document/file.h src/markdown/markdown.h src/image/image.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/pdf.o: src/output/pdf.c src/output/output.h src/document/file.h src/render/paginate.h src/render/layout.h $(MINIZ_HEADERS) | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(MINIZ_FLAGS) -c $< -o $@

build/paginate.o: src/render/paginate.c src/render/paginate.h src/render/layout.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/print.o: src/output/print.c src/output/print.h src/markdown/markdown.h src/render/gdi.h src/render/layout.h src/render/paginate.h src/image/image.h res/resource.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

build/miniz.o: third_party/miniz/miniz.c $(MINIZ_HEADERS) | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(MINIZ_FLAGS) -DNDEBUG -c $< -o $@

build/miniz-tdef.o: third_party/miniz/miniz_tdef.c $(MINIZ_HEADERS) | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(MINIZ_FLAGS) -DNDEBUG -c $< -o $@

build/rhapsody-res.o: res/rhapsody.rc res/resource.h res/version.h res/rhapsody.manifest res/refresh.bmp res/zoom.bmp res/rhapsody.ico res/rhapsody-small.ico res/rhapsody-about.ico LICENSE.txt third_party/md4c/LICENSE.md third_party/stb/LICENSE third_party/miniz/LICENSE | build
	$(WINDRES) $(CPPFLAGS) -O coff $< -o $@

build/Rhapsody.exe: $(OBJECTS)
	$(CC) $(LDFLAGS) $^ $(LDLIBS) -o $@

audit: build/Rhapsody.exe
	$(POWERSHELL) tools/audit-imports.ps1 -Executable "$<" -Objdump "$(OBJDUMP)" -Baseline "$(BASELINE)" -Report build/imports.txt

baseline: | build
	$(POWERSHELL) tools/new-baseline.ps1 -VmDlls "$(VM_DLLS)" -Output "$(BASELINE)"

build/source-tests.exe: tests/source.c build/document.o build/file.o build/search.o
	$(CC) $(CPPFLAGS) $(CFLAGS) -static -static-libgcc $^ -o $@

build/markdown-tests.exe: tests/markdown.c build/document.o build/layout.o $(MARKDOWN_OBJECTS)
	$(CC) $(CPPFLAGS) $(CFLAGS) -static -static-libgcc $^ -o $@

build/format-tests.exe: tests/format.c build/document.o build/format.o $(MARKDOWN_OBJECTS)
	$(CC) $(CPPFLAGS) $(CFLAGS) -static -static-libgcc $^ -o $@

build/image-tests.exe: tests/image.c $(IMAGE_OBJECTS)
	$(CC) $(CPPFLAGS) $(CFLAGS) -static -static-libgcc $^ -o $@

build/watch-tests.exe: tests/watch.c build/watch.o
	$(CC) $(CPPFLAGS) $(CFLAGS) -static -static-libgcc $^ -o $@

build/export-tests.exe: tests/export.c build/document.o build/file.o $(MARKDOWN_OBJECTS) $(IMAGE_OBJECTS) $(OUTPUT_OBJECTS) build/layout.o
	$(CC) $(CPPFLAGS) $(CFLAGS) -static -static-libgcc $^ -o $@

test: build/source-tests.exe build/markdown-tests.exe build/format-tests.exe build/image-tests.exe build/watch-tests.exe build/export-tests.exe
	@build\source-tests.exe
	@build\markdown-tests.exe
	@build\format-tests.exe
	@build\image-tests.exe
	@build\watch-tests.exe
	@build\export-tests.exe

clean:
	@if exist build\main.o del /q build\main.o
	@if exist build\about.o del /q build\about.o
	@if exist build\source.o del /q build\source.o
	@if exist build\search.o del /q build\search.o
	@if exist build\editor.o del /q build\editor.o
	@if exist build\format.o del /q build\format.o
	@if exist build\document.o del /q build\document.o
	@if exist build\file.o del /q build\file.o
	@if exist build\markdown.o del /q build\markdown.o
	@if exist build\pandoc.o del /q build\pandoc.o
	@if exist build\md4c.o del /q build\md4c.o
	@if exist build\entity.o del /q build\entity.o
	@if exist build\codec.o del /q build\codec.o
	@if exist build\dib.o del /q build\dib.o
	@if exist build\asset.o del /q build\asset.o
	@if exist build\image-cache.o del /q build\image-cache.o
	@if exist build\browser.o del /q build\browser.o
	@if exist build\watch.o del /q build\watch.o
	@if exist build\output.o del /q build\output.o
	@if exist build\html.o del /q build\html.o
	@if exist build\pdf.o del /q build\pdf.o
	@if exist build\print.o del /q build\print.o
	@if exist build\paginate.o del /q build\paginate.o
	@if exist build\miniz.o del /q build\miniz.o
	@if exist build\miniz-tdef.o del /q build\miniz-tdef.o
	@if exist build\layout.o del /q build\layout.o
	@if exist build\gdi.o del /q build\gdi.o
	@if exist build\rhapsody-res.o del /q build\rhapsody-res.o
	@if exist build\Rhapsody.exe del /q build\Rhapsody.exe
	@if exist build\source-tests.exe del /q build\source-tests.exe
	@if exist build\markdown-tests.exe del /q build\markdown-tests.exe
	@if exist build\format-tests.exe del /q build\format-tests.exe
	@if exist build\image-tests.exe del /q build\image-tests.exe
	@if exist build\watch-tests.exe del /q build\watch-tests.exe
	@if exist build\export-tests.exe del /q build\export-tests.exe
	@if exist build\imports.txt del /q build\imports.txt
