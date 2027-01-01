#include "ministack_dhcp.h"

#include <string.h>

#define DHCP_OP_REQUEST 1
#define DHCP_OP_REPLY   2
#define DHCP_HTYPE_ETH  1
#define DHCP_HLEN_ETH   6
#define DHCP_MAGIC_OFF  236
#define DHCP_OPTS_OFF   240

#define DHCP_OPT_PAD       0
#define DHCP_OPT_NETMASK   1
#define DHCP_OPT_ROUTER    3
#define DHCP_OPT_REQ_IP    50
#define DHCP_OPT_MSG_TYPE  53
#define DHCP_OPT_SERVER_ID 54
#define DHCP_OPT_PARAM_REQ 55
#define DHCP_OPT_END       255

#define DHCP_DEFAULT_MASK 0xFFFFFF00U /* 255.255.255.0 */

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v & 0xFF);
}

static uint32_t get_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static int dhcp_init_request_hdr(uint8_t *buf, size_t cap, const uint8_t mac[6], uint32_t xid)
{
    if (buf == NULL || mac == NULL || cap < MS_DHCP_MIN_PACKET)
        return -1;

    memset(buf, 0, MS_DHCP_MIN_PACKET);
    buf[0] = DHCP_OP_REQUEST;
    buf[1] = DHCP_HTYPE_ETH;
    buf[2] = DHCP_HLEN_ETH;
    put_be32(buf + 4, xid);
    /* Broadcast flag (0x8000): ask the router to broadcast replies to 255.255.255.255:68 while ip == 0.0.0.0. */
    buf[10] = 0x80;
    buf[11] = 0x00;
    memcpy(buf + 28, mac, 6);
    /* RFC 2131 magic cookie: 99.130.83.99 */
    buf[DHCP_MAGIC_OFF + 0] = 99;
    buf[DHCP_MAGIC_OFF + 1] = 130;
    buf[DHCP_MAGIC_OFF + 2] = 83;
    buf[DHCP_MAGIC_OFF + 3] = 99;
    return 0;
}

int ms_dhcp_build_discover(uint8_t *buf, size_t cap, const uint8_t mac[6], uint32_t xid)
{
    size_t pos = DHCP_OPTS_OFF;

    if (dhcp_init_request_hdr(buf, cap, mac, xid) < 0)
        return -1;

    buf[pos++] = DHCP_OPT_MSG_TYPE;
    buf[pos++] = 1;
    buf[pos++] = MS_DHCP_DISCOVER;

    buf[pos++] = DHCP_OPT_PARAM_REQ;
    buf[pos++] = 2;
    buf[pos++] = DHCP_OPT_NETMASK;
    buf[pos++] = DHCP_OPT_ROUTER;

    buf[pos++] = DHCP_OPT_END;
    return MS_DHCP_MIN_PACKET;
}

int ms_dhcp_build_request(uint8_t *buf, size_t cap, const uint8_t mac[6], uint32_t xid,
                          uint32_t req_ip, uint32_t server_id)
{
    size_t pos = DHCP_OPTS_OFF;

    if (req_ip == 0 || req_ip == 0xFFFFFFFFU || dhcp_init_request_hdr(buf, cap, mac, xid) < 0)
        return -1;

    buf[pos++] = DHCP_OPT_MSG_TYPE;
    buf[pos++] = 1;
    buf[pos++] = MS_DHCP_REQUEST;

    buf[pos++] = DHCP_OPT_REQ_IP;
    buf[pos++] = 4;
    put_be32(buf + pos, req_ip);
    pos += 4;

    if (server_id != 0) {
        buf[pos++] = DHCP_OPT_SERVER_ID;
        buf[pos++] = 4;
        put_be32(buf + pos, server_id);
        pos += 4;
    }

    buf[pos++] = DHCP_OPT_PARAM_REQ;
    buf[pos++] = 2;
    buf[pos++] = DHCP_OPT_NETMASK;
    buf[pos++] = DHCP_OPT_ROUTER;

    buf[pos++] = DHCP_OPT_END;
    return MS_DHCP_MIN_PACKET;
}

int ms_dhcp_parse_reply(const uint8_t *buf, size_t len, const uint8_t mac[6], uint32_t xid,
                        uint32_t src_ip, ms_dhcp_reply_t *out)
{
    size_t pos;
    uint8_t msg_type = 0;
    uint32_t yiaddr;
    uint32_t server_id = 0;
    uint32_t netmask = 0;
    uint32_t gateway = 0;

    if (buf == NULL || mac == NULL || out == NULL || len < DHCP_OPTS_OFF)
        return -1;
    if (buf[0] != DHCP_OP_REPLY || buf[1] != DHCP_HTYPE_ETH || buf[2] != DHCP_HLEN_ETH)
        return -1;
    if (get_be32(buf + 4) != xid)
        return -1;
    if (memcmp(buf + 28, mac, 6) != 0)
        return -1;
    if (buf[DHCP_MAGIC_OFF + 0] != 99 || buf[DHCP_MAGIC_OFF + 1] != 130 ||
        buf[DHCP_MAGIC_OFF + 2] != 83 || buf[DHCP_MAGIC_OFF + 3] != 99)
        return -1;

    pos = DHCP_OPTS_OFF;
    while (pos < len) {
        uint8_t opt = buf[pos++];
        uint8_t olen;

        if (opt == DHCP_OPT_PAD)
            continue;
        if (opt == DHCP_OPT_END)
            break;
        if (pos >= len)
            return -1;
        olen = buf[pos++];
        if (olen > len - pos)
            return -1;

        if (opt == DHCP_OPT_MSG_TYPE && olen == 1)
            msg_type = buf[pos];
        else if (opt == DHCP_OPT_SERVER_ID && olen == 4)
            server_id = get_be32(buf + pos);
        else if (opt == DHCP_OPT_NETMASK && olen == 4)
            netmask = get_be32(buf + pos);
        else if (opt == DHCP_OPT_ROUTER && olen >= 4)
            gateway = get_be32(buf + pos);

        pos += olen;
    }

    if (msg_type != MS_DHCP_OFFER && msg_type != MS_DHCP_ACK && msg_type != MS_DHCP_NAK)
        return -1;

    yiaddr = get_be32(buf + 16);
    if (msg_type != MS_DHCP_NAK && (yiaddr == 0 || yiaddr == 0xFFFFFFFFU))
        return -1;

    if (server_id == 0)
        server_id = src_ip;
    if (netmask == 0)
        netmask = DHCP_DEFAULT_MASK;

    out->msg_type = msg_type;
    out->yiaddr = yiaddr;
    out->server_id = server_id;
    out->netmask = netmask;
    out->gateway = gateway;
    return 0;
}

uint16_t ms_dhcp_udp_checksum(uint32_t src_ip, uint32_t dst_ip, uint16_t src_port, uint16_t dst_port,
                              const uint8_t *payload, uint16_t len)
{
    uint32_t sum = 0;
    uint16_t udp_len = (uint16_t)(8 + len);
    uint16_t i;
    uint16_t csum;

    /* Pseudo-header: src_ip, dst_ip, proto=17, udp_len (all in host-order 16-bit halves). */
    sum += (src_ip >> 16) & 0xFFFFU;
    sum += src_ip & 0xFFFFU;
    sum += (dst_ip >> 16) & 0xFFFFU;
    sum += dst_ip & 0xFFFFU;
    sum += 17U;
    sum += udp_len;

    /* UDP header: src_port, dst_port, udp_len, csum=0. */
    sum += src_port;
    sum += dst_port;
    sum += udp_len;

    for (i = 0; i + 1 < len; i += 2)
        sum += ((uint32_t)payload[i] << 8) | (uint32_t)payload[i + 1];
    if (len & 1)
        sum += (uint32_t)payload[len - 1] << 8;

    while (sum >> 16)
        sum = (sum & 0xFFFFU) + (sum >> 16);

    csum = (uint16_t)(~sum & 0xFFFFU);
    if (csum == 0)
        csum = 0xFFFFU;
    /* Return in network byte order (big-endian on little-endian MIPS/x86). */
    return (uint16_t)(((csum & 0xFFU) << 8) | ((csum >> 8) & 0xFFU));
}

int ms_dhcp_acquire(const ms_dhcp_io_t *io, ms_dhcp_lease_t *out)
{
    uint8_t tx[MS_DHCP_MIN_PACKET];
    uint8_t rx[MS_DHCP_MAX_PACKET];
    ms_dhcp_reply_t offer;
    ms_dhcp_reply_t reply;
    int got_offer = 0;
    int attempt;
    unsigned int waited;

    if (io == NULL || out == NULL || io->send_bcast == NULL || io->poll_rx == NULL || io->delay_ms == NULL)
        return -1;

    if (io->link_up != NULL) {
        for (waited = 0; waited < 4000 && !io->link_up(io->ctx); waited += 50)
            io->delay_ms(io->ctx, 50);
        if (!io->link_up(io->ctx))
            return -1;
    }

    if (ms_dhcp_build_discover(tx, sizeof(tx), io->mac, io->xid) < 0)
        return -1;

    /* Up to 3 DISCOVER attempts (~3 s total if no router answers). */
    for (attempt = 0; attempt < 3 && !got_offer; attempt++) {
        if (io->send_bcast(io->ctx, tx, sizeof(tx)) < 0)
            return -1;
        for (waited = 0; waited < 1000; waited += 10) {
            uint32_t src_ip = 0;
            int rlen = io->poll_rx(io->ctx, rx, sizeof(rx), &src_ip);
            if (rlen > 0 &&
                ms_dhcp_parse_reply(rx, (size_t)rlen, io->mac, io->xid, src_ip, &reply) == 0 &&
                reply.msg_type == MS_DHCP_OFFER) {
                offer = reply;
                got_offer = 1;
                break;
            }
            io->delay_ms(io->ctx, 10);
        }
    }

    if (!got_offer)
        return -1;

    if (ms_dhcp_build_request(tx, sizeof(tx), io->mac, io->xid, offer.yiaddr, offer.server_id) < 0)
        return -1;

    /* Up to 2 REQUEST attempts (~2 s total). */
    for (attempt = 0; attempt < 2; attempt++) {
        if (io->send_bcast(io->ctx, tx, sizeof(tx)) < 0)
            return -1;
        for (waited = 0; waited < 1000; waited += 10) {
            uint32_t src_ip = 0;
            int rlen = io->poll_rx(io->ctx, rx, sizeof(rx), &src_ip);
            if (rlen > 0 &&
                ms_dhcp_parse_reply(rx, (size_t)rlen, io->mac, io->xid, src_ip, &reply) == 0) {
                if (reply.msg_type == MS_DHCP_ACK) {
                    out->ip = reply.yiaddr;
                    out->netmask = reply.netmask;
                    out->gateway = reply.gateway ? reply.gateway : offer.gateway;
                    return 0;
                }
                if (reply.msg_type == MS_DHCP_NAK)
                    return -1;
            }
            io->delay_ms(io->ctx, 10);
        }
    }

    return -1;
}
