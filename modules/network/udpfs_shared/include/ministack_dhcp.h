#ifndef MINISTACK_DHCP_H
#define MINISTACK_DHCP_H

/*
 * Minimal RFC 2131 DHCPv4 client shared by udpfs_ministack and smap_udpbd.
 * Pure C with <stdint.h>/<stddef.h> only so it compiles on both IOP and host tests.
 * All IPv4 addresses in structs and arguments use host byte order: (a<<24)|(b<<16)|(c<<8)|d.
 */

#include <stddef.h>
#include <stdint.h>

#define MS_DHCP_CLIENT_PORT 68
#define MS_DHCP_SERVER_PORT 67
#define MS_DHCP_MIN_PACKET  300
#define MS_DHCP_MAX_PACKET  576

#define MS_DHCP_DISCOVER 1
#define MS_DHCP_OFFER    2
#define MS_DHCP_REQUEST  3
#define MS_DHCP_ACK      5
#define MS_DHCP_NAK      6

typedef struct
{
    uint8_t msg_type;
    uint32_t yiaddr;
    uint32_t server_id;
    uint32_t netmask;
    uint32_t gateway;
} ms_dhcp_reply_t;

typedef struct
{
    uint32_t ip;
    uint32_t netmask;
    uint32_t gateway;
} ms_dhcp_lease_t;

typedef struct
{
    uint8_t mac[6];
    uint32_t xid;
    int (*link_up)(void *ctx);                                               /* NULL = already up */
    int (*send_bcast)(void *ctx, const uint8_t *payload, uint16_t len);      /* UDP 0.0.0.0:68 -> 255.255.255.255:67 */
    int (*poll_rx)(void *ctx, uint8_t *buf, uint16_t cap, uint32_t *src_ip); /* >0 len, 0 none */
    void (*delay_ms)(void *ctx, unsigned int ms);
    void *ctx;
} ms_dhcp_io_t;

int ms_dhcp_build_discover(uint8_t *buf, size_t cap, const uint8_t mac[6], uint32_t xid);
int ms_dhcp_build_request(uint8_t *buf, size_t cap, const uint8_t mac[6], uint32_t xid,
                          uint32_t req_ip, uint32_t server_id);
int ms_dhcp_parse_reply(const uint8_t *buf, size_t len, const uint8_t mac[6], uint32_t xid,
                        uint32_t src_ip, ms_dhcp_reply_t *out);

/* RFC 768 UDP checksum in network byte order (suitable for direct assignment to udp.csum). */
uint16_t ms_dhcp_udp_checksum(uint32_t src_ip, uint32_t dst_ip, uint16_t src_port, uint16_t dst_port,
                              const uint8_t *payload, uint16_t len);

/* Run DISCOVER -> OFFER -> REQUEST -> ACK. Returns 0 on lease, -1 on refusal or timeout. */
int ms_dhcp_acquire(const ms_dhcp_io_t *io, ms_dhcp_lease_t *out);

#endif /* MINISTACK_DHCP_H */
