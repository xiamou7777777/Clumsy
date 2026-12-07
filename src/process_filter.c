#include "process_filter.h"
#include <iphlpapi.h>
#include <ws2tcpip.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FILTER_LIMIT 32768

typedef struct {
    DWORD pid;
    BOOL eligible;
    int family;
    UINT8 protocol;
    UINT16 localPort, remotePort;  /* Host byte order; addresses are network-order bytes. */
    BYTE local[16], remote[16];
} Endpoint;

typedef struct {
    Endpoint *data;
    size_t count, capacity;
} OwnerTable;

static const BYTE zeroAddr[16];
static const BYTE ipv4Mapped[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 255, 255 };

static BOOL isWildcard(const BYTE ip[16]) {
    return memcmp(ip, zeroAddr, sizeof zeroAddr) == 0;
}

static BOOL isUnicast(int family, const BYTE ip[16]) {
    if (family == AF_INET) return ip[0] != 0 && ip[0] != 127 && ip[0] < 224;
    return !isWildcard(ip) && (ip[0] < 0xfe || (ip[0] == 0xfe && ip[1] < 0x80)) &&
           (memcmp(ip, zeroAddr, 15) != 0 || ip[15] > 1) &&
           memcmp(ip, ipv4Mapped, sizeof ipv4Mapped) != 0;
}

static BOOL isEligibleTcpState(DWORD state) {
    return state >= MIB_TCP_STATE_SYN_SENT && state <= MIB_TCP_STATE_LAST_ACK;
}

static void normalizeMappedV4(Endpoint *ep) {
    if (ep->family != AF_INET6 || memcmp(ep->local, ipv4Mapped, sizeof ipv4Mapped) ||
        (ep->protocol == IPPROTO_TCP && memcmp(ep->remote, ipv4Mapped, sizeof ipv4Mapped))) return;
    memmove(ep->local, ep->local + 12, 4);
    memset(ep->local + 4, 0, 12);
    if (ep->protocol == IPPROTO_TCP) {
        memmove(ep->remote, ep->remote + 12, 4);
        memset(ep->remote + 4, 0, 12);
    }
    ep->family = AF_INET;
}

static BOOL appendEndpoint(OwnerTable *table, Endpoint ep) {
    if (table->count == table->capacity) {
        size_t cap = table->capacity ? table->capacity * 2 : 64;
        Endpoint *grown;
        if (cap < table->capacity || cap > SIZE_MAX / sizeof *grown) {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return FALSE;
        }
        grown = (Endpoint *)realloc(table->data, cap * sizeof *grown);
        if (!grown) {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return FALSE;
        }
        table->data = grown;
        table->capacity = cap;
    }
    normalizeMappedV4(&ep);
    table->data[table->count++] = ep;
    return TRUE;
}

static DWORD readOwnerTable(int family, UINT8 protocol, BYTE **buffer, DWORD *bytes) {
    unsigned tries;
    DWORD needed = 4096, status = ERROR_INSUFFICIENT_BUFFER;
    for (tries = 0; tries < 4 && status == ERROR_INSUFFICIENT_BUFFER; ++tries) {
        BYTE *data;
        if (needed < sizeof(DWORD)) return ERROR_INVALID_DATA;
        data = (BYTE *)realloc(*buffer, needed);
        if (!data) return ERROR_NOT_ENOUGH_MEMORY;
        *buffer = data;
        *bytes = needed;
        if (protocol == IPPROTO_TCP)
            status = GetExtendedTcpTable(data, bytes, FALSE, family, TCP_TABLE_OWNER_PID_ALL, 0);
        else
            status = GetExtendedUdpTable(data, bytes, FALSE, family, UDP_TABLE_OWNER_PID, 0);
        if (status == NO_ERROR && *bytes > needed) return ERROR_INVALID_DATA;
        needed = *bytes;
    }
    return status;
}

/* Convert the four Windows table layouts into one view. Keep unknown owners
 * and inactive rows so a conflict cannot accidentally be read as exclusive. */
static BOOL collectOwners(OwnerTable *table, int family, UINT8 protocol, UINT16 candidatePort) {
    BYTE *raw = NULL;
    DWORD bytes = 0, i;
    DWORD error = readOwnerTable(family, protocol, &raw, &bytes);

    if (error == NO_ERROR) {
#define BEGIN_ROWS(type) \
        const type *native = (const type *)raw; \
        if (bytes < offsetof(type, table) || \
            native->dwNumEntries > (bytes - offsetof(type, table)) / sizeof native->table[0]) { \
            error = ERROR_INVALID_DATA; \
        } else for (i = 0; i < native->dwNumEntries; ++i) { \
            Endpoint ep = {0}; \
            ep.family = family; ep.protocol = protocol; \
            ep.pid = native->table[i].dwOwningPid; \
            ep.localPort = ntohs((UINT16)native->table[i].dwLocalPort); \
            if (candidatePort && ep.localPort != candidatePort) continue;
#define END_ROWS \
            if (!appendEndpoint(table, ep)) { error = GetLastError(); break; } \
        }
        if (protocol == IPPROTO_TCP && family == AF_INET) {
            BEGIN_ROWS(MIB_TCPTABLE_OWNER_PID)
            memcpy(ep.local, &native->table[i].dwLocalAddr, 4);
            memcpy(ep.remote, &native->table[i].dwRemoteAddr, 4);
            ep.remotePort = ntohs((UINT16)native->table[i].dwRemotePort);
            ep.eligible = isEligibleTcpState(native->table[i].dwState);
            END_ROWS
        } else if (protocol == IPPROTO_TCP) {
            BEGIN_ROWS(MIB_TCP6TABLE_OWNER_PID)
            memcpy(ep.local, native->table[i].ucLocalAddr, 16);
            memcpy(ep.remote, native->table[i].ucRemoteAddr, 16);
            ep.remotePort = ntohs((UINT16)native->table[i].dwRemotePort);
            ep.eligible = isEligibleTcpState(native->table[i].dwState) &&
                          !native->table[i].dwLocalScopeId && !native->table[i].dwRemoteScopeId;
            END_ROWS
        } else if (family == AF_INET) {
            BEGIN_ROWS(MIB_UDPTABLE_OWNER_PID)
            memcpy(ep.local, &native->table[i].dwLocalAddr, 4);
            ep.eligible = TRUE;
            END_ROWS
        } else {
            BEGIN_ROWS(MIB_UDP6TABLE_OWNER_PID)
            memcpy(ep.local, native->table[i].ucLocalAddr, 16);
            ep.eligible = !native->table[i].dwLocalScopeId;
            END_ROWS
        }
#undef BEGIN_ROWS
#undef END_ROWS
    }
    free(raw);
    if (error != NO_ERROR) SetLastError(error);
    return error == NO_ERROR;
}

static BOOL collectProtocolOwners(OwnerTable *table, UINT8 protocol, UINT16 candidatePort) {
    /* A native v6 socket may bind an IPv4-mapped address. Check both tables
     * even for an IPv4 packet so its ownership cannot be silently missed. */
    return collectOwners(table, AF_INET, protocol, candidatePort) &&
           collectOwners(table, AF_INET6, protocol, candidatePort);
}

static int compareEndpoints(const void *left, const void *right) {
    const Endpoint *a = (const Endpoint *)left, *b = (const Endpoint *)right;
    int cmp;
    if (a->protocol != b->protocol) return (int)a->protocol - b->protocol;
    if (a->localPort != b->localPort) return (int)a->localPort - b->localPort;
    if (a->family != b->family) return a->family - b->family;
    cmp = memcmp(a->local, b->local, sizeof a->local);
    if (cmp) return cmp;
    if (a->remotePort != b->remotePort) return (int)a->remotePort - b->remotePort;
    return memcmp(a->remote, b->remote, sizeof a->remote);
}

static BOOL isExclusive(const OwnerTable *table, DWORD pid, const Endpoint *ep) {
    BOOL own = FALSE;
    size_t i;
    for (i = 0; i < table->count; ++i) {
        const Endpoint *row = table->data + i;
        if (row->protocol != ep->protocol || row->localPort != ep->localPort) continue;
        if (ep->protocol == IPPROTO_TCP) {
            if (compareEndpoints(row, ep) != 0) continue;
            if (row->pid != pid) return FALSE;
            own = own || row->eligible;
        } else {
            /* Reject every other PID sharing the UDP port, regardless of
             * bound address or address family: Windows supports dual stack
             * and permits overlapping binds in some configurations. */
            if (row->pid != pid) return FALSE;
            if (row->eligible && row->family == ep->family &&
                (isWildcard(row->local) || !memcmp(row->local, ep->local, sizeof ep->local))) own = TRUE;
        }
    }
    return own;
}

static BOOL appendFilter(char *filter, size_t *used, const Endpoint *ep, BOOL first) {
    const char *prefix = first ? "" : " or ";
    const char *ip = ep->family == AF_INET ? "ip" : "ipv6";
    char local[INET6_ADDRSTRLEN], remote[INET6_ADDRSTRLEN];
    int written;

    if (!InetNtopA(ep->family, (void *)ep->local, local, sizeof local)) return FALSE;
    if (ep->protocol == IPPROTO_TCP) {
        if (!InetNtopA(ep->family, (void *)ep->remote, remote, sizeof remote)) return FALSE;
        written = snprintf(filter + *used, FILTER_LIMIT - *used,
            "%s(%s and tcp and ((outbound and %s.SrcAddr == %s and tcp.SrcPort == %u and "
            "%s.DstAddr == %s and tcp.DstPort == %u) or (inbound and %s.DstAddr == %s and "
            "tcp.DstPort == %u and %s.SrcAddr == %s and tcp.SrcPort == %u)))",
            prefix, ip, ip, local, ep->localPort, ip, remote, ep->remotePort,
            ip, local, ep->localPort, ip, remote, ep->remotePort);
    } else if (isWildcard(ep->local)) {
        written = snprintf(filter + *used, FILTER_LIMIT - *used,
            "%s(%s and ((outbound and udp.SrcPort == %u) or (inbound and udp.DstPort == %u)))",
            prefix, ip, ep->localPort, ep->localPort);
    } else {
        written = snprintf(filter + *used, FILTER_LIMIT - *used,
            "%s(%s and ((outbound and %s.SrcAddr == %s and udp.SrcPort == %u) or "
            "(inbound and %s.DstAddr == %s and udp.DstPort == %u)))",
            prefix, ip, ip, local, ep->localPort, ip, local, ep->localPort);
    }
    if (written < 0 || (size_t)written >= FILTER_LIMIT - *used) return FALSE;
    *used += (size_t)written;
    return TRUE;
}

char *processFilterBuild(DWORD pid, unsigned *endpointCount) {
    static const char prefix[] = "!loopback and !fragment and !impostor and "
        "(tcp or (udp and ((ip and ip.SrcAddr >= 1.0.0.0 and ip.SrcAddr < 224.0.0.0 and "
        "(ip.SrcAddr < 127.0.0.0 or ip.SrcAddr >= 128.0.0.0) and "
        "ip.DstAddr >= 1.0.0.0 and ip.DstAddr < 224.0.0.0 and "
        "(ip.DstAddr < 127.0.0.0 or ip.DstAddr >= 128.0.0.0)) or "
        "(ipv6 and ipv6.SrcAddr > ::1 and ipv6.SrcAddr < fe80:: and "
        "ipv6.DstAddr > ::1 and ipv6.DstAddr < fe80:: and "
        "(ipv6.SrcAddr < ::ffff:0:0 or ipv6.SrcAddr > ::ffff:ffff:ffff) and "
        "(ipv6.DstAddr < ::ffff:0:0 or ipv6.DstAddr > ::ffff:ffff:ffff))))) and (";
    OwnerTable owners = {0};
    DWORD error = ERROR_SUCCESS;
    char *filter = NULL;
    const Endpoint *previous = NULL;
    size_t i, used = sizeof prefix - 1;
    unsigned found = 0;

    if (endpointCount) *endpointCount = 0;
    if (!pid) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    if (!collectProtocolOwners(&owners, IPPROTO_TCP, 0) ||
        !collectProtocolOwners(&owners, IPPROTO_UDP, 0)) {
        error = GetLastError();
        goto done;
    }
    filter = (char *)malloc(FILTER_LIMIT);
    if (!filter) {
        error = ERROR_NOT_ENOUGH_MEMORY;
        goto done;
    }
    memcpy(filter, prefix, sizeof prefix);
    if (owners.count > 1) qsort(owners.data, owners.count, sizeof *owners.data, compareEndpoints);
    for (i = 0; i < owners.count; ++i) {
        const Endpoint *ep = owners.data + i;
        if (ep->pid != pid || !ep->eligible || !ep->localPort ||
            (!isUnicast(ep->family, ep->local) &&
             !(ep->protocol == IPPROTO_UDP && isWildcard(ep->local)))) continue;
        if (ep->protocol == IPPROTO_TCP && (!ep->remotePort || !isUnicast(ep->family, ep->remote))) continue;
        if (previous && !compareEndpoints(previous, ep)) continue;
        if (!isExclusive(&owners, pid, ep)) continue;
        if (!appendFilter(filter, &used, ep, found == 0)) {
            error = ERROR_BUFFER_OVERFLOW;
            goto done;
        }
        previous = ep;
        ++found;
    }
    if (!found) memcpy(filter, "false", sizeof "false");
    else if (used + 2 > FILTER_LIMIT) error = ERROR_BUFFER_OVERFLOW;
    else {
        memcpy(filter + used, ")", sizeof ")");
        if (!WinDivertHelperCompileFilter(filter, WINDIVERT_LAYER_NETWORK, NULL, 0, NULL, NULL))
            error = ERROR_BUFFER_OVERFLOW;
    }
done:
    free(owners.data);
    if (error != ERROR_SUCCESS) {
        free(filter);
        SetLastError(error);
        return NULL;
    }
    if (endpointCount) *endpointCount = found;
    return filter;
}

BOOL processFilterOwnsPacket(DWORD pid, const void *packet, UINT packetLen,
                             const WINDIVERT_ADDRESS *addr) {
    Endpoint ep = {0};
    OwnerTable owners = {0};
    PWINDIVERT_IPHDR ip = NULL;
    PWINDIVERT_IPV6HDR ipv6 = NULL;
    PWINDIVERT_TCPHDR tcp = NULL;
    PWINDIVERT_UDPHDR udp = NULL;
    UINT nextLen = 0;
    BOOL own = FALSE;

    if (!pid || !packet || !addr || addr->Layer != WINDIVERT_LAYER_NETWORK ||
        addr->Loopback || addr->Impostor) return FALSE;
    if (!WinDivertHelperParsePacket(packet, packetLen, &ip, &ipv6, &ep.protocol, NULL, NULL, &tcp, &udp,
                                   NULL, NULL, NULL, &nextLen) || nextLen || (!tcp && !udp)) return FALSE;
    if (ip) {
        if (WINDIVERT_IPHDR_GET_FRAGOFF(ip) || WINDIVERT_IPHDR_GET_MF(ip)) return FALSE;
        ep.family = AF_INET;
        memcpy(ep.local, addr->Outbound ? &ip->SrcAddr : &ip->DstAddr, 4);
        memcpy(ep.remote, addr->Outbound ? &ip->DstAddr : &ip->SrcAddr, 4);
    } else if (ipv6) {
        /* The IP helper handles IPv6 extension header chains. For packets
         * with such headers use the library's fragment check as well. */
        if (ipv6->NextHdr != ep.protocol &&
            !WinDivertHelperEvalFilter("!fragment", packet, packetLen, addr)) return FALSE;
        ep.family = AF_INET6;
        memcpy(ep.local, addr->Outbound ? ipv6->SrcAddr : ipv6->DstAddr, 16);
        memcpy(ep.remote, addr->Outbound ? ipv6->DstAddr : ipv6->SrcAddr, 16);
    } else return FALSE;
    if (!isUnicast(ep.family, ep.local) || !isUnicast(ep.family, ep.remote)) return FALSE;
    if (tcp) {
        ep.localPort = ntohs(addr->Outbound ? tcp->SrcPort : tcp->DstPort);
        ep.remotePort = ntohs(addr->Outbound ? tcp->DstPort : tcp->SrcPort);
        if (!ep.remotePort) return FALSE;
    } else ep.localPort = ntohs(addr->Outbound ? udp->SrcPort : udp->DstPort);
    if (!ep.localPort) return FALSE;

    if (collectProtocolOwners(&owners, ep.protocol, ep.localPort)) own = isExclusive(&owners, pid, &ep);
    free(owners.data);
    return own;
}
