/* In-process test of the real Unicode dialog resource and controller. All
 * HWNDs belong to this test and the picker is never shown/activated. */
#include "process_picker.h"
#include "../etc/process_picker_ids.h"
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "picker line %d: %s failed (Win32 error %lu)\n", \
                __LINE__, #condition, (unsigned long)GetLastError()); \
        exit(1); \
    } \
} while (0)

static const ProcessEntry fixtures[] = {
    {.pid = 18724, .created = {1, 10}, .name = L"SilverPalace.exe",
     .displayName = L"\u94f6\u6bbf Client", .isApp = TRUE},
    {.pid = 2403, .created = {2, 10}, .name = L"viewer.exe",
     .displayName = L"Viewer", .isApp = TRUE},
    {.pid = 65243, .created = {3, 10}, .name = L"networkWorker.exe",
     .displayName = L"Network worker", .isApp = FALSE},
};

static HWND hiddenDialog;
static INT_PTR modalResult;
static int loadCount, iconCount;
static BOOL recycledWorker, acceptTest;

BOOL processInventoryLoad(ProcessEntry **entries, size_t *count) {
    *entries = malloc(sizeof(fixtures));
    CHECK(*entries);
    memcpy(*entries, fixtures, sizeof(fixtures));
    *count = ARRAYSIZE(fixtures);
    if (recycledWorker) ++(*entries)[2].created.dwLowDateTime;
    ++loadCount;
    return TRUE;
}

void processInventoryFree(ProcessEntry *entries, size_t count) {
    (void)count;
    free(entries);
}

BOOL processEntryMatches(const ProcessEntry *entry, const WCHAR *query) {
    /* Search matching itself is covered against production inventory in its
     * own suite; fixtures here distinguish picker wiring from that logic. */
    WCHAR pid[16];
    _snwprintf(pid, ARRAYSIZE(pid), L"%lu", (unsigned long)entry->pid);
    return !*query || wcsstr(entry->displayName, query) || wcsstr(entry->name, query) || wcsstr(pid, query);
}

HICON processEntryLoadIcon(const ProcessEntry *entry) {
    CHECK(entry != NULL);
    ++iconCount;
    return CopyIcon(LoadIconW(NULL, MAKEINTRESOURCEW(32512)));
}

static BOOL WINAPI recordEndDialog(HWND dialog, INT_PTR result) {
    CHECK(dialog == hiddenDialog);
    modalResult = result;
    return TRUE;
}

BOOL (WINAPI *__wrap___imp_EndDialog)(HWND, INT_PTR) = recordEndDialog;

static void checkText(HWND list, int row, int column, const WCHAR *expected) {
    WCHAR text[64];
    LVITEMW item = {0};
    item.iSubItem = column;
    item.pszText = text;
    item.cchTextMax = ARRAYSIZE(text);
    CHECK(SendMessageW(list, LVM_GETITEMTEXTW, row, (LPARAM)&item) > 0);
    CHECK(wcscmp(text, expected) == 0);
}

static void checkColumn(HWND list, int index, const WCHAR *expected) {
    WCHAR text[32];
    LVCOLUMNW column = {0};
    column.mask = LVCF_TEXT | LVCF_WIDTH;
    column.pszText = text;
    column.cchTextMax = ARRAYSIZE(text);
    CHECK(SendMessageW(list, LVM_GETCOLUMNW, index, (LPARAM)&column));
    CHECK(column.cx > 0 && wcscmp(text, expected) == 0);
}

static void checkGroup(HWND list, int id, const WCHAR *expected) {
    WCHAR text[64];
    LVGROUP group = {0};
    group.cbSize = sizeof(group);
    group.mask = LVGF_HEADER;
    group.pszHeader = text;
    group.cchHeader = ARRAYSIZE(text);
    CHECK(SendMessageW(list, LVM_GETGROUPINFO, id, (LPARAM)&group) == id);
    CHECK(wcscmp(text, expected) == 0);
}

static void setQuery(HWND dialog, const WCHAR *query) {
    /* SetWindowText on this standard single-line EDIT also delivers EN_CHANGE
     * through the production dialog proc. No system input is synthesized. */
    CHECK(SetDlgItemTextW(dialog, IDC_PROCESS_SEARCH, query));
}

static void checkIcon(HWND dialog, HWND list) {
    NMLVDISPINFOW info = {0};
    int before = iconCount, image;
    HIMAGELIST images = ListView_GetImageList(list, LVSIL_SMALL);
    CHECK(images != NULL);
    info.hdr.hwndFrom = list;
    info.hdr.idFrom = IDC_PROCESS_RESULTS;
    info.hdr.code = LVN_GETDISPINFOW;
    info.item.mask = LVIF_IMAGE;
    info.item.iImage = I_IMAGECALLBACK;
    info.item.iItem = 0;
    SendMessageW(dialog, WM_NOTIFY, IDC_PROCESS_RESULTS, (LPARAM)&info);
    image = info.item.iImage;
    CHECK(image > 0 && image < ImageList_GetImageCount(images));
    info.item.iImage = I_IMAGECALLBACK;
    SendMessageW(dialog, WM_NOTIFY, IDC_PROCESS_RESULTS, (LPARAM)&info);
    CHECK(info.item.iImage == image && iconCount == before + 1);
}

static void checkPicker(HWND dialog) {
    WCHAR status[128];
    HWND list = GetDlgItem(dialog, IDC_PROCESS_RESULTS);
    HWND confirm = GetDlgItem(dialog, IDOK);
    CHECK(list && confirm && GetDlgItem(dialog, IDC_PROCESS_SEARCH));
    CHECK(ListView_GetItemCount(list) == 3);
    CHECK(SendMessageW(list, LVM_ISGROUPVIEWENABLED, 0, 0));
    CHECK(SendMessageW(list, LVM_GETGROUPCOUNT, 0, 0) == 2);
    checkGroup(list, 1, L"Apps (2)");
    checkGroup(list, 2, L"Background processes (1)");
    CHECK(SendMessageW(list, LVM_GETGROUPSTATE, 2, LVGS_COLLAPSED) & LVGS_COLLAPSED);
    checkColumn(list, 0, L"Name");
    checkColumn(list, 1, L"Executable");
    checkColumn(list, 2, L"PID");
    checkText(list, 0, 0, fixtures[0].displayName);
    checkText(list, 0, 1, fixtures[0].name);
    checkText(list, 0, 2, L"18724");

    if (acceptTest) {
        CHECK(ListView_GetNextItem(list, -1, LVNI_SELECTED) == 0);
        CHECK(IsWindowEnabled(confirm));
        SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), (LPARAM)confirm);
        CHECK(modalResult == IDOK);
        return;
    }

    CHECK(!IsWindowEnabled(confirm));
    checkIcon(dialog, list);
    setQuery(dialog, L"\u94f6\u6bbf");
    CHECK(ListView_GetItemCount(list) == 1);
    checkText(list, 0, 1, fixtures[0].name);

    setQuery(dialog, L"6524");
    CHECK(ListView_GetItemCount(list) == 1);
    checkText(list, 0, 1, fixtures[2].name);
    CHECK(!(SendMessageW(list, LVM_GETGROUPSTATE, 2, LVGS_COLLAPSED) & LVGS_COLLAPSED));
    ListView_SetItemState(list, 0, LVIS_SELECTED, LVIS_SELECTED);
    CHECK(IsWindowEnabled(confirm));
    SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(IDC_PROCESS_REFRESH, BN_CLICKED), 0);
    CHECK(loadCount == 2 && ListView_GetItemCount(list) == 1);
    CHECK(ListView_GetNextItem(list, -1, LVNI_SELECTED) == 0 && IsWindowEnabled(confirm));

    recycledWorker = TRUE;
    SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(IDC_PROCESS_REFRESH, BN_CLICKED), 0);
    CHECK(loadCount == 3 && ListView_GetItemCount(list) == 1);
    CHECK(ListView_GetNextItem(list, -1, LVNI_SELECTED) == -1 && !IsWindowEnabled(confirm));
    SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), (LPARAM)confirm);
    CHECK(modalResult == 0);

    setQuery(dialog, L"unknown");
    CHECK(!ListView_GetItemCount(list));
    CHECK(GetDlgItemTextW(dialog, IDC_PROCESS_STATUS, status, ARRAYSIZE(status)) > 0);
    CHECK(wcsstr(status, L"No matching processes"));
    setQuery(dialog, L"");
    CHECK(ListView_GetItemCount(list) == 3);
    CHECK(SendMessageW(list, LVM_GETGROUPSTATE, 2, LVGS_COLLAPSED) & LVGS_COLLAPSED);
    SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0);
    CHECK(modalResult == IDCANCEL);
}

static INT_PTR WINAPI checkDialog(HINSTANCE module, LPCWSTR resource, HWND owner, DLGPROC proc, LPARAM context) {
    CHECK(resource == MAKEINTRESOURCEW(IDD_PROCESS_PICKER));
    CHECK(FindResourceW(module, resource, MAKEINTRESOURCEW(5)) != NULL); /* RT_DIALOG */
    modalResult = 0;
    hiddenDialog = CreateDialogParamW(module, resource, owner, proc, context);
    CHECK(hiddenDialog != NULL && !IsWindowVisible(hiddenDialog));
    checkPicker(hiddenDialog);
    CHECK(DestroyWindow(hiddenDialog));
    hiddenDialog = NULL;
    return modalResult;
}

INT_PTR (WINAPI *__wrap___imp_DialogBoxParamW)(HINSTANCE, LPCWSTR, HWND, DLGPROC, LPARAM) = checkDialog;

int main(void) {
    ProcessEntry selected = {.pid = 8000};
    CHECK(!processPickerChoose(NULL, NULL, &selected) && selected.pid == 8000);
    acceptTest = TRUE;
    CHECK(processPickerChoose(NULL, &fixtures[0], &selected));
    CHECK(selected.pid == fixtures[0].pid && CompareFileTime(&selected.created, &fixtures[0].created) == 0);
    puts("process picker: hidden native dialog, groups, Unicode search, icons and selection passed");
    return 0;
}
