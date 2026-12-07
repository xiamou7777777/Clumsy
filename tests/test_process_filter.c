#include "process_filter.h"
#include <iphlpapi.h>
#include <ws2tcpip.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "line %d: %s failed (Win32 error %lu)\n", \
                __LINE__, #condition, (unsigned long)GetLastError()); \
        exit(1); \
    } \
} while (0)

/* Feed production code synthetic instances of the real Windows MIB tables. */
static MIB_TCPROW_OWNER_PID tcp4[512];
static MIB_TCP6ROW_OWNER_PID tcp6[8];
static MIB_UDPROW_OWNER_PID udp4[8];
static MIB_UDP6ROW_OWNER_PID udp6[8];
static DWORD tcp4Count, tcp6Count, udp4Count, udp6Count;
static BOOL failUdp6;

static DWORD copyTable(void *buffer, DWORD *bytes, size_t rowOffset,
                       const void *rows, size_t rowSize, DWORD rowCount) {
    DWORD required = (DWORD)(rowOffset + rowSize * rowCount);
    if (!buffer || *bytes < required) {
        *bytes = required;
        return ERROR_INSUFFICIENT_BUFFER;
    }
    memset(buffer, 0, required);
    memcpy(buffer, &rowCount, sizeof rowCount);
    memcpy((char *)buffer + rowOffset, rows, rowSize * rowCount);
    *bytes = required;
    return NO_ERROR;
}

#define COPY(type, rows) copyTable(buffer, bytes, offsetof(type, table), rows, sizeof *rows, rows##Count)

static DWORD WINAPI testTcpTable(void *buffer, DWORD *bytes, BOOL order,
                                 ULONG family, TCP_TABLE_CLASS tableClass, ULONG reserved) {
    (void)order;
    CHECK(tableClass == TCP_TABLE_OWNER_PID_ALL || tableClass == TCP_TABLE_OWNER_PID_CONNECTIONS);
    CHECK(!reserved);
    return family == AF_INET ? COPY(MIB_TCPTABLE_OWNER_PID, tcp4) : COPY(MIB_TCP6TABLE_OWNER_PID, tcp6);
}

static DWORD WINAPI testUdpTable(void *buffer, DWORD *bytes, BOOL order,
                                 ULONG family, UDP_TABLE_CLASS tableClass, ULONG reserved) {
    (void)order;
    CHECK(tableClass == UDP_TABLE_OWNER_PID && !reserved);
    if (family == AF_INET6 && failUdp6) return ERROR_ACCESS_DENIED;
    return family == AF_INET ? COPY(MIB_UDPTABLE_OWNER_PID, udp4) : COPY(MIB_UDP6TABLE_OWNER_PID, udp6);
}

#define GetExtendedTcpTable testTcpTable
#define GetExtendedUdpTable testUdpTable
#define processFilterBuild mockFilterBuild
#define processFilterOwnsPacket mockOwnsPacket
#include "../src/process_filter.c"
#undef processFilterBuild
#undef processFilterOwnsPacket

static DWORD v4(const char *text) {
    DWORD addr;
    CHECK(InetPtonA(AF_INET, text, &addr) == 1);
    return addr;
}

static void v6(const char *text, void *addr) {
    CHECK(InetPtonA(AF_INET6, text, addr) == 1);
}

static UINT makePacket(BYTE packet[60], WINDIVERT_ADDRESS *meta, int family, BOOL isTcp,
                       BOOL outbound, const char *local, const char *remote, UINT16 lp, UINT16 rp) {
    unsigned ipBytes = family == AF_INET ? 20 : 40;
    unsigned transportBytes = isTcp ? 20 : 8;
    UINT16 srcPort = htons(outbound ? lp : rp), dstPort = htons(outbound ? rp : lp);
    const char *src = outbound ? local : remote, *dst = outbound ? remote : local;

    memset(packet, 0, 60);
    memset(meta, 0, sizeof *meta);
    meta->Layer = WINDIVERT_LAYER_NETWORK;
    meta->Outbound = outbound;
    meta->IPv6 = family == AF_INET6;
    if (family == AF_INET) {
        packet[0] = 0x45;
        packet[3] = (BYTE)(ipBytes + transportBytes);
        packet[8] = 64;
        packet[9] = isTcp ? IPPROTO_TCP : IPPROTO_UDP;
        CHECK(InetPtonA(family, src, packet + 12) == 1);
        CHECK(InetPtonA(family, dst, packet + 16) == 1);
    } else {
        packet[0] = 0x60;
        packet[5] = (BYTE)transportBytes;
        packet[6] = isTcp ? IPPROTO_TCP : IPPROTO_UDP;
        packet[7] = 64;
        v6(src, packet + 8);
        v6(dst, packet + 24);
    }
    memcpy(packet + ipBytes, &srcPort, 2);
    memcpy(packet + ipBytes + 2, &dstPort, 2);
    if (isTcp) packet[ipBytes + 12] = 0x50;
    else packet[ipBytes + 5] = 8;
    return ipBytes + transportBytes;
}

static void checkMatch(const char *filter, DWORD pid, int family, BOOL tcp, BOOL out,
                       const char *local, const char *remote, UINT16 lp, UINT16 rp, BOOL matches) {
    BYTE packet[60];
    WINDIVERT_ADDRESS addr;
    UINT len = makePacket(packet, &addr, family, tcp, out, local, remote, lp, rp);
    CHECK(WinDivertHelperEvalFilter(filter, packet, len, &addr) == matches);
    CHECK(mockOwnsPacket(pid, packet, len, &addr) == matches);
    if (matches) {
        addr.Loopback = 1;
        CHECK(!WinDivertHelperEvalFilter(filter, packet, len, &addr));
        CHECK(!mockOwnsPacket(pid, packet, len, &addr));
        addr.Loopback = 0;
        addr.Impostor = 1;
        CHECK(!WinDivertHelperEvalFilter(filter, packet, len, &addr));
        CHECK(!mockOwnsPacket(pid, packet, len, &addr));
        if (family == AF_INET) {
            addr.Impostor = 0;
            packet[6] = 0x20;  /* First fragment; the transport header is visible. */
            CHECK(!WinDivertHelperEvalFilter(filter, packet, len, &addr));
            CHECK(!mockOwnsPacket(pid, packet, len, &addr));
        }
    }
}

static void testNativeUdp(void) {
    WSADATA wsa;
    SOCKET sock;
    struct sockaddr_in local = {0};
    int localLen = sizeof local;
    BOOL exclusive = TRUE;
    DWORD pid = GetCurrentProcessId();
    BYTE packet[60];
    WINDIVERT_ADDRESS addr;
    UINT len;
    unsigned count;
    char *filter;

    CHECK(WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    CHECK(sock != INVALID_SOCKET);
    CHECK(setsockopt(sock, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&exclusive, sizeof exclusive) == 0);
    local.sin_family = AF_INET;
    CHECK(bind(sock, (const struct sockaddr *)&local, sizeof local) == 0);
    CHECK(getsockname(sock, (struct sockaddr *)&local, &localLen) == 0 && local.sin_port);
    len = makePacket(packet, &addr, AF_INET, FALSE, TRUE, "192.0.2.2", "198.51.100.1",
                     ntohs(local.sin_port), 9090);
    filter = processFilterBuild(pid, &count);
    CHECK(filter && count && WinDivertHelperEvalFilter(filter, packet, len, &addr));
    CHECK(processFilterOwnsPacket(pid, packet, len, &addr));
    CHECK(!processFilterOwnsPacket(pid + 1, packet, len, &addr));
    CHECK(closesocket(sock) == 0);
    CHECK(!processFilterOwnsPacket(pid, packet, len, &addr));
    CHECK(WSACleanup() == 0);
    free(filter);
}

int main(void) {
    const DWORD target = 1234, other = 5678;
    char *filter, *again;
    unsigned count;
    const char *error = NULL;

    filter = mockFilterBuild(target, &count);
    CHECK(filter && strcmp(filter, "false") == 0 && count == 0);
    free(filter);

    tcp4[0].dwState = MIB_TCP_STATE_ESTAB;
    tcp4[0].dwLocalAddr = v4("192.0.2.1");
    tcp4[0].dwLocalPort = htons(50100);
    tcp4[0].dwRemoteAddr = v4("198.51.100.1");
    tcp4[0].dwRemotePort = htons(443);
    tcp4[0].dwOwningPid = target;
    tcp4[1] = tcp4[0];
    tcp4[1].dwLocalPort = htons(50101);
    tcp4[1].dwOwningPid = other;
    tcp4[2] = tcp4[0];
    tcp4[3] = tcp4[0];
    tcp4[3].dwLocalPort = htons(50102);
    tcp4[3].dwState = MIB_TCP_STATE_LISTEN;
    tcp4Count = 4;

    tcp6[0].dwState = MIB_TCP_STATE_ESTAB;
    tcp6[0].dwLocalPort = htons(50200);
    tcp6[0].dwRemotePort = htons(443);
    tcp6[0].dwOwningPid = target;
    v6("2001:db8::12", tcp6[0].ucLocalAddr);
    v6("2001:db8::23", tcp6[0].ucRemoteAddr);
    tcp6[1] = tcp6[0];
    tcp6[1].dwLocalScopeId = 3;
    tcp6[1].dwLocalPort = htons(50201);
    v6("fe80::12", tcp6[1].ucLocalAddr);
    tcp6Count = 2;

    udp4[0].dwLocalPort = htons(50300);
    udp4[0].dwOwningPid = target;
    udp4[1].dwLocalPort = htons(50301);
    udp4[1].dwLocalAddr = v4("192.0.2.1");
    udp4[1].dwOwningPid = target;
    udp4[2].dwLocalPort = htons(50302);
    udp4[2].dwOwningPid = target;
    udp4Count = 3;
    udp6[0].dwLocalPort = htons(50302);  /* Reject an overlapping dual-stack port. */
    udp6[0].dwOwningPid = other;
    udp6[1].dwLocalPort = htons(50303);
    udp6[1].dwOwningPid = target;
    udp6Count = 2;

    filter = mockFilterBuild(target, &count);
    CHECK(filter && count == 5);
    if (!WinDivertHelperCompileFilter(filter, WINDIVERT_LAYER_NETWORK, NULL, 0, &error, NULL)) {
        fprintf(stderr, "%s in:\n%s\n", error, filter);
        return 1;
    }
    checkMatch(filter, target, AF_INET, TRUE, TRUE, "192.0.2.1", "198.51.100.1", 50100, 443, TRUE);
    checkMatch(filter, target, AF_INET, TRUE, FALSE, "192.0.2.1", "198.51.100.1", 50100, 443, TRUE);
    checkMatch(filter, target, AF_INET, TRUE, TRUE, "192.0.2.1", "198.51.100.1", 50101, 443, FALSE);
    checkMatch(filter, target, AF_INET, TRUE, TRUE, "192.0.2.1", "198.51.100.2", 50100, 443, FALSE);
    checkMatch(filter, target, AF_INET, TRUE, TRUE, "192.0.2.1", "198.51.100.1", 50100, 80, FALSE);
    checkMatch(filter, target, AF_INET, TRUE, FALSE, "192.0.2.1", "198.51.100.1", 50102, 443, FALSE);
    checkMatch(filter, target, AF_INET6, TRUE, FALSE, "2001:db8::12", "2001:db8::23", 50200, 443, TRUE);
    checkMatch(filter, target, AF_INET6, TRUE, FALSE, "fe80::12", "2001:db8::23", 50201, 443, FALSE);
    checkMatch(filter, target, AF_INET, FALSE, TRUE, "192.0.2.2", "198.51.100.1", 50300, 443, TRUE);
    checkMatch(filter, target, AF_INET, FALSE, FALSE, "192.0.2.1", "198.51.100.1", 50301, 443, TRUE);
    checkMatch(filter, target, AF_INET, FALSE, FALSE, "192.0.2.2", "198.51.100.1", 50301, 443, FALSE);
    checkMatch(filter, target, AF_INET, FALSE, FALSE, "192.0.2.1", "198.51.100.1", 50302, 443, FALSE);
    checkMatch(filter, target, AF_INET, FALSE, TRUE, "192.0.2.1", "224.0.0.1", 50300, 443, FALSE);
    checkMatch(filter, target, AF_INET, FALSE, TRUE, "192.0.2.1", "255.255.255.255", 50300, 443, FALSE);
    checkMatch(filter, target, AF_INET6, FALSE, FALSE, "2001:db8::12", "2001:db8::23", 50303, 443, TRUE);
    checkMatch(filter, target, AF_INET6, FALSE, FALSE, "ff02::1", "2001:db8::23", 50303, 443, FALSE);
    checkMatch(filter, target, AF_INET6, FALSE, TRUE, "2001:db8::12", "fe80::23", 50303, 443, FALSE);

    {  /* Shuffling the Windows rows leaves the visible expression stable. */
        MIB_UDPROW_OWNER_PID saved = udp4[0];
        udp4[0] = udp4[1];
        udp4[1] = saved;
    }
    again = mockFilterBuild(target, &count);
    CHECK(again && count == 5 && strcmp(filter, again) == 0);
    free(again);
    {
        BYTE packet[60];
        WINDIVERT_ADDRESS addr;
        UINT len = makePacket(packet, &addr, AF_INET, FALSE, TRUE,
                              "192.0.2.2", "198.51.100.1", 50300, 9000);
        CHECK(WinDivertHelperEvalFilter(filter, packet, len, &addr));
        udp4[1].dwOwningPid = other;
        CHECK(!mockOwnsPacket(target, packet, len, &addr));
        udp4[1].dwOwningPid = target;
        failUdp6 = TRUE;
        CHECK(!mockOwnsPacket(target, packet, len, &addr));
        again = mockFilterBuild(target, &count);
        CHECK(!again && count == 0 && GetLastError() == ERROR_ACCESS_DENIED);
        failUdp6 = FALSE;
    }
    {
        BYTE packet[60];
        WINDIVERT_ADDRESS addr;
        UINT len = makePacket(packet, &addr, AF_INET, TRUE, TRUE,
                              "192.0.2.1", "198.51.100.1", 50100, 443);
        tcp6[2] = tcp6[0];
        v6("::ffff:192.0.2.1", tcp6[2].ucLocalAddr);
        v6("::ffff:198.51.100.1", tcp6[2].ucRemoteAddr);
        tcp6[2].dwLocalPort = htons(50100);
        tcp6[2].dwOwningPid = other;
        tcp6Count = 3;
        CHECK(!mockOwnsPacket(target, packet, len, &addr));
        tcp6Count = 2;
        tcp4[2].dwOwningPid = 0;
        CHECK(!mockOwnsPacket(target, packet, len, &addr));
        again = mockFilterBuild(target, &count);
        CHECK(again && count == 4 && !WinDivertHelperEvalFilter(again, packet, len, &addr));
        free(again);
    }
    free(filter);
    for (tcp4Count = 0; tcp4Count < 512; ++tcp4Count) {
        tcp4[tcp4Count] = tcp4[0];
        tcp4[tcp4Count].dwLocalPort = htons((UINT16)(10000 + tcp4Count));
    }
    again = mockFilterBuild(target, &count);
    CHECK(!again && count == 0 && GetLastError() == ERROR_BUFFER_OVERFLOW);
    testNativeUdp();
    puts("process filter mock/native ownership and WinDivert compile/eval tests passed");
    return 0;
}
