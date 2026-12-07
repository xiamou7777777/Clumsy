#include "process_picker.h"

#include <commctrl.h>
#include <stdlib.h>
#include <wchar.h>
#include "../etc/process_picker_ids.h"

#define PROCESS_QUERY_CAP 256
#define GROUP_APPS 1
#define GROUP_BACKGROUND 2

typedef struct {
    const ProcessEntry *current;
    ProcessEntry *selected;
    ProcessEntry *entries;
    size_t count;
    HIMAGELIST images;
    int *iconIndices; /* Zero = not loaded; stored image index + 1 otherwise. */
    HWND list;
    BOOL grouped, updating, searching, backgroundCollapsed, hasBackgroundGroup;
} Picker;

static BOOL sameProcess(const ProcessEntry *a, const ProcessEntry *b) {
    return a && b && a->pid == b->pid && CompareFileTime(&a->created, &b->created) == 0;
}

static const ProcessEntry *entryAt(Picker *picker, int row) {
    LVITEMW item = {0};
    if (row < 0) return NULL;
    item.mask = LVIF_PARAM;
    item.iItem = row;
    if (!SendMessageW(picker->list, LVM_GETITEMW, 0, (LPARAM)&item) ||
        item.lParam <= 0 || (size_t)item.lParam > picker->count) return NULL;
    return &picker->entries[(size_t)item.lParam - 1];
}

static const ProcessEntry *selectedEntry(Picker *picker) {
    return entryAt(picker, ListView_GetNextItem(picker->list, -1, LVNI_SELECTED));
}

static BOOL hasQuery(const WCHAR *query) {
    for (; *query; ++query) {
        WORD type;
        if (!GetStringTypeW(CT_CTYPE1, query, 1, &type) || !(type & C1_SPACE)) return TRUE;
    }
    return FALSE;
}

static void setColumn(Picker *picker, int index, int width, const WCHAR *title) {
    LVCOLUMNW column = {0};
    column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
    column.pszText = (WCHAR *)title;
    column.cx = width;
    column.fmt = index == 2 ? LVCFMT_RIGHT : LVCFMT_LEFT;
    SendMessageW(picker->list, LVM_INSERTCOLUMNW, index, (LPARAM)&column);
}

static void disableGroups(Picker *picker) {
    RECT size = {0};
    int width;
    picker->grouped = FALSE;
    picker->hasBackgroundGroup = FALSE;
    SendMessageW(picker->list, LVM_ENABLEGROUPVIEW, FALSE, 0);
    SendMessageW(picker->list, LVM_REMOVEALLGROUPS, 0, 0);
    GetClientRect(picker->list, &size);
    width = size.right - GetSystemMetrics(SM_CXVSCROLL);
    ListView_SetColumnWidth(picker->list, 0, width * 36 / 100);
    ListView_SetColumnWidth(picker->list, 1, width * 29 / 100);
    ListView_SetColumnWidth(picker->list, 2, width * 12 / 100);
    setColumn(picker, 3, width * 23 / 100, L"Type");
}

static BOOL insertGroup(Picker *picker, int id, const WCHAR *title, unsigned count, BOOL collapsed) {
    WCHAR label[72];
    LVGROUP group = {0};
    _snwprintf(label, ARRAYSIZE(label), L"%ls (%u)", title, count);
    group.cbSize = sizeof(group);
    group.mask = LVGF_HEADER | LVGF_GROUPID | LVGF_STATE;
    group.pszHeader = label;
    group.iGroupId = id;
    group.stateMask = LVGS_COLLAPSIBLE | LVGS_COLLAPSED;
    group.state = LVGS_COLLAPSIBLE | (collapsed ? LVGS_COLLAPSED : 0);
    return SendMessageW(picker->list, LVM_INSERTGROUP, (WPARAM)-1, (LPARAM)&group) != -1;
}

static void rememberBackground(Picker *picker) {
    if (picker->grouped && picker->hasBackgroundGroup && !picker->searching) {
        LRESULT state = SendMessageW(picker->list, LVM_GETGROUPSTATE, GROUP_BACKGROUND, LVGS_COLLAPSED);
        picker->backgroundCollapsed = (state & LVGS_COLLAPSED) != 0;
    }
}

static void itemText(Picker *picker, int row, int column, const WCHAR *text) {
    LVITEMW item = {0};
    item.iSubItem = column;
    item.pszText = (WCHAR *)text;
    SendMessageW(picker->list, LVM_SETITEMTEXTW, row, (LPARAM)&item);
}

static void renderResults(HWND dialog, Picker *picker, const ProcessEntry *preferred) {
    WCHAR query[PROCESS_QUERY_CAP] = {0}, status[144];
    unsigned apps = 0, background = 0;
    int row = 0, selectedRow = -1;
    BOOL incomplete = FALSE;

    GetDlgItemTextW(dialog, IDC_PROCESS_SEARCH, query, ARRAYSIZE(query));
    rememberBackground(picker);
    picker->searching = hasQuery(query);
    picker->updating = TRUE;
    SendMessageW(picker->list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(picker->list);
    if (picker->grouped) SendMessageW(picker->list, LVM_REMOVEALLGROUPS, 0, 0);

    for (size_t i = 0; i < picker->count; ++i) {
        const ProcessEntry *entry = &picker->entries[i];
        LVITEMW item = {0};
        WCHAR pid[16];
        int inserted;
        if (!processEntryMatches(entry, query)) continue;
        item.mask = LVIF_TEXT | LVIF_PARAM | LVIF_IMAGE;
        item.iItem = row;
        item.pszText = (WCHAR *)(entry->displayName[0] ? entry->displayName : entry->name);
        item.lParam = (LPARAM)(i + 1);
        item.iImage = I_IMAGECALLBACK;
        inserted = (int)SendMessageW(picker->list, LVM_INSERTITEMW, 0, (LPARAM)&item);
        if (inserted < 0) {
            incomplete = TRUE;
            continue;
        }
        ++row;
        if (entry->isApp) ++apps;
        else ++background;
        _snwprintf(pid, ARRAYSIZE(pid), L"%lu", (unsigned long)entry->pid);
        itemText(picker, inserted, 1, entry->name);
        itemText(picker, inserted, 2, pid);
        if (sameProcess(entry, preferred)) selectedRow = inserted;
    }
    if (picker->grouped) {
        BOOL collapse = apps && !picker->searching && picker->backgroundCollapsed && (!preferred || preferred->isApp);
        /* Insert groups only after adding rows: earlier common controls do
         * not accept LVM_INSERTGROUP on an empty list. */
        picker->hasBackgroundGroup = background != 0;
        if ((apps && !insertGroup(picker, GROUP_APPS, L"Apps", apps, FALSE)) ||
            (background && !insertGroup(picker, GROUP_BACKGROUND, L"Background processes", background, collapse))) {
            disableGroups(picker);
        } else {
            for (int i = 0; i < row; ++i) {
                const ProcessEntry *entry = entryAt(picker, i);
                LVITEMW item = {0};
                item.mask = LVIF_GROUPID;
                item.iItem = i;
                item.iGroupId = entry && entry->isApp ? GROUP_APPS : GROUP_BACKGROUND;
                if (!SendMessageW(picker->list, LVM_SETITEMW, 0, (LPARAM)&item)) {
                    disableGroups(picker);
                    break;
                }
            }
        }
    }
    if (!picker->grouped) {
        for (int i = 0; i < row; ++i) {
            const ProcessEntry *entry = entryAt(picker, i);
            if (entry) itemText(picker, i, 3, entry->isApp ? L"App" : L"Background");
        }
    }
    if (selectedRow >= 0) {
        ListView_SetItemState(picker->list, selectedRow, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(picker->list, selectedRow, FALSE);
    } else if (row > 0) {
        ListView_EnsureVisible(picker->list, 0, FALSE);
    }
    SendMessageW(picker->list, WM_SETREDRAW, TRUE, 0);
    RedrawWindow(picker->list, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
    picker->updating = FALSE;
    EnableWindow(GetDlgItem(dialog, IDOK), selectedRow >= 0);

    if (incomplete) {
        SetDlgItemTextW(dialog, IDC_PROCESS_STATUS, L"Could not display all processes. Try Refresh.");
    } else if (!row && picker->searching) {
        SetDlgItemTextW(dialog, IDC_PROCESS_STATUS, L"No matching processes. Try another name or PID.");
    } else if (!row) {
        SetDlgItemTextW(dialog, IDC_PROCESS_STATUS, L"No selectable processes. Start the app and click Refresh.");
    } else {
        _snwprintf(status, ARRAYSIZE(status), L"%u %ls  |  %u background %ls", apps,
                   apps == 1 ? L"app" : L"apps", background, background == 1 ? L"process" : L"processes");
        SetDlgItemTextW(dialog, IDC_PROCESS_STATUS, status);
    }
}

static void releaseIcons(Picker *picker) {
    if (picker->images) ImageList_Destroy(picker->images);
    free(picker->iconIndices);
    picker->images = NULL;
    picker->iconIndices = NULL;
}

static void prepareIcons(Picker *picker) {
    HICON fallback;
    ListView_SetImageList(picker->list, NULL, LVSIL_SMALL);
    releaseIcons(picker);
    picker->images = ImageList_Create(GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                                      ILC_COLOR32 | ILC_MASK, 8, 16);
    if (!picker->images) return;
    fallback = LoadIconW(NULL, MAKEINTRESOURCEW(32512)); /* IDI_APPLICATION (shared). */
    if (!fallback || ImageList_AddIcon(picker->images, fallback) != 0) {
        releaseIcons(picker);
        return;
    }
    picker->iconIndices = calloc(picker->count, sizeof(*picker->iconIndices));
    ListView_SetImageList(picker->list, picker->images, LVSIL_SMALL);
}

static int imageForRow(Picker *picker, int row) {
    const ProcessEntry *entry;
    size_t index;
    HICON icon;
    int result = 0;
    if (!picker->images) return I_IMAGENONE;
    if (!picker->iconIndices) return 0;
    entry = entryAt(picker, row);
    if (!entry) return 0;
    index = (size_t)(entry - picker->entries);
    if (picker->iconIndices[index]) return picker->iconIndices[index] - 1;
    icon = processEntryLoadIcon(entry);
    if (icon) {
        int added = ImageList_AddIcon(picker->images, icon);
        if (added >= 0) result = added;
        DestroyIcon(icon);
    }
    picker->iconIndices[index] = result + 1;
    return result;
}

static void refreshResults(HWND dialog, Picker *picker, const ProcessEntry *preferred) {
    ProcessEntry *entries;
    size_t count;
    ProcessEntry keep;
    if (preferred) keep = *preferred;
    if (!processInventoryLoad(&entries, &count)) {
        SetDlgItemTextW(dialog, IDC_PROCESS_STATUS, L"Could not read running processes. Click Refresh to try again.");
        return;
    }
    picker->updating = TRUE;
    /* Do not let a pending paint resolve an old item's index in the new snapshot. */
    ListView_DeleteAllItems(picker->list);
    processInventoryFree(picker->entries, picker->count);
    picker->entries = entries;
    picker->count = count;
    prepareIcons(picker);
    renderResults(dialog, picker, preferred ? &keep : NULL);
}

static void initList(HWND dialog, Picker *picker) {
    RECT size = {0};
    int width;
    picker->list = GetDlgItem(dialog, IDC_PROCESS_RESULTS);
    SendMessageW(picker->list, CCM_SETUNICODEFORMAT, TRUE, 0);
    ListView_SetExtendedListViewStyle(picker->list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    GetClientRect(picker->list, &size);
    width = size.right - GetSystemMetrics(SM_CXVSCROLL);
    setColumn(picker, 0, width * 51 / 100, L"Name");
    setColumn(picker, 1, width * 37 / 100, L"Executable");
    setColumn(picker, 2, width * 12 / 100, L"PID");
    picker->grouped = SendMessageW(picker->list, LVM_ENABLEGROUPVIEW, TRUE, 0) != -1;
    if (!picker->grouped) disableGroups(picker);
    picker->backgroundCollapsed = TRUE;
}

static void acceptSelection(HWND dialog, Picker *picker) {
    const ProcessEntry *entry = selectedEntry(picker);
    if (!entry) return;
    *picker->selected = *entry;
    EndDialog(dialog, IDOK);
}

static INT_PTR CALLBACK pickerProc(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam) {
    Picker *picker = (Picker *)GetWindowLongPtrW(dialog, DWLP_USER);

    if (message == WM_INITDIALOG) {
        HWND search = GetDlgItem(dialog, IDC_PROCESS_SEARCH);
        picker = (Picker *)lParam;
        SetWindowLongPtrW(dialog, DWLP_USER, (LONG_PTR)picker);
        initList(dialog, picker);
        SendMessageW(search, EM_LIMITTEXT, PROCESS_QUERY_CAP - 1, 0);
        SendMessageW(search, EM_SETCUEBANNER, TRUE, (LPARAM)L"Name, executable, or PID");
        EnableWindow(GetDlgItem(dialog, IDOK), FALSE);
        refreshResults(dialog, picker, picker->current);
        SetFocus(search);
        return FALSE;
    }
    if (!picker) return FALSE;
    switch (message) {
        case WM_COMMAND:
            switch (LOWORD(wParam)) {
                case IDC_PROCESS_SEARCH:
                    if (HIWORD(wParam) == EN_CHANGE) {
                        const ProcessEntry *entry = selectedEntry(picker);
                        renderResults(dialog, picker, entry);
                    }
                    return TRUE;
                case IDC_PROCESS_REFRESH:
                    refreshResults(dialog, picker, selectedEntry(picker));
                    return TRUE;
                case IDOK:
                    acceptSelection(dialog, picker);
                    return TRUE;
                case IDCANCEL:
                    EndDialog(dialog, IDCANCEL);
                    return TRUE;
            }
            break;
        case WM_NOTIFY: {
            NMHDR *notice = (NMHDR *)lParam;
            if (notice->idFrom != IDC_PROCESS_RESULTS) break;
            switch (notice->code) {
                case LVN_GETDISPINFOW: {
                    NMLVDISPINFOW *info = (NMLVDISPINFOW *)notice;
                    if (info->item.mask & LVIF_IMAGE) info->item.iImage = imageForRow(picker, info->item.iItem);
                    return TRUE;
                }
                case LVN_ITEMCHANGED:
                    if (!picker->updating)
                        EnableWindow(GetDlgItem(dialog, IDOK), selectedEntry(picker) != NULL);
                    return TRUE;
                case NM_DBLCLK:
                    if (((NMITEMACTIVATE *)notice)->iItem >= 0) acceptSelection(dialog, picker);
                    return TRUE;
                case NM_RETURN:
                    acceptSelection(dialog, picker);
                    return TRUE;
            }
            break;
        }
        case WM_CLOSE:
            EndDialog(dialog, IDCANCEL);
            return TRUE;
    }
    return FALSE;
}

BOOL processPickerChoose(HWND owner, const ProcessEntry *current, ProcessEntry *selected) {
    INITCOMMONCONTROLSEX controls = {sizeof(controls), ICC_LISTVIEW_CLASSES};
    Picker picker = {0};
    INT_PTR result;
    if (!selected) return FALSE;
    if (!InitCommonControlsEx(&controls)) {
        MessageBoxW(owner, L"Windows could not initialize the process list.", L"Process picker", MB_OK | MB_ICONERROR);
        return FALSE;
    }
    picker.current = current;
    picker.selected = selected;
    result = DialogBoxParamW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDD_PROCESS_PICKER), owner,
                             pickerProc, (LPARAM)&picker);
    releaseIcons(&picker);
    processInventoryFree(picker.entries, picker.count);
    if (result == -1)
        MessageBoxW(owner, L"Windows could not open the process picker.", L"Process picker", MB_OK | MB_ICONERROR);
    return result == IDOK;
}
