#ifndef CLUMSY_PROCESS_FILTER_H
#define CLUMSY_PROCESS_FILTER_H

#include <winsock2.h>
#include <windows.h>
#include "windivert.h"

/* The caller owns the returned NETWORK filter. NULL means enumeration or
 * compilation failed (GetLastError); "false" means no eligible endpoints.
 * TCP uses complete directional tuples; UDP uses an unshared local port,
 * additionally constrained to its bound address when it is not a wildcard. */
char *processFilterBuild(DWORD pid, unsigned *endpointCount);

/* Re-check a captured candidate against current OS endpoint ownership. False
 * means pass the packet through unchanged. The caller pins process identity. */
BOOL processFilterOwnsPacket(DWORD pid, const void *packet, UINT packetLen,
                             const WINDIVERT_ADDRESS *addr);

#endif
