#include "process_inventory.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "line %d: %s failed (Win32 error %lu)\n", \
                __LINE__, #condition, (unsigned long)GetLastError()); \
        exit(1); \
    } \
} while (0)

static void testSearch(void) {
    ProcessEntry entry = {
        .pid = 48152,
        .name = L"\u6E38\u620FClient.exe",
        .displayName = L"\u6E38\u620F QA Studio",
        .path = L"C:\\Games\\\u6E38\u620FClient.exe",
    };
    CHECK(processEntryMatches(&entry, L"\t   "));
    CHECK(processEntryMatches(&entry, L"  cLiEnt.ExE "));
    CHECK(processEntryMatches(&entry, L"\u6E38\u620F"));
    CHECK(processEntryMatches(&entry, L"\u3000qa stud\u3000"));
    CHECK(processEntryMatches(&entry, L"C:\\GAMES"));
    CHECK(processEntryMatches(&entry, L"48152"));
    CHECK(processEntryMatches(&entry, L"815"));
    CHECK(!processEntryMatches(&entry, L"48153"));
    CHECK(!processEntryMatches(&entry, L"server"));
}

static void testPinnedIdentityAndFallbackIcon(void) {
    FILETIME exited, kernel, user;
    ProcessEntry entry = {.pid = GetCurrentProcessId()};
    HANDLE process;
    HICON icon;
    CHECK(GetProcessTimes(GetCurrentProcess(), &entry.created, &exited, &kernel, &user));
    process = processEntryOpen(&entry);
    CHECK(process != NULL);
    CHECK(WaitForSingleObject(process, 0) == WAIT_TIMEOUT);
    CloseHandle(process);
    ++entry.created.dwLowDateTime;
    CHECK(!processEntryOpen(&entry));

    icon = processEntryLoadIcon(&entry);
    CHECK(icon != NULL);
    CHECK(DestroyIcon(icon));
}

static void testNativeInventory(void) {
    ProcessEntry *entries = NULL;
    size_t count = 0, i, j;
    BOOL sawBackground = FALSE;
    CHECK(processInventoryLoad(&entries, &count));
    CHECK(entries && count > 0);
    for (i = 0; i < count; ++i) {
        CHECK(entries[i].pid && entries[i].pid != GetCurrentProcessId());
        CHECK(*entries[i].name && *entries[i].displayName);
        CHECK(processEntryMatches(&entries[i], entries[i].name));
        if (!entries[i].isApp) sawBackground = TRUE;
        else CHECK(!sawBackground && entries[i].appWindow);
        for (j = 0; j < i; ++j) CHECK(entries[i].pid != entries[j].pid);
    }
    CHECK(sawBackground);
    processInventoryFree(entries, count);
}

/* Exercise real Windows classification without touching the user's active
 * desktop. The helper has one normal window and one tool window; after the
 * normal one hides, retaining the visible tool window isn't enough. */
static int windowFixture(const char *readyArg, const char *nextArg) {
    HANDLE ready = (HANDLE)(UINT_PTR)_strtoui64(readyArg, NULL, 10);
    HANDLE next = (HANDLE)(UINT_PTR)_strtoui64(nextArg, NULL, 10);
    HWND app = CreateWindowExW(0, L"STATIC", L"Inventory App Fixture", WS_POPUP | WS_VISIBLE,
                              0, 0, 160, 100, NULL, NULL, NULL, NULL);
    HWND tool = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"Inventory Tool Fixture", WS_POPUP | WS_VISIBLE,
                               0, 0, 160, 100, NULL, NULL, NULL, NULL);
    CHECK(app && tool && SetEvent(ready));
    CHECK(WaitForSingleObject(next, 8000) == WAIT_OBJECT_0);
    ShowWindow(app, SW_HIDE);
    CHECK(SetEvent(ready));
    CHECK(WaitForSingleObject(next, 8000) == WAIT_OBJECT_0);
    DestroyWindow(tool);
    DestroyWindow(app);
    return 0;
}

static BOOL fixtureAppStatus(DWORD pid) {
    ProcessEntry *entries;
    size_t count, i;
    BOOL isApp;
    CHECK(processInventoryLoad(&entries, &count));
    for (i = 0; i < count && entries[i].pid != pid; ++i) {}
    CHECK(i < count);
    isApp = entries[i].isApp;
    processInventoryFree(entries, count);
    return isApp;
}

static void testWindowClassification(void) {
    SECURITY_ATTRIBUTES inherited = {.nLength = sizeof(inherited), .bInheritHandle = TRUE};
    STARTUPINFOW startup = {.cb = sizeof(startup)};
    PROCESS_INFORMATION child;
    HDESK original = GetThreadDesktop(GetCurrentThreadId());
    HDESK testDesktop;
    WCHAR desktopName[64], station[64], desktopPath[128], exe[1024], command[1152];
    HANDLE ready = CreateEventW(&inherited, FALSE, FALSE, NULL);
    HANDLE next = CreateEventW(&inherited, FALSE, FALSE, NULL);
    DWORD bytes, exitCode;

    CHECK(ready && next && original);
    swprintf(desktopName, ARRAYSIZE(desktopName), L"ClumsyInventory_%lu", (unsigned long)GetCurrentProcessId());
    CHECK(GetUserObjectInformationW(GetProcessWindowStation(), UOI_NAME, station, sizeof(station), &bytes));
    swprintf(desktopPath, ARRAYSIZE(desktopPath), L"%ls\\%ls", station, desktopName);
    testDesktop = CreateDesktopW(desktopName, NULL, NULL, 0,
                                DESKTOP_CREATEWINDOW | DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS | DESKTOP_ENUMERATE,
                                NULL);
    CHECK(testDesktop && SetThreadDesktop(testDesktop));
    DWORD length = GetModuleFileNameW(NULL, exe, ARRAYSIZE(exe));
    CHECK(length && length < ARRAYSIZE(exe));
    swprintf(command, ARRAYSIZE(command), L"\"%ls\" --window-fixture %llu %llu", exe,
             (unsigned long long)(UINT_PTR)ready, (unsigned long long)(UINT_PTR)next);
    startup.lpDesktop = desktopPath;
    CHECK(CreateProcessW(exe, command, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &startup, &child));
    CloseHandle(child.hThread);
    CHECK(WaitForSingleObject(ready, 8000) == WAIT_OBJECT_0);
    CHECK(fixtureAppStatus(child.dwProcessId));
    CHECK(SetEvent(next) && WaitForSingleObject(ready, 8000) == WAIT_OBJECT_0);
    CHECK(!fixtureAppStatus(child.dwProcessId));
    CHECK(SetEvent(next) && WaitForSingleObject(child.hProcess, 8000) == WAIT_OBJECT_0);
    CHECK(GetExitCodeProcess(child.hProcess, &exitCode) && !exitCode);
    CloseHandle(child.hProcess);
    CloseHandle(next);
    CloseHandle(ready);
    CHECK(SetThreadDesktop(original) && CloseDesktop(testDesktop));
}

int main(int argc, char **argv) {
    if (argc == 4 && !strcmp(argv[1], "--window-fixture")) return windowFixture(argv[2], argv[3]);
    testSearch();
    testPinnedIdentityAndFallbackIcon();
    testNativeInventory();
    testWindowClassification();
    puts("process inventory: Unicode/PID search, identity, icons and native window grouping passed");
    return 0;
}
