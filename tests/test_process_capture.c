/* Driver-free test. The Windows threads/events and Clumsy packet/module path
 * are real; the WinDivert handle operations and owner snapshots are mocked. */
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "common.h"

#define RULE "(outbound and tcp.SrcPort == 45909)"
#define MANUAL_RULE "outbound and loopback"
static volatile LONG source, opened, captures, sent, shaped;
static volatile LONG bufferSelectedPacket, releaseBufferedPacket, staleOwner, staleChecked;
static HANDLE injector, capture;
static LPOVERLAPPED pendingRead;
static unsigned nextPacket;
static BOOL manual, pendingHasPacket;
static PacketNode *delayed;
volatile short sendState;

static void noop(void) {}
static void closeModule(PacketNode *head, PacketNode *tail) {
    if (delayed) appendNode(delayed);
    delayed = NULL;
}
static short shape(PacketNode *head, PacketNode *tail) {
    PacketNode *node = head->next;
    if (node != tail) {
        assert(node->packetLen == 1 && *node->packet == 'a');
        popNode(node);
        if (InterlockedCompareExchange(&bufferSelectedPacket, 0, 0)) delayed = node;
        else freeNode(node);
        InterlockedIncrement(&shaped);
    }
    if (InterlockedCompareExchange(&releaseBufferedPacket, 0, 0)) closeModule(head, tail);
    return node != tail;
}

static short enabled = 1, disabled;
static Module effect = {.enabledFlag = &enabled, .startUp = noop, .closeDown = closeModule, .process = shape};
static Module other = {.enabledFlag = &disabled};
Module *modules[MODULE_CNT] = {&effect, &other, &other, &other, &other, &other, &other, &other};

char *processFilterBuild(DWORD pid, unsigned *count) {
    LONG snapshot = InterlockedCompareExchange(&source, 0, 0);
    assert(pid == GetCurrentProcessId());
    *count = snapshot == 1 ? 1 : 0;
    return snapshot < 0 ? NULL : _strdup(snapshot ? RULE : "false");
}

BOOL processFilterOwnsPacket(DWORD pid, const void *packet, UINT length, const WINDIVERT_ADDRESS *addr) {
    assert(pid == GetCurrentProcessId() && length == 1);
    if (*(const char *)packet != 'a') return FALSE;
    if (InterlockedCompareExchange(&staleOwner, 0, 0)) {
        InterlockedIncrement(&staleChecked);
        return FALSE;
    }
    return TRUE;
}

HANDLE WinDivertOpen(const char *filter, WINDIVERT_LAYER layer, INT16 priority, UINT64 flags) {
    assert(layer == WINDIVERT_LAYER_NETWORK);
    if (flags == WINDIVERT_FLAG_SEND_ONLY) {
        assert(strcmp(filter, "false") == 0 && priority < 0 && !injector);
        injector = CreateEvent(NULL, TRUE, FALSE, NULL);
        return injector;
    }
    assert(priority == 0 && !capture);
    manual = flags == 0;
    if (manual) assert(strcmp(filter, MANUAL_RULE) == 0 && !injector);
    else assert(flags == WINDIVERT_FLAG_RECV_ONLY && strcmp(filter, RULE) == 0 && injector);
    capture = CreateEvent(NULL, TRUE, FALSE, NULL);
    nextPacket = 0;
    InterlockedIncrement(&captures);
    InterlockedIncrement(&opened);
    return capture;
}

BOOL WinDivertSetParam(HANDLE handle, WINDIVERT_PARAM param, UINT64 value) { return TRUE; }

BOOL WinDivertRecvEx(HANDLE handle, VOID *packet, UINT length, UINT *received, UINT64 flags,
                     WINDIVERT_ADDRESS *addr, UINT *addrLength, LPOVERLAPPED overlapped) {
    assert(handle == capture && overlapped);
    if (nextPacket == 0) {
        memset(addr, 0, sizeof(*addr));
        *(char *)packet = 'b';
        ++nextPacket;
        *received = 1;
        return TRUE;
    }
    pendingRead = overlapped;
    if (!manual && nextPacket == 1) {
        memset(addr, 0, sizeof(*addr));
        *(char *)packet = 'a';
        ++nextPacket;
        pendingHasPacket = TRUE;
        SetEvent(overlapped->hEvent);
    }
    SetLastError(ERROR_IO_PENDING);
    return FALSE;
}

BOOL WinDivertRecv(HANDLE handle, VOID *packet, UINT length, UINT *received, WINDIVERT_ADDRESS *addr) {
    SetLastError(ERROR_NO_DATA);
    return FALSE;
}

static BOOL WINAPI testGetOverlappedResult(HANDLE handle, LPOVERLAPPED overlapped, LPDWORD transferred, BOOL wait) {
    assert(overlapped == pendingRead && handle == capture);
    pendingRead = NULL;
    if (pendingHasPacket) {
        pendingHasPacket = FALSE;
        *transferred = 1;
        return TRUE;
    }
    SetLastError(ERROR_NO_DATA);
    return FALSE;
}

BOOL (WINAPI *__wrap___imp_GetOverlappedResult)(HANDLE, LPOVERLAPPED, LPDWORD, BOOL) = testGetOverlappedResult;

BOOL WinDivertSend(HANDLE handle, const VOID *packet, UINT length, UINT *sentLength, const WINDIVERT_ADDRESS *addr) {
    assert(handle == (manual ? capture : injector) && length == 1 && *(const char *)packet == 'b');
    if (sentLength) *sentLength = 1;
    InterlockedIncrement(&sent);
    return TRUE;
}

BOOL WinDivertShutdown(HANDLE handle, WINDIVERT_SHUTDOWN how) {
    assert(handle == capture && how == WINDIVERT_SHUTDOWN_RECV);
    if (pendingRead) SetEvent(pendingRead->hEvent);
    return TRUE;
}

BOOL WinDivertClose(HANDLE handle) {
    if (handle == capture) {
        assert(!pendingRead);
        capture = NULL;
        manual = FALSE;
        InterlockedDecrement(&captures);
    } else {
        assert(handle == injector && !capture);
        injector = NULL;
    }
    return CloseHandle(handle);
}

static void expectState(const char *rule, unsigned wantedCount, BOOL wantedExit) {
    DWORD deadline = GetTickCount() + 5000;
    do {
        unsigned count = 99;
        BOOL exited = !wantedExit;
        char *filter = divertGetProcessFilter(&count, &exited);
        BOOL match = (rule ? filter && strcmp(rule, filter) == 0 : filter == NULL) &&
            count == wantedCount && exited == wantedExit;
        free(filter);
        if (match) return;
        Sleep(10);
    } while ((LONG)(deadline - GetTickCount()) > 0);
    assert(!"capture did not reach expected state");
}

static void expectCounter(volatile LONG *counter, LONG value) {
    DWORD deadline = GetTickCount() + 5000;
    do {
        if (InterlockedCompareExchange(counter, 0, 0) == value) return;
        Sleep(10);
    } while ((LONG)(deadline - GetTickCount()) > 0);
    assert(!"runtime counter did not reach expected value");
}

int main(void) {
    char message[MSG_BUFSIZE] = {0};
    HANDLE target = CreateEvent(NULL, TRUE, FALSE, NULL);
    assert(target);
    assert(divertStartProcess(GetCurrentProcessId(), target, message));
    expectState("false", 0, FALSE);
    assert(opened == 0);
    InterlockedExchange(&source, 1);
    expectState(RULE, 1, FALSE);
    expectCounter(&sent, 1);
    expectCounter(&shaped, 1);
    InterlockedExchange(&source, -1);
    expectState(NULL, 0, FALSE);
    expectCounter(&captures, 0);
    InterlockedExchange(&bufferSelectedPacket, 1);
    InterlockedExchange(&source, 1);
    expectState(RULE, 1, FALSE);
    expectCounter(&opened, 2);
    expectCounter(&sent, 2);
    expectCounter(&shaped, 2);
    InterlockedExchange(&staleOwner, 1);
    InterlockedExchange(&releaseBufferedPacket, 1);
    expectCounter(&staleChecked, 1);
    SetEvent(target);
    expectState("false", 0, TRUE);
    expectCounter(&captures, 0);
    divertStop();
    assert(!injector);
    assert(!divertStartProcess(GetCurrentProcessId(), target, message));
    assert(CloseHandle(target));
    enabled = 0;
    assert(divertStart(MANUAL_RULE, message) && divertIsRunning());
    expectCounter(&sent, 3);
    divertStop();
    assert(!divertIsRunning() && !capture);
    puts("process capture runtime: passed");
    return 0;
}
