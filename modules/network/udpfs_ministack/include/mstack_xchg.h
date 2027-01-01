#ifndef MSTACK_XCHG_H
#define MSTACK_XCHG_H

/*
 * One UDP request/reply exchange through the ministack, for RiptOPL's menu RA requests while a
 * UDPFS chain owns the network adapter (the menu's lwIP stack cannot run then). Reached from the
 * EE with fileXioDevctl("mstack:", ...); shared with src/ranet.c, so plain <stdint.h> types only.
 */

#include <stdint.h>

#define MSTACK_XCHG_DEVICE     "mstack:"
#define MSTACK_DEVCTL_VERSION  0x4D530000 /* returns MSTACK_XCHG_VERSION */
#define MSTACK_DEVCTL_UDP_XCHG 0x4D530001
#define MSTACK_DEVCTL_GET_IP   0x4D530002 /* buf <- the ministack's own IPv4, 4 bytes, network order */
#define MSTACK_XCHG_VERSION    1
#define MSTACK_XCHG_PORT       18196 /* RA_MY_PORT: the PC replies to the port written in the request */
#define MSTACK_XCHG_REQ_MAX    256
#define MSTACK_XCHG_REPLY_MAX  1016 /* reply struct = 1024 bytes, a 64-byte multiple for the EE DMA */

/* buf <- the address of the server udpfs_bd's device comes from, written as MSTACK_DEVCTL_GET_IP does.
 * Returns 4, or 0 until udpfs_bd has found a server. With >= 8 bytes, also returns the native-endian
 * uint32_t owner epoch at offset 4 (success = 8), to detect changes even if the address returns to its original value. */
#define MSTACK_DEVCTL_UDPFS_SERVER 0x4D530003

/* buf <- 16 bytes: ip[4], netmask[4], gateway[4], state[4] (state[0] = MSTACK_NET_*). Returns 16. */
#define MSTACK_DEVCTL_GET_NET    0x4D530004
#define MSTACK_NET_STATIC        0
#define MSTACK_NET_DHCP_OK       1
#define MSTACK_NET_DHCP_FALLBACK 2

/* dst_ip and src_ip are in network byte order, as sin_addr.s_addr. */
typedef struct
{
    uint32_t dst_ip;
    uint16_t dst_port;
    uint16_t timeout_ms;
    uint16_t len;
    uint16_t pad;
    uint8_t data[MSTACK_XCHG_REQ_MAX];
} mstack_xchg_req_t;

typedef struct
{
    uint32_t src_ip;
    uint16_t len;
    uint16_t pad;
    uint8_t data[MSTACK_XCHG_REPLY_MAX];
} mstack_xchg_reply_t;

#define MSTACK_XCHG_REQ_HDR ((unsigned int)(sizeof(mstack_xchg_req_t) - MSTACK_XCHG_REQ_MAX))

/* IOP only: udpfs_bd records that server here (IP_ADDR order). */
void mstack_set_udpfs_server(uint32_t ip);
/* IOP only: main.c records DHCP netmask, gateway and state after startup. */
void mstack_set_net_info(uint32_t netmask, uint32_t gateway, uint8_t dhcp_state);

#endif /* MSTACK_XCHG_H */
