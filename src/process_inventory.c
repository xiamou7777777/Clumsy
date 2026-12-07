#include "process_inventory.h"
#include <limits.h>
#include <shellapi.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tlhelp32.h>
#include <wchar.h>
#include <winver.h>

typedef HRESULT (WINAPI *WindowAttribute)(HWND, DWORD, PVOID, DWORD);

typedef struct {
    ProcessEntry *entries;
    size_t count;
    WindowAttribute windowAttribute;
} WindowInventory;

static BOOL isSpace(WCHAR ch) {
    WORD category;
    return GetStringTypeW(CT_CTYPE1, &ch, 1, &category) && (category & C1_SPACE);
}

static BOOL contains(const WCHAR *text, const WCHAR *query, int length) {
    return *text && FindStringOrdinal(FIND_FROMSTART, text, -1, query, length, TRUE) >= 0;
}

BOOL processEntryMatches(const ProcessEntry *entry, const WCHAR *query) {
    const WCHAR *end;
    WCHAR pid[16];
    int length;
    if (!entry) return FALSE;
    if (!query) return TRUE;
    while (*query && isSpace(*query)) ++query;
    end = query + wcslen(query);
    while (end > query && isSpace(end[-1])) --end;
    if (end == query) return TRUE;
    if ((size_t)(end - query) > INT_MAX) return FALSE;
    length = (int)(end - query);

    if (contains(entry->displayName, query, length) || contains(entry->name, query, length) ||
        contains(entry->path, query, length)) return TRUE;
    swprintf(pid, ARRAYSIZE(pid), L"%lu", (unsigned long)entry->pid);
    return contains(pid, query, length);
}

static int orderPid(DWORD a, DWORD b) {
    return (a > b) - (a < b);
}

static int byPid(const void *a, const void *b) {
    return orderPid(((const ProcessEntry *)a)->pid, ((const ProcessEntry *)b)->pid);
}

static int findPid(const void *key, const void *item) {
    return orderPid(*(const DWORD *)key, ((const ProcessEntry *)item)->pid);
}

static int byPresentation(const void *a, const void *b) {
    const ProcessEntry *left = a, *right = b;
    int result;
    if (left->isApp != right->isApp) return left->isApp ? -1 : 1;
    result = CompareStringOrdinal(left->displayName, -1, right->displayName, -1, TRUE);
    if (result && result != CSTR_EQUAL) return result - CSTR_EQUAL;
    result = CompareStringOrdinal(left->name, -1, right->name, -1, TRUE);
    if (result && result != CSTR_EQUAL) return result - CSTR_EQUAL;
    return orderPid(left->pid, right->pid);
}

/* A Task Manager-style approximation: only user-facing top-level windows on
 * the active desktop make a process an App. Explorer's shell and transient
 * tool/helper/owned windows should not do so by themselves. */
static BOOL isApplicationWindow(HWND hwnd, WindowAttribute windowAttribute) {
    LONG_PTR style, extended;
    DWORD cloaked = 0;
    RECT rect;
    WCHAR className[64];
    if (!IsWindowVisible(hwnd) || hwnd == GetShellWindow()) return FALSE;
    style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    extended = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((style & WS_CHILD) || (extended & WS_EX_TOOLWINDOW)) return FALSE;
    if (!(extended & WS_EX_APPWINDOW) && ((extended & WS_EX_NOACTIVATE) || GetWindow(hwnd, GW_OWNER)))
        return FALSE;
    /* DWMWA_CLOAKED = 14; not exposed in some older MinGW headers. */
    if (windowAttribute && SUCCEEDED(windowAttribute(hwnd, 14, &cloaked, sizeof(cloaked))) && cloaked)
        return FALSE;
    if (GetClassNameW(hwnd, className, ARRAYSIZE(className)) &&
        (!wcscmp(className, L"Progman") || !wcscmp(className, L"WorkerW") ||
         !wcscmp(className, L"Shell_TrayWnd") || !wcscmp(className, L"Shell_SecondaryTrayWnd")))
        return FALSE;
    return GetWindowRect(hwnd, &rect) && rect.left < rect.right && rect.top < rect.bottom;
}

static BOOL CALLBACK collectApplication(HWND hwnd, LPARAM param) {
    WindowInventory *inventory = (WindowInventory *)param;
    DWORD pid = 0;
    ProcessEntry *entry;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid) return TRUE;
    entry = bsearch(&pid, inventory->entries, inventory->count, sizeof(*entry), findPid);
    if (entry && !entry->isApp && isApplicationWindow(hwnd, inventory->windowAttribute)) {
        entry->isApp = TRUE;
        entry->appWindow = hwnd;
    }
    return TRUE;
}

static BOOL onFixedDrive(const WCHAR *path) {
    WCHAR root[4] = {path[0], L':', L'\\', 0};
    return ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) &&
        path[1] == L':' && path[2] == L'\\' && GetDriveTypeW(root) == DRIVE_FIXED;
}

typedef struct { WORD language, codepage; } Translation;

static BOOL readDescription(ProcessEntry *entry, void *data, WORD language, WORD codepage) {
    WCHAR key[64], *description;
    UINT length;
    void *value;
    swprintf(key, ARRAYSIZE(key), L"\\StringFileInfo\\%04x%04x\\FileDescription", (unsigned)language, (unsigned)codepage);
    if (!VerQueryValueW(data, key, &value, &length) || !length || !value) return FALSE;
    description = value;
    while (length && *description && isSpace(*description)) {
        ++description;
        --length;
    }
    while (length && (!description[length - 1] || isSpace(description[length - 1]))) --length;
    if (!length) return FALSE;
    if (length >= ARRAYSIZE(entry->displayName)) length = ARRAYSIZE(entry->displayName) - 1;
    if (description[length - 1] >= 0xD800 && description[length - 1] <= 0xDBFF) --length;
    if (!length) return FALSE;
    wcsncpy(entry->displayName, description, length);
    entry->displayName[length] = L'\0';
    return TRUE;
}

static void annotateApplicationName(ProcessEntry *entry) {
    DWORD size;
    void *data;
    if (!onFixedDrive(entry->path)) return;
    size = GetFileVersionInfoSizeW(entry->path, NULL);
    if (!size || size > 1024 * 1024) return;
    data = malloc(size);
    if (!data) return;
    if (GetFileVersionInfoW(entry->path, 0, size, data)) {
        UINT count = 0;
        Translation *languages = NULL;
        void *value;
        BOOL found = FALSE;
        if (VerQueryValueW(data, L"\\VarFileInfo\\Translation", &value, &count) && value) {
            WORD preferred = GetUserDefaultUILanguage();
            languages = value;
            count /= sizeof(*languages);
            for (UINT i = 0; i < count && !found; ++i) {
                if (languages[i].language == preferred)
                    found = readDescription(entry, data, preferred, languages[i].codepage);
            }
            for (UINT i = 0; i < count && !found; ++i)
                found = readDescription(entry, data, languages[i].language, languages[i].codepage);
        }
        if (!found) readDescription(entry, data, 0x0409, 0x04b0);
    }
    free(data);
}

static BOOL readProcess(const PROCESSENTRY32W *item, ProcessEntry *entry) {
    FILETIME exited, kernel, user;
    const WCHAR *name = item->szExeFile;
    DWORD pathLength = ARRAYSIZE(entry->path);
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, item->th32ProcessID);
    BOOL live;
    if (!process) return FALSE;
    live = GetProcessTimes(process, &entry->created, &exited, &kernel, &user);
    if (live && QueryFullProcessImageNameW(process, 0, entry->path, &pathLength)) {
        const WCHAR *lastSlash = wcsrchr(entry->path, L'\\');
        if (lastSlash && lastSlash[1]) name = lastSlash + 1;
    } else {
        entry->path[0] = 0;
    }
    live = live && WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
    CloseHandle(process);
    if (!live) return FALSE;
    entry->pid = item->th32ProcessID;
    wcsncpy(entry->name, name, ARRAYSIZE(entry->name) - 1);
    wcsncpy(entry->displayName, entry->name, ARRAYSIZE(entry->displayName) - 1);
    return TRUE;
}

BOOL processInventoryLoad(ProcessEntry **entries, size_t *count) {
    HANDLE snapshot;
    PROCESSENTRY32W item;
    ProcessEntry *rows = NULL;
    size_t used = 0, capacity = 0;
    DWORD self = GetCurrentProcessId(), session, error = ERROR_NO_MORE_FILES;
    BOOL knowsSession = ProcessIdToSessionId(self, &session);
    if (!entries || !count) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    *entries = NULL;
    *count = 0;
    snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return FALSE;
    item.dwSize = sizeof(item);
    if (!Process32FirstW(snapshot, &item)) {
        error = GetLastError();
    } else {
        do {
            ProcessEntry entry = {0};
            DWORD pidSession;
            if (!item.th32ProcessID || item.th32ProcessID == self) continue;
            /* Retain accessible services (session 0), not another user's
             * interactive apps that cannot appear on this desktop. */
            if (knowsSession && session && ProcessIdToSessionId(item.th32ProcessID, &pidSession) &&
                pidSession && pidSession != session) continue;
            if (!readProcess(&item, &entry)) continue;
            if (used == capacity) {
                size_t next = capacity ? capacity * 2 : 128;
                ProcessEntry *grown = next >= capacity && next <= SIZE_MAX / sizeof(*rows) ?
                    realloc(rows, next * sizeof(*rows)) : NULL;
                if (!grown) {
                    error = ERROR_NOT_ENOUGH_MEMORY;
                    break;
                }
                rows = grown;
                capacity = next;
            }
            rows[used++] = entry;
        } while (Process32NextW(snapshot, &item));
        if (error != ERROR_NOT_ENOUGH_MEMORY) error = GetLastError();
    }
    CloseHandle(snapshot);
    if (error != ERROR_NO_MORE_FILES) {
        free(rows);
        SetLastError(error);
        return FALSE;
    }
    if (used) {
        HMODULE dwm = LoadLibraryExW(L"dwmapi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        WindowInventory context = {
            .entries = rows, .count = used,
            .windowAttribute = dwm ? (WindowAttribute)(void *)GetProcAddress(dwm, "DwmGetWindowAttribute") : NULL,
        };
        qsort(rows, used, sizeof(*rows), byPid);
        EnumWindows(collectApplication, (LPARAM)&context);
        if (dwm) FreeLibrary(dwm);
        for (size_t i = 0; i < used; ++i) {
            if (rows[i].isApp) annotateApplicationName(&rows[i]);
        }
        qsort(rows, used, sizeof(*rows), byPresentation);
    }
    *entries = rows;
    *count = used;
    return TRUE;
}

void processInventoryFree(ProcessEntry *entries, size_t count) {
    (void)count;
    free(entries);
}

HICON processEntryLoadIcon(const ProcessEntry *entry) {
    HICON icon = NULL;
    DWORD pid = 0;
    if (!entry) return NULL;
    if (entry->appWindow && GetWindowThreadProcessId(entry->appWindow, &pid) && pid == entry->pid) {
        HICON shared = (HICON)GetClassLongPtrW(entry->appWindow, GCLP_HICONSM);
        DWORD_PTR reply = 0;
        if (!shared && SendMessageTimeoutW(entry->appWindow, WM_GETICON, ICON_SMALL2, 0,
                                          SMTO_ABORTIFHUNG | SMTO_BLOCK | SMTO_ERRORONEXIT, 25, &reply))
            shared = (HICON)reply;
        if (!shared) shared = (HICON)GetClassLongPtrW(entry->appWindow, GCLP_HICON);
        if (shared) icon = CopyIcon(shared);
    }
    if (!icon && onFixedDrive(entry->path)) ExtractIconExW(entry->path, 0, NULL, &icon, 1);
    if (!icon) icon = CopyIcon(LoadIconW(NULL, MAKEINTRESOURCEW(32512))); /* IDI_APPLICATION */
    return icon;
}

HANDLE processEntryOpen(const ProcessEntry *entry) {
    FILETIME created, exited, kernel, user;
    HANDLE process;
    if (!entry || !entry->pid) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, entry->pid);
    if (!process) return NULL;
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user) ||
        CompareFileTime(&entry->created, &created) || WaitForSingleObject(process, 0) != WAIT_TIMEOUT) {
        CloseHandle(process);
        SetLastError(ERROR_NOT_FOUND);
        return NULL;
    }
    return process;
}
