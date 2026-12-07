#include <stdlib.h>
#include <memory.h>
#include <winsock2.h>
#include <Ws2tcpip.h>
#include "windivert.h"
#include "common.h"
#include "process_filter.h"
#define DIVERT_PRIORITY 0
#define CLOCK_WAITMS 40
#define PROCESS_REFRESH_MS 500
#define QUEUE_LEN 2 << 10
#define QUEUE_TIME 2 << 9 

/* Manual mode uses one handle. Process mode has a permanent, send-only
 * handle below the priority of the replaceable receive-only handle. */
static HANDLE divertHandle = INVALID_HANDLE_VALUE;
static HANDLE initialCapture = INVALID_HANDLE_VALUE;
static HANDLE loopThread, clockThread, mutex, stopEvent, ioEvent;
static HANDLE processTarget; /* Borrowed until divertStop returns. */
static DWORD processPid;
static UINT64 consumeGeneration; /* Protected by the module mutex. */
static SRWLOCK filterLock = SRWLOCK_INIT;
static char *processFilterText;
static unsigned processEndpointCount;

static DWORD divertReadLoop(LPVOID arg);
static DWORD divertClockLoop(LPVOID arg);

// not to put these in common.h since modules shouldn't see these
extern PacketNode * const head;
extern PacketNode * const tail;

#ifdef _DEBUG
PWINDIVERT_IPHDR dbg_ip_header;
PWINDIVERT_IPV6HDR dbg_ipv6_header;
PWINDIVERT_TCPHDR dbg_tcp_header;
PWINDIVERT_UDPHDR dbg_udp_header;
PWINDIVERT_ICMPHDR dbg_icmp_header;
PWINDIVERT_ICMPV6HDR dbg_icmpv6_header;
UINT payload_len;
void dumpPacket(char *buf, int len, PWINDIVERT_ADDRESS paddr) {
    char *protocol;
    UINT16 srcPort = 0, dstPort = 0;

    WinDivertHelperParsePacket(buf, len, &dbg_ip_header, &dbg_ipv6_header, NULL,
        &dbg_icmp_header, &dbg_icmpv6_header, &dbg_tcp_header, &dbg_udp_header,
        NULL, &payload_len, NULL, NULL);
    // need to cast byte order on port numbers
    if (dbg_tcp_header != NULL) {
        protocol = "TCP ";
        srcPort = ntohs(dbg_tcp_header->SrcPort);
        dstPort = ntohs(dbg_tcp_header->DstPort);
    } else if (dbg_udp_header != NULL) {
        protocol = "UDP ";
        srcPort = ntohs(dbg_udp_header->SrcPort);
        dstPort = ntohs(dbg_udp_header->DstPort);
    } else if (dbg_icmp_header || dbg_icmpv6_header) {
        protocol = "ICMP";
    } else {
        protocol = "???";
    }

    if (dbg_ip_header != NULL) {
        UINT8 *src_addr = (UINT8*)&dbg_ip_header->SrcAddr;
        UINT8 *dst_addr = (UINT8*)&dbg_ip_header->DstAddr;
        LOG("%s.%s: %u.%u.%u.%u:%d->%u.%u.%u.%u:%d",
            protocol,
            paddr->Outbound ? "OUT " : "IN  ",
            src_addr[0], src_addr[1], src_addr[2], src_addr[3], srcPort,
            dst_addr[0], dst_addr[1], dst_addr[2], dst_addr[3], dstPort);
    } else if (dbg_ipv6_header != NULL) {
        UINT16 *src_addr6 = (UINT16*)&dbg_ipv6_header->SrcAddr;
        UINT16 *dst_addr6 = (UINT16*)&dbg_ipv6_header->DstAddr;
        LOG("%s.%s: %x:%x:%x:%x:%x:%x:%x:%x:%d->%x:%x:%x:%x:%x:%x:%x:%x:%d",
            protocol,
            paddr->Outbound ? "OUT " : "IN  ",
            src_addr6[0], src_addr6[1], src_addr6[2], src_addr6[3],
            src_addr6[4], src_addr6[5], src_addr6[6], src_addr6[7], srcPort,
            dst_addr6[0], dst_addr6[1], dst_addr6[2], dst_addr6[3],
            dst_addr6[4], dst_addr6[5], dst_addr6[6], dst_addr6[7], dstPort);
    }
}
#else
#define dumpPacket(x, y, z)
#endif

static BOOL targetAlive(void) {
    return processTarget && WaitForSingleObject(processTarget, 0) == WAIT_TIMEOUT;
}

BOOL divertIsRunning(void) {
    return stopEvent && WaitForSingleObject(stopEvent, 0) == WAIT_TIMEOUT;
}

static void publishProcessFilter(char *filter, unsigned count) {
    AcquireSRWLockExclusive(&filterLock);
    free(processFilterText);
    processFilterText = filter;
    processEndpointCount = filter ? count : 0;
    ReleaseSRWLockExclusive(&filterLock);
}

char *divertGetProcessFilter(unsigned *endpointCount, BOOL *processExited) {
    char *copy = NULL;
    *endpointCount = 0;
    *processExited = processTarget && !targetAlive();
    if (*processExited) return _strdup("false");
    AcquireSRWLockShared(&filterLock);
    if (processFilterText) {
        copy = _strdup(processFilterText);
        if (copy) *endpointCount = processEndpointCount;
    }
    ReleaseSRWLockShared(&filterLock);
    return copy;
}

static HANDLE openCapture(const char *filter, UINT64 flags) {
    HANDLE capture = WinDivertOpen(filter, WINDIVERT_LAYER_NETWORK, DIVERT_PRIORITY, flags);
    if (capture != INVALID_HANDLE_VALUE) {
        WinDivertSetParam(capture, WINDIVERT_PARAM_QUEUE_LENGTH, QUEUE_LEN);
        WinDivertSetParam(capture, WINDIVERT_PARAM_QUEUE_TIME, QUEUE_TIME);
    }
    return capture;
}

static int sendAllListPackets() {
    // send packet from tail to head and remove sent ones
    int sendCount = 0;
    UINT sendLen;
    PacketNode *pnode;
#ifdef _DEBUG
    // check the list is good
    // might go into dead loop but it's better for debugging
    PacketNode *p = head;
    do {
        p = p->next;
    } while (p->next);
    assert(p == tail);
#endif

    while (!isListEmpty()) {
        pnode = popNode(tail->prev);
        sendLen = 0;
        assert(pnode != head);
        /* Never release a previously buffered packet into a socket that
         * another process may have acquired while the packet was delayed. */
        if (processTarget && (!targetAlive() ||
            (pnode->captureGeneration != consumeGeneration &&
             !processFilterOwnsPacket(processPid, pnode->packet, pnode->packetLen, &pnode->addr)))) {
            freeNode(pnode);
            continue;
        }
        // FIXME inbound injection on any kind of packet is failing with a very high percentage
        //       need to contact windivert auther and wait for next release
        if (!WinDivertSend(divertHandle, pnode->packet, pnode->packetLen, &sendLen, &(pnode->addr))) {
            PWINDIVERT_ICMPHDR icmp_header;
            PWINDIVERT_ICMPV6HDR icmpv6_header;
            PWINDIVERT_IPHDR ip_header;
            PWINDIVERT_IPV6HDR ipv6_header;
            LOG("Failed to send a packet. (%lu)", GetLastError());
            dumpPacket(pnode->packet, pnode->packetLen, &(pnode->addr));
            // as noted in windivert help, reinject inbound icmp packets some times would fail
            // workaround this by resend them as outbound
            // TODO not sure is this even working as can't find a way to test
            //      need to document about this
            WinDivertHelperParsePacket(pnode->packet, pnode->packetLen, &ip_header, &ipv6_header, NULL,
                &icmp_header, &icmpv6_header, NULL, NULL, NULL, NULL, NULL, NULL);
            if ((icmp_header || icmpv6_header) && !pnode->addr.Outbound) {
                BOOL resent;
                pnode->addr.Outbound = TRUE;
                if (ip_header) {
                    UINT32 tmp = ip_header->SrcAddr;
                    ip_header->SrcAddr = ip_header->DstAddr;
                    ip_header->DstAddr = tmp;
                } else if (ipv6_header) {
                    UINT32 tmpArr[4];
                    memcpy(tmpArr, ipv6_header->SrcAddr, sizeof(tmpArr));
                    memcpy(ipv6_header->SrcAddr, ipv6_header->DstAddr, sizeof(tmpArr));
                    memcpy(ipv6_header->DstAddr, tmpArr, sizeof(tmpArr));
                }
                resent = WinDivertSend(divertHandle, pnode->packet, pnode->packetLen, &sendLen, &(pnode->addr));
                LOG("Resend failed inbound ICMP packets as outbound: %s", resent ? "SUCCESS" : "FAIL");
                InterlockedExchange16(&sendState, SEND_STATUS_SEND);
            } else {
                InterlockedExchange16(&sendState, SEND_STATUS_FAIL);
            }
        } else {
            if (sendLen < pnode->packetLen) {
                // TODO don't know how this can happen, or it needs to be resent like good old UDP packet
                LOG("Internal Error: DivertSend truncated send packet.");
                InterlockedExchange16(&sendState, SEND_STATUS_FAIL);
            } else {
                InterlockedExchange16(&sendState, SEND_STATUS_SEND);
            }
        }


        freeNode(pnode);
        ++sendCount;
    }
    assert(isListEmpty()); // all packets should be sent by now

    return sendCount;
}

// step function to let module process and consume all packets on the list
static void divertConsumeStep(void) {
#ifdef _DEBUG
    DWORD startTick = GetTickCount(), dt;
#endif
    int ix, cnt;
    // use lastEnabled to keep track of module starting up and closing down
    for (ix = 0; ix < MODULE_CNT; ++ix) {
        Module *module = modules[ix];
        if (*(module->enabledFlag)) {
            if (!module->lastEnabled) {
                module->startUp();
                module->lastEnabled = 1;
            }
            if (module->process(head, tail)) {
                InterlockedIncrement16(&(module->processTriggered));
            }
        } else {
            if (module->lastEnabled) {
                module->closeDown(head, tail);
                module->lastEnabled = 0;
            }
        }
    }
    cnt = sendAllListPackets();
#ifdef _DEBUG
    dt =  GetTickCount() - startTick;
    if (dt > CLOCK_WAITMS / 2) {
        LOG("Costy consume step: %lu ms, sent %d packets", GetTickCount() - startTick, cnt);
    }
#endif
}

// Keep delay/throttle queues moving even when nothing new is being captured.
static DWORD WINAPI divertClockLoop(LPVOID arg) {
    UNREFERENCED_PARAMETER(arg);
    while (WaitForSingleObject(stopEvent, CLOCK_WAITMS) == WAIT_TIMEOUT) {
        DWORD result = WaitForSingleObject(mutex, CLOCK_WAITMS);
        if (result == WAIT_OBJECT_0) {
            ++consumeGeneration;
            divertConsumeStep();
            ReleaseMutex(mutex);
        } else if (result != WAIT_TIMEOUT) {
            if (result == WAIT_ABANDONED) ReleaseMutex(mutex);
            SetEvent(stopEvent);
            break;
        }
    }
    return 0;
}

typedef struct {
    OVERLAPPED overlapped;
    BOOL pending;
    UINT received;
    WINDIVERT_ADDRESS addr;
    char packet[WINDIVERT_MTU_MAX];
} PacketRead;

static void passUnchanged(PacketRead *read, UINT length) {
    if (!WinDivertSend(divertHandle, read->packet, length, NULL, &read->addr))
        InterlockedExchange16(&sendState, SEND_STATUS_FAIL);
}

static void consumeRead(PacketRead *read, UINT length) {
    DWORD result;
    if (WaitForSingleObject(stopEvent, 0) != WAIT_TIMEOUT ||
        (processTarget && (!targetAlive() ||
         !processFilterOwnsPacket(processPid, read->packet, length, &read->addr) || !targetAlive()))) {
        passUnchanged(read, length);
        return;
    }
    result = WaitForSingleObject(mutex, INFINITE);
    if (result == WAIT_OBJECT_0) {
        if (WaitForSingleObject(stopEvent, 0) == WAIT_TIMEOUT && (!processTarget || targetAlive())) {
            PacketNode *node = createNode(read->packet, length, &read->addr);
            if (node) {
                node->captureGeneration = ++consumeGeneration;
                appendNode(node);
                divertConsumeStep();
            } else {
                passUnchanged(read, length);
            }
        } else {
            passUnchanged(read, length);
        }
        ReleaseMutex(mutex);
    } else {
        passUnchanged(read, length);
        if (result == WAIT_ABANDONED) ReleaseMutex(mutex);
        SetEvent(stopEvent);
    }
}

/* Drain already-diverted candidates before closing a filter, so changing
 * endpoints never drops the tail of the old capture queue. */
static void retireCapture(HANDLE capture, PacketRead *read) {
    BOOL shut;
    UINT length;
    if (capture == INVALID_HANDLE_VALUE) return;
    shut = WinDivertShutdown(capture, WINDIVERT_SHUTDOWN_RECV);
    if (read->pending) {
        DWORD completed;
        if (!shut) CancelIoEx(capture, &read->overlapped);
        if (GetOverlappedResult(capture, &read->overlapped, &completed, TRUE))
            passUnchanged(read, (UINT)completed);
        read->pending = FALSE;
    }
    if (shut) {
        while (WinDivertRecv(capture, read->packet, sizeof(read->packet), &length, &read->addr))
            passUnchanged(read, length);
    }
    ResetEvent(ioEvent);
    if (capture != divertHandle) WinDivertClose(capture);
}

static HANDLE refreshCapture(HANDLE capture, PacketRead *read) {
    unsigned count = 0;
    char *filter = processFilterBuild(processPid, &count);
    if (!targetAlive()) {
        free(filter);
        return capture;
    }
    /* Only the capture thread writes these fields during a session. Other
     * readers get copies under filterLock. */
    if (filter && processFilterText && strcmp(filter, processFilterText) == 0) {
        free(filter);
        return capture;
    }
    retireCapture(capture, read);
    capture = INVALID_HANDLE_VALUE;
    if (filter && count) {
        capture = openCapture(filter, WINDIVERT_FLAG_RECV_ONLY);
        if (capture == INVALID_HANDLE_VALUE) {
            LOG("Failed to refresh process capture (%lu)", GetLastError());
            free(filter);
            filter = NULL;
        }
    }
    publishProcessFilter(filter, count);
    return capture;
}

static DWORD WINAPI divertReadLoop(LPVOID arg) {
    PacketRead read;
    HANDLE capture = initialCapture;
    HANDLE waits[] = {stopEvent, ioEvent, processTarget};
    ULONGLONG nextRefresh = GetTickCount64() + PROCESS_REFRESH_MS;

    UNREFERENCED_PARAMETER(arg);
    read.pending = FALSE;
    while (WaitForSingleObject(stopEvent, 0) == WAIT_TIMEOUT) {
        DWORD delay = INFINITE, result;
        if (processTarget) {
            ULONGLONG now;
            if (!targetAlive()) break;
            now = GetTickCount64();
            if (now >= nextRefresh) {
                capture = refreshCapture(capture, &read);
                if (!targetAlive()) break;
                nextRefresh = GetTickCount64() + PROCESS_REFRESH_MS;
            }
            now = GetTickCount64();
            delay = nextRefresh > now ? (DWORD)(nextRefresh - now) : 0;
        }
        if (capture != INVALID_HANDLE_VALUE && !read.pending) {
            memset(&read.overlapped, 0, sizeof(read.overlapped));
            ResetEvent(ioEvent);
            read.overlapped.hEvent = ioEvent;
            if (WinDivertRecvEx(capture, read.packet, sizeof(read.packet), &read.received, 0,
                                &read.addr, NULL, &read.overlapped)) {
                consumeRead(&read, read.received);
                continue;
            }
            if (GetLastError() != ERROR_IO_PENDING) {
                if (!processTarget) break;
                retireCapture(capture, &read);
                capture = INVALID_HANDLE_VALUE;
                publishProcessFilter(NULL, 0);
                continue;
            }
            read.pending = TRUE;
        }
        result = WaitForMultipleObjects(processTarget ? 3 : 2, waits, FALSE, delay);
        if (result == WAIT_OBJECT_0 + 1 && read.pending) {
            DWORD received;
            read.pending = FALSE;
            if (GetOverlappedResult(capture, &read.overlapped, &received, FALSE)) {
                consumeRead(&read, (UINT)received);
            } else {
                if (!processTarget) break;
                retireCapture(capture, &read);
                capture = INVALID_HANDLE_VALUE;
                publishProcessFilter(NULL, 0);
            }
        } else if (result != WAIT_TIMEOUT) {
            break;
        }
    }
    retireCapture(capture, &read);
    SetEvent(stopEvent);
    return 0;
}

static void resetSession(void) {
    if (divertHandle != INVALID_HANDLE_VALUE) WinDivertClose(divertHandle);
    if (loopThread) CloseHandle(loopThread);
    if (clockThread) CloseHandle(clockThread);
    if (mutex) CloseHandle(mutex);
    if (ioEvent) CloseHandle(ioEvent);
    if (stopEvent) CloseHandle(stopEvent);
    divertHandle = initialCapture = INVALID_HANDLE_VALUE;
    loopThread = clockThread = mutex = ioEvent = stopEvent = processTarget = NULL;
    processPid = 0;
    consumeGeneration = 0;
    publishProcessFilter(NULL, 0);
}

static void flushModules(void) {
    ++consumeGeneration;
    for (int ix = 0; ix < MODULE_CNT; ++ix) {
        Module *module = modules[ix];
        if (module->lastEnabled) {
            module->closeDown(head, tail);
            module->lastEnabled = 0;
        }
    }
    sendAllListPackets();
}

static int startSession(const char *manualFilter, DWORD pid, HANDLE target, char buf[]) {
    unsigned count = 0;
    char *filter = NULL;
    if (stopEvent) {
        strcpy(buf, "Filtering is already active.");
        return FALSE;
    }
    if (target) {
        if (!pid || WaitForSingleObject(target, 0) != WAIT_TIMEOUT) {
            strcpy(buf, "Selected process is no longer running.");
            return FALSE;
        }
        filter = processFilterBuild(pid, &count);
        if (!filter) {
            strcpy(buf, "Could not build a safe process filter. No packets intercepted.");
            return FALSE;
        }
    }

    initPacketNodeList();
    for (int ix = 0; ix < MODULE_CNT; ++ix) modules[ix]->lastEnabled = 0;
    mutex = CreateMutex(NULL, FALSE, NULL);
    ioEvent = CreateEvent(NULL, TRUE, FALSE, NULL);
    stopEvent = CreateEvent(NULL, TRUE, FALSE, NULL);
    if (!mutex || !ioEvent || !stopEvent) {
        strcpy(buf, "Failed to initialize filtering workers.");
        goto fail;
    }
    if (target) {
        processTarget = target;
        processPid = pid;
        divertHandle = WinDivertOpen("false", WINDIVERT_LAYER_NETWORK, DIVERT_PRIORITY - 1, WINDIVERT_FLAG_SEND_ONLY);
        if (divertHandle == INVALID_HANDLE_VALUE) goto deviceError;
        if (count) {
            initialCapture = openCapture(filter, WINDIVERT_FLAG_RECV_ONLY);
            if (initialCapture == INVALID_HANDLE_VALUE) goto deviceError;
        }
        publishProcessFilter(filter, count);
        filter = NULL;
    } else {
        divertHandle = initialCapture = openCapture(manualFilter, 0);
        if (divertHandle == INVALID_HANDLE_VALUE) goto deviceError;
    }

    /* If the read thread cannot start, the clock is joined before cleaning up
     * the native handles. No packet-reading worker is left behind. */
    clockThread = CreateThread(NULL, 0, divertClockLoop, NULL, 0, NULL);
    if (clockThread) loopThread = CreateThread(NULL, 0, divertReadLoop, NULL, 0, NULL);
    if (!loopThread) {
        strcpy(buf, "Failed to start filtering workers.");
        SetEvent(stopEvent);
        if (clockThread) WaitForSingleObject(clockThread, INFINITE);
        if (initialCapture != INVALID_HANDLE_VALUE) {
            PacketRead read;
            read.pending = FALSE;
            retireCapture(initialCapture, &read);
        }
        flushModules();
        goto fail;
    }
    return TRUE;

deviceError:
    if (!target && GetLastError() == ERROR_INVALID_PARAMETER) {
        strcpy(buf, "Failed to start filtering: filter syntax error.");
    } else {
        sprintf(buf, "Could not open WinDivert (code: %lu). Run clumsy as Administrator.", GetLastError());
    }
fail:
    free(filter);
    resetSession();
    return FALSE;
}

int divertStart(const char *filter, char buf[]) {
    return startSession(filter, 0, NULL, buf);
}

int divertStartProcess(DWORD pid, HANDLE process, char buf[]) {
    if (!process) {
        strcpy(buf, "Selected process is no longer available.");
        return FALSE;
    }
    return startSession(NULL, pid, process, buf);
}

void divertStop(void) {
    if (!stopEvent) return;
    SetEvent(stopEvent);
    WaitForSingleObject(loopThread, INFINITE);
    WaitForSingleObject(clockThread, INFINITE);
    flushModules();
    resetSession();
}
