#ifndef CLUMSY_PROCESS_INVENTORY_H
#define CLUMSY_PROCESS_INVENTORY_H

#include <windows.h>
#include <stddef.h>

/* An entry is a value: it can be copied out of an inventory without retaining
 * any inventory allocations or owning an open process/window handle. */
typedef struct {
    DWORD pid;
    FILETIME created;
    WCHAR name[MAX_PATH];
    WCHAR displayName[256];
    BOOL isApp;
    WCHAR path[1024];
    HWND appWindow;
} ProcessEntry;

/* Caller owns the array. Apps are listed first, then background processes. */
BOOL processInventoryLoad(ProcessEntry **entries, size_t *count);
void processInventoryFree(ProcessEntry *entries, size_t count);

/* Edge whitespace is ignored. Substring search covers Unicode names/paths
 * and the decimal PID. An empty query matches every process. */
BOOL processEntryMatches(const ProcessEntry *entry, const WCHAR *query);

/* Caller must DestroyIcon on a returned icon, or CloseHandle on a process
 * handle. Process open succeeds only for the same PID and creation time. */
HICON processEntryLoadIcon(const ProcessEntry *entry);
HANDLE processEntryOpen(const ProcessEntry *entry);

#endif
