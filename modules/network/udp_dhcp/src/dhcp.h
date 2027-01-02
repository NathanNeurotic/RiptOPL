#ifndef DHCP_H
#define DHCP_H

#include <stdint.h>

/*
 * The part of DHCP (RFC 2131) that gets an address: ask, take the first offer, confirm it. Whole Ethernet
 * frames go in and out, so that the adapter's driver is all it needs. Addresses are in the order of the wire.
 */

#define DHCP_FRAME_MAX 1536

typedef struct
{
    uint8_t ip[4];
    uint8_t netmask[4];
    uint8_t gateway[4]; /* 0.0.0.0: the router named none */
    uint8_t server[4];
} dhcp_lease_t;

/* 1: lease holds the address to use. 0: refused, or no answer within 6 seconds. */
int dhcp_ask(const uint8_t mac[6], uint32_t xid, dhcp_lease_t *lease);

/* From main.c, or from the test. */
void dhcp_send(const uint8_t *frame, int len);
int dhcp_receive(uint8_t *frame); /* waits 10 ms; the length of a frame for UDP port 68 that has come in, or 0 */

#endif
