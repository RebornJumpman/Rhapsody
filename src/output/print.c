#include "print.h"
#include "../render/gdi.h"
#include "../render/paginate.h"
#include "../../res/resource.h"
#include <commdlg.h>
#include <stdlib.h>

typedef struct {
    HDC dc;
    HWND progress;
    const Markdown *md;
    GdiLayout layout;
    GdiPass pass;
    ImageCache images;
    RenderMetrics metrics;
    DOCINFOW info;
    int dpi_x, dpi_y, x, y, width, height, saved_dc;
    int first_page;
    BOOL canceled, started, emit_page;
    BOOL quit;
    int quit_code;
} PrintJob;

/* Only the UI thread runs print jobs. GDI's abort callback has no context argument. */
static PrintJob *active_job;

static INT_PTR CALLBACK progress_dialog(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    (void)window;
    (void)lparam;
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL)) {
        active_job->canceled = TRUE;
        return TRUE;
    }
    return FALSE;
}

static BOOL CALLBACK abort_print(HDC dc, int code)
{
    PrintJob *job = active_job;
    MSG message;
    (void)dc;
    (void)code;
    if (!job || !job->progress)
        return TRUE;
    while (!job->canceled && PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
        if (message.message == WM_QUIT) {
            job->canceled = job->quit = TRUE;
            job->quit_code = (int)message.wParam;
        } else if (!IsDialogMessageW(job->progress, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    return !job->canceled;
}

static BOOL printer_metrics(PrintJob *job)
{
    HDC dc = job->dc;
    int w = GetDeviceCaps(dc, HORZRES), h = GetDeviceCaps(dc, VERTRES);
    int physical_w = GetDeviceCaps(dc, PHYSICALWIDTH), physical_h = GetDeviceCaps(dc, PHYSICALHEIGHT);
    int offset_x = GetDeviceCaps(dc, PHYSICALOFFSETX), offset_y = GetDeviceCaps(dc, PHYSICALOFFSETY);
    int right, bottom;
    job->dpi_x = GetDeviceCaps(dc, LOGPIXELSX);
    job->dpi_y = GetDeviceCaps(dc, LOGPIXELSY);
    if (w <= 0 || h <= 0 || job->dpi_x <= 0 || job->dpi_y <= 0)
        return FALSE;
    /* Half-inch margins measured from the paper edge, limited by the driver's printable area. */
    job->x = max(0, job->dpi_x / 2 - offset_x);
    job->y = max(0, job->dpi_y / 2 - offset_y);
    right = physical_w > 0 ? min(w, physical_w - job->dpi_x / 2 - offset_x)
                           : w - job->dpi_x / 2;
    bottom = physical_h > 0 ? min(h, physical_h - job->dpi_y / 2 - offset_y)
                            : h - job->dpi_y / 2;
    job->width = MulDiv(right - job->x, job->dpi_y, job->dpi_x);
    job->height = bottom - job->y;
    return job->width >= job->dpi_y / 2 && job->height >= job->dpi_y / 2;
}

static BOOL begin_page(void *context, int page)
{
    PrintJob *job = context;
    HDC dc = job->dc;
    job->emit_page = page >= job->first_page;
    if (!abort_print(dc, 0))
        return FALSE;
    if (job->emit_page) {
        if (!job->started) {
            if (StartDocW(dc, &job->info) <= 0)
                return FALSE;
            job->started = TRUE;
        }
        if (StartPage(dc) <= 0)
            return FALSE;
    }
    job->saved_dc = SaveDC(dc);
    return job->saved_dc && SetMapMode(dc, MM_ANISOTROPIC) &&
           SetWindowExtEx(dc, job->dpi_y, job->dpi_y, NULL) &&
           SetViewportExtEx(dc, job->dpi_x, job->dpi_y, NULL) &&
           SetViewportOrgEx(dc, job->x, job->y, NULL) &&
           IntersectClipRect(dc, 0, 0, job->width, job->height) > NULLREGION;
}

static BOOL print_row(void *context, const MarkdownBlock *block, const MarkdownRow *row, int y)
{
    PrintJob *job = context;
    if (row->height > job->height || !abort_print(job->dc, 0))
        return FALSE;
    if (job->emit_page)
        gdi_draw_markdown(job->md, block, row, &job->metrics, y, 0, 0, FALSE);
    return !job->pass.failed;
}

static BOOL end_page(void *context, int page)
{
    PrintJob *job = context;
    (void)page;
    BOOL restored;
    (void)page;
    restored = RestoreDC(job->dc, job->saved_dc);
    job->saved_dc = 0;
    return restored && (!job->emit_page || EndPage(job->dc) > 0);
}

PrintResult print_markdown(HDC dc, HWND owner, const Markdown *md, const WCHAR *source,
                           const WCHAR *title, const WCHAR *output, int first, int last)
{
    PrintJob *job;
    PrintResult result = PRINT_FAILED;
    BOOL disabled_owner = FALSE;
    HWND previous_focus = GetFocus();
    if (active_job || !dc)
        return PRINT_FAILED;
    job = calloc(1, sizeof(*job));
    if (!job)
        return PRINT_FAILED;
    job->dc = dc;
    job->md = md;
    job->first_page = first;
    if (!printer_metrics(job))
        goto done;
    job->layout.dpi = job->dpi_y;
    job->images.white_background = TRUE;
    image_cache_directory(&job->images, source);
    job->metrics = gdi_metrics(&job->pass, &job->layout, dc, &job->images, job->width,
                               max(1, MulDiv(8, job->dpi_y, 96)), max(1, MulDiv(6, job->dpi_y, 96)));
    job->pass.printing = TRUE;
    job->pass.image_height_limit = max(1, job->height - MulDiv(20, job->dpi_y, 96));
    active_job = job;
    if (owner) {
        job->progress = CreateDialogParamW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDR_PRINT_PROGRESS),
                                           owner, progress_dialog, 0);
        if (!job->progress)
            goto done;
        disabled_owner = IsWindowEnabled(owner);
        if (disabled_owner)
            EnableWindow(owner, FALSE);
        ShowWindow(job->progress, SW_SHOW);
        UpdateWindow(job->progress);
    }
    job->info.cbSize = sizeof(job->info);
    job->info.lpszDocName = title;
    job->info.lpszOutput = output;
    if (SetAbortProc(dc, abort_print) > 0) {
        PageTarget target = {&job->metrics, job, job->height, max(1, MulDiv(5, job->dpi_y, 96)),
                             begin_page, print_row, end_page, last};
        if (paginate_markdown(md, &target) && abort_print(dc, 0)) {
            if (!job->started)
                result = PRINT_EMPTY_RANGE;
            else if (EndDoc(dc) > 0)
                result = PRINT_OK;
        }
        if (job->saved_dc)
            RestoreDC(dc, job->saved_dc);
        if (job->started && result != PRINT_OK)
            AbortDoc(dc);
    }
done:
    if (disabled_owner)
        EnableWindow(owner, TRUE);
    if (job->progress) {
        DestroyWindow(job->progress);
        SetActiveWindow(owner);
        if (IsWindow(previous_focus))
            SetFocus(previous_focus);
    }
    if (job->quit)
        PostQuitMessage(job->quit_code);
    active_job = NULL;
    gdi_drop_fonts(&job->layout, 0);
    image_cache_clear(&job->images);
    if (job->canceled)
        result = PRINT_OK;
    free(job);
    return result;
}

void print_document(HWND owner, const Document *document, MarkdownDialect dialect,
                    const WCHAR *source, const WCHAR *title)
{
    PRINTDLGW dialog = {0};
    Markdown md = {0};
    if (active_job)
        return;
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.Flags = PD_RETURNDC | PD_NOSELECTION | PD_USEDEVMODECOPIESANDCOLLATE;
    dialog.nCopies = 1;
    dialog.nMinPage = dialog.nFromPage = dialog.nToPage = 1;
    dialog.nMaxPage = 0xffff;
    if (PrintDlgW(&dialog)) {
        if (!markdown_parse(&md, document, dialect)) {
            MessageBoxW(owner, L"Could not prepare the document for printing.", L"Print", MB_OK | MB_ICONERROR);
        } else {
            int first = dialog.Flags & PD_PAGENUMS ? dialog.nFromPage : 1;
            int last = dialog.Flags & PD_PAGENUMS ? dialog.nToPage : 0;
            PrintResult result = print_markdown(dialog.hDC, owner, &md, source, title,
                                                dialog.Flags & PD_PRINTTOFILE ? L"FILE:" : NULL, first, last);
            if (result == PRINT_EMPTY_RANGE)
                MessageBoxW(owner, L"The selected page range is beyond the end of the document.",
                            L"Print", MB_OK | MB_ICONINFORMATION);
            else if (result == PRINT_FAILED)
                MessageBoxW(owner, L"The printer could not complete the job.", L"Print", MB_OK | MB_ICONERROR);
        }
    } else if (CommDlgExtendedError()) {
        MessageBoxW(owner, L"Windows could not open the Print dialog. Check that a printer is installed.",
                    L"Print", MB_OK | MB_ICONERROR);
    }
    markdown_dispose(&md);
    if (dialog.hDC)
        DeleteDC(dialog.hDC);
    if (dialog.hDevMode)
        GlobalFree(dialog.hDevMode);
    if (dialog.hDevNames)
        GlobalFree(dialog.hDevNames);
}
