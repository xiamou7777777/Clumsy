/* Documentation visual test: run the production windows and presentation
 * callbacks with synthetic data on an unshown Win32 desktop. Never opens a
 * capture driver, invokes UAC, switches desktops, or reads other windows. */
#define main clumsyReleaseMain
#include "../src/main.c"
#undef main

#include <commctrl.h>
#include <shellapi.h>
#include <stdint.h>
#include "../etc/process_picker_ids.h"

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "Screenshot test line %d: %s (Win32 error %lu)\n", \
                __LINE__, #condition, (unsigned long)GetLastError()); \
        exit(1); \
    } \
} while (0)

static const ProcessEntry fixtures[] = {
    { .pid = 6132, .created = {1, 5}, .name = L"explorer.exe", .displayName = L"File Explorer", .isApp = TRUE },
    { .pid = 4820, .created = {2, 5}, .name = L"SilverPalaceClient-Win64-Shipping.exe", .displayName = L"SilverPalace Client", .isApp = TRUE },
    { .pid = 2696, .created = {3, 5}, .name = L"Taskmgr.exe", .displayName = L"Task Manager", .isApp = TRUE },
    { .pid = 7980, .created = {4, 5}, .name = L"AudioService.exe", .displayName = L"AudioService.exe" },
    { .pid = 5736, .created = {5, 5}, .name = L"SilverPalaceLauncher.exe", .displayName = L"SilverPalaceLauncher.exe" },
};

static const char demoFilter[] = "!loopback and tcp and ((outbound and ip.SrcAddr == 192.0.2.10 and tcp.SrcPort == 51824 and ip.DstAddr == 203.0.113.55 and tcp.DstPort == 27015) or (inbound and ip.DstAddr == 192.0.2.10 and tcp.DstPort == 51824 and ip.SrcAddr == 203.0.113.55 and tcp.SrcPort == 27015))";
static const char *outputDir;
static BOOL engineRunning;
static INT_PTR pickerResult;

BOOL IsRunAsAdmin(void) { return FALSE; }
BOOL IsElevated(void) { return FALSE; }
BOOL tryElevate(HWND window, BOOL silent) {
    (void)window;
    (void)silent;
    CHECK(!"Documentation test must never request elevation");
    return TRUE;
}

BOOL processInventoryLoad(ProcessEntry **entries, size_t *count) {
    *entries = malloc(sizeof(fixtures));
    CHECK(*entries);
    memcpy(*entries, fixtures, sizeof(fixtures));
    *count = ARRAYSIZE(fixtures);
    return TRUE;
}

void processInventoryFree(ProcessEntry *entries, size_t count) {
    (void)count;
    free(entries);
}

BOOL processEntryMatches(const ProcessEntry *entry, const WCHAR *query) {
    WCHAR pid[16];
    swprintf(pid, ARRAYSIZE(pid), L"%lu", (unsigned long)entry->pid);
    return !*query || FindStringOrdinal(FIND_FROMSTART, entry->name, -1, query, -1, TRUE) >= 0 ||
        FindStringOrdinal(FIND_FROMSTART, entry->displayName, -1, query, -1, TRUE) >= 0 || wcsstr(pid, query);
}

HICON processEntryLoadIcon(const ProcessEntry *entry) {
    HICON icon = NULL;
    WCHAR path[MAX_PATH];
    UINT length = entry->pid == 6132 ? GetSystemWindowsDirectoryW(path, ARRAYSIZE(path)) :
        entry->pid == 2696 ? GetSystemDirectoryW(path, ARRAYSIZE(path)) : 0;
    if (length && length < ARRAYSIZE(path) - 20) {
        wcscat(path, entry->pid == 6132 ? L"\\explorer.exe" : L"\\Taskmgr.exe");
        ExtractIconExW(path, 0, NULL, &icon, 1);
    }
    return icon ? icon : CopyIcon(LoadIconW(NULL, MAKEINTRESOURCEW(32512)));
}

HANDLE processEntryOpen(const ProcessEntry *entry) {
    CHECK(entry->pid == 4820);
    return CreateEventW(NULL, TRUE, FALSE, NULL);
}

char *processFilterBuild(DWORD pid, unsigned *count) {
    CHECK(pid == 4820);
    *count = 1;
    return _strdup(demoFilter);
}

int divertStart(const char *filter, char buf[]) {
    (void)filter;
    (void)buf;
    CHECK(!"Documentation test must not start manual filtering");
    return 0;
}

int divertStartProcess(DWORD pid, HANDLE process, char buf[]) {
    (void)buf;
    CHECK(pid == 4820 && process);
    return engineRunning = TRUE;
}

char *divertGetProcessFilter(unsigned *count, BOOL *exited) {
    CHECK(engineRunning);
    *exited = FALSE;
    return processFilterBuild(4820, count);
}

BOOL divertIsRunning(void) { return engineRunning; }
void divertStop(void) { engineRunning = FALSE; }

static void renderWindow(HWND window, const char *name) {
    RECT bounds;
    BITMAPINFO info = {0};
    BITMAPFILEHEADER fileHeader = {0};
    HDC dc;
    HBITMAP bitmap;
    HGDIOBJ old;
    uint32_t *pixels;
    size_t count, foreground = 0, background = 0;
    FILE *out;
    char path[MAX_PATH];

    CHECK(GetWindowRect(window, &bounds));
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = bounds.right - bounds.left;
    info.bmiHeader.biHeight = -(bounds.bottom - bounds.top);
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    CHECK(info.bmiHeader.biWidth > 300 && info.bmiHeader.biHeight < -200);
    count = (size_t)info.bmiHeader.biWidth * (size_t)-info.bmiHeader.biHeight;
    info.bmiHeader.biSizeImage = (DWORD)(count * sizeof(*pixels));

    dc = CreateCompatibleDC(NULL);
    CHECK(dc);
    bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, (void **)&pixels, NULL, 0);
    CHECK(bitmap && pixels);
    old = SelectObject(dc, bitmap);
    CHECK(old && old != HGDI_ERROR);
    PatBlt(dc, 0, 0, info.bmiHeader.biWidth, -info.bmiHeader.biHeight, WHITENESS);
    RedrawWindow(window, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    CHECK(PrintWindow(window, dc, 0));
    GdiFlush();
    for (size_t i = 0; i < count; ++i) {
        unsigned rgb = pixels[i] & 0xffffffu;
        if (rgb > 0xeeeeeeu) ++background;
        if (rgb < 0x808080u) ++foreground;
        pixels[i] = rgb;
    }
    CHECK(background > count / 6 && foreground > count / 400);
    fileHeader.bfType = 0x4d42;
    fileHeader.bfOffBits = sizeof(fileHeader) + sizeof(info.bmiHeader);
    fileHeader.bfSize = fileHeader.bfOffBits + info.bmiHeader.biSizeImage;
    CHECK(snprintf(path, sizeof(path), "%s/%s.bmp", outputDir, name) < (int)sizeof(path));
    out = fopen(path, "wb");
    CHECK(out && fwrite(&fileHeader, sizeof(fileHeader), 1, out) == 1 &&
          fwrite(&info.bmiHeader, sizeof(info.bmiHeader), 1, out) == 1 &&
          fwrite(pixels, sizeof(*pixels), count, out) == count);
    CHECK(!fclose(out));
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    printf("Rendered %s (%ld x %ld)\n", path, (long)info.bmiHeader.biWidth, (long)-info.bmiHeader.biHeight);
}

static BOOL WINAPI recordEndDialog(HWND window, INT_PTR result) {
    CHECK(window);
    pickerResult = result;
    return TRUE;
}

BOOL (WINAPI *__wrap___imp_EndDialog)(HWND, INT_PTR) = recordEndDialog;

static INT_PTR WINAPI renderPicker(HINSTANCE module, LPCWSTR resource, HWND owner, DLGPROC proc, LPARAM context) {
    HWND window, list;
    CHECK(resource == MAKEINTRESOURCEW(IDD_PROCESS_PICKER));
    window = CreateDialogParamW(module, resource, owner, proc, context);
    CHECK(window);
    list = GetDlgItem(window, IDC_PROCESS_RESULTS);
    CHECK(ListView_GetItemCount(list) == 5 && SendMessageW(list, LVM_GETGROUPCOUNT, 0, 0) == 2);
    ShowWindow(window, SW_SHOWNOACTIVATE);
    renderWindow(window, "02-picker");
    CHECK(SetDlgItemTextW(window, IDC_PROCESS_SEARCH, L"SilverPalace"));
    CHECK(ListView_GetItemCount(list) == 2 && SendMessageW(list, LVM_GETGROUPCOUNT, 0, 0) == 2);
    /* Document the visible comparison before choosing a row. */
    CHECK(!IsWindowEnabled(GetDlgItem(window, IDOK)));
    renderWindow(window, "03-search");
    ListView_SetItemState(list, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    CHECK(IsWindowEnabled(GetDlgItem(window, IDOK)));
    pickerResult = 0;
    /* Call our dialog's own controller, not a mouse/keyboard simulation. */
    (void)proc(window, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0);
    CHECK(DestroyWindow(window) && pickerResult == IDOK);
    return pickerResult;
}

INT_PTR (WINAPI *__wrap___imp_DialogBoxParamW)(HINSTANCE, LPCWSTR, HWND, DLGPROC, LPARAM) = renderPicker;

static Ihandle *findByTitle(Ihandle *node, const char *title) {
    const char *current = IupGetAttribute(node, "TITLE");
    if (current && !strcmp(current, title)) return node;
    for (Ihandle *child = IupGetChild(node, 0); child; child = IupGetBrother(child)) {
        Ihandle *found = findByTitle(child, title);
        if (found) return found;
    }
    return NULL;
}

int main(int argc, char **argv) {
    WCHAR desktopName[64];
    HDESK original = GetThreadDesktop(GetCurrentThreadId()), isolated;
    HWND window;
    HICON icon;
    Ihandle *lag, *controls, *delay;

    CHECK(argc == 2);
    outputDir = argv[1];
    swprintf(desktopName, ARRAYSIZE(desktopName), L"ClumsyManualRender_%lu", (unsigned long)GetCurrentProcessId());
    isolated = CreateDesktopW(desktopName, NULL, NULL, 0,
        DESKTOP_CREATEWINDOW | DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS | DESKTOP_ENUMERATE, NULL);
    CHECK(original && isolated && SetThreadDesktop(isolated));

    init(1, argv);
    /* Map test-owned controls but do not run the production singleton and
     * elevation callback. The engine implementation is absent, not disabled. */
    IupSetCallback(dialog, "SHOW_CB", NULL);
    CHECK(IupShowXY(dialog, IUP_CENTER, IUP_CENTER) == IUP_NOERROR);
    window = (HWND)IupGetAttribute(dialog, "HWND");
    CHECK(window);
    icon = LoadIconW(GetModuleHandleW(NULL), L"CLUMSY_ICON");
    if (icon) SendMessageW(window, WM_SETICON, ICON_SMALL, (LPARAM)icon);
    renderWindow(window, "01-main");
    uiChooseProcessCb(chooseProcessButton);
    CHECK(processPid == 4820 && processTargetIsAlive());
    lag = findByTitle(bottomFrame, "Lag");
    CHECK(lag);
    controls = (Ihandle *)IupGetAttribute(lag, CONTROLS_HANDLE);
    delay = IupGetChild(controls, 3);
    CHECK(delay);
    IupSetAttribute(lag, "VALUE", "ON");
    uiToggleControls(lag, 1);
    IupSetAttribute(delay, "VALUE", "300");
    uiSyncInteger(delay);
    CHECK(!filtering && !strcmp(IupGetAttribute(filterButton, "TITLE"), "Start"));
    IupSetFocus(filterButton);
    IupFlush();
    renderWindow(window, "04-lag");

    /* Exercise the transitions without encoding an artificial active network
     * state in the documentation image. The capture engine is still absent. */
    uiStartCb(filterButton);
    CHECK(engineRunning && filtering && !strcmp(IupGetAttribute(filterButton, "TITLE"), "Stop"));
    CHECK(!IsWindowEnabled((HWND)IupGetAttribute(manualModeButton, "HWND")));
    uiStopCb(filterButton);
    CHECK(!engineRunning && !filtering);
    IupDestroy(dialog);
    cleanup();
    SetThreadDesktop(original);
    CloseDesktop(isolated);
    return 0;
}
