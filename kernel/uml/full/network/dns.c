// SPDX-License-Identifier: GPL-2.0-or-later
#include <arpa/inet.h>
#include <network/netmanager/net_connection.h>
#include <stdlib.h>

/* OHOS supplies per-network DNS through NetManager rather than resolv.conf. */
int harmosail_network_dns(struct in_addr *addr, uint16_t *port)
{
	NetConn_NetHandle handle;
	if (OH_NetConn_GetDefaultNet(&handle))
		return -1;
	/* The NDK properties struct includes inline address and route arrays.
	 * It is larger than a UML task stack. */
	NetConn_ConnectionProperties *link = calloc(1, sizeof(*link));
	if (!link)
		return -1;
	int result = -1;
	if (!OH_NetConn_GetConnectionProperties(&handle, link)) {
		for (int i = 0; i < link->dnsListSize && i < NETCONN_MAX_ADDR_SIZE; ++i) {
			if (inet_pton(AF_INET, link->dnsList[i].address, addr) == 1) {
				*port = htons(53);
				result = 0;
				break;
			}
		}
	}
	free(link);
	return result;
}
