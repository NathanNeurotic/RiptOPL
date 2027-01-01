/*
 * Host test for modules/network/udpfs_shared/src/ministack_dhcp.c.
 * Covers DISCOVER/REQUEST construction, UDP checksum, OFFER/ACK/NAK parsing,
 * foreign transaction IDs, wrong MACs, truncated options, and no-answer timeout.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../src/ministack_dhcp.c"

static const uint8_t TEST_MAC[6] = {0x00, 0x04, 0x1F, 0x12, 0x34, 0x56};
static const uint32_t TEST_XID = 0x1A2B3C4DU;

static size_t build_server_reply(uint8_t *buf, uint8_t msg_type, uint32_t xid, const uint8_t mac[6],
                                 uint32_t yiaddr, uint32_t server_id, uint32_t netmask, uint32_t gateway)
{
    size_t pos = 240;

    memset(buf, 0, MS_DHCP_MIN_PACKET);
    buf[0] = 2; /* BOOTREPLY */
    buf[1] = 1; /* Ethernet */
    buf[2] = 6;
    put_be32(buf + 4, xid);
    put_be32(buf + 16, yiaddr);
    memcpy(buf + 28, mac, 6);
    buf[236] = 99;
    buf[237] = 130;
    buf[238] = 83;
    buf[239] = 99;

    buf[pos++] = 53;
    buf[pos++] = 1;
    buf[pos++] = msg_type;

    if (server_id) {
        buf[pos++] = 54;
        buf[pos++] = 4;
        put_be32(buf + pos, server_id);
        pos += 4;
    }
    if (netmask) {
        buf[pos++] = 1;
        buf[pos++] = 4;
        put_be32(buf + pos, netmask);
        pos += 4;
    }
    if (gateway) {
        buf[pos++] = 3;
        buf[pos++] = 4;
        put_be32(buf + pos, gateway);
        pos += 4;
    }
    buf[pos++] = 255;
    return MS_DHCP_MIN_PACKET;
}

typedef struct
{
    uint8_t pkts[4][MS_DHCP_MAX_PACKET];
    int lens[4];
    uint32_t srcs[4];
    int deliver_on_send[4];
    int count;
    int next_rx;
    int sends;
    int link_ready_after;
    int link_polls;
    unsigned int total_ms;
    uint8_t last_tx[MS_DHCP_MIN_PACKET];
} mock_net_t;

static int mock_link_up(void *ctx)
{
    mock_net_t *m = (mock_net_t *)ctx;
    m->link_polls++;
    return m->link_polls >= m->link_ready_after;
}

static int mock_send(void *ctx, const uint8_t *payload, uint16_t len)
{
    mock_net_t *m = (mock_net_t *)ctx;
    assert(len == MS_DHCP_MIN_PACKET);
    memcpy(m->last_tx, payload, len);
    m->sends++;
    return 0;
}

static int mock_poll(void *ctx, uint8_t *buf, uint16_t cap, uint32_t *src_ip)
{
    mock_net_t *m = (mock_net_t *)ctx;
    if (m->next_rx < m->count && m->deliver_on_send[m->next_rx] <= m->sends) {
        int i = m->next_rx++;
        int n = m->lens[i] > cap ? cap : m->lens[i];
        memcpy(buf, m->pkts[i], (size_t)n);
        *src_ip = m->srcs[i];
        return n;
    }
    return 0;
}

static void mock_delay(void *ctx, unsigned int ms)
{
    mock_net_t *m = (mock_net_t *)ctx;
    m->total_ms += ms;
}

static void test_build_and_checksum(void)
{
    uint8_t buf[MS_DHCP_MIN_PACKET];
    uint16_t csum;
    uint32_t verify = 0;
    size_t i;

    assert(ms_dhcp_build_discover(buf, sizeof(buf), TEST_MAC, TEST_XID) == MS_DHCP_MIN_PACKET);
    assert(buf[0] == 1 && buf[1] == 1 && buf[2] == 6);
    assert(get_be32(buf + 4) == TEST_XID);
    assert(buf[10] == 0x80 && buf[11] == 0x00); /* broadcast flag */
    assert(memcmp(buf + 28, TEST_MAC, 6) == 0);
    assert(buf[240] == 53 && buf[241] == 1 && buf[242] == MS_DHCP_DISCOVER);

    /* Verify RFC 768 checksum folds back to 0xFFFF with the returned big-endian checksum included. */
    csum = ms_dhcp_udp_checksum(0x00000000U, 0xFFFFFFFFU, 68, 67, buf, sizeof(buf));
    assert(csum != 0);
    verify += 0xFFFFU + 0xFFFFU + 17U + (8U + sizeof(buf));
    verify += 68U + 67U + (8U + sizeof(buf));
    verify += ((uint32_t)(csum & 0xFFU) << 8) | ((csum >> 8) & 0xFFU);
    for (i = 0; i < sizeof(buf); i += 2)
        verify += ((uint32_t)buf[i] << 8) | (uint32_t)buf[i + 1];
    while (verify >> 16)
        verify = (verify & 0xFFFFU) + (verify >> 16);
    assert(verify == 0xFFFFU);

    assert(ms_dhcp_build_request(buf, sizeof(buf), TEST_MAC, TEST_XID, 0xC0A80014U, 0xC0A80001U) == MS_DHCP_MIN_PACKET);
    assert(buf[240] == 53 && buf[242] == MS_DHCP_REQUEST);
    assert(buf[243] == 50 && buf[244] == 4 && get_be32(buf + 245) == 0xC0A80014U);
    assert(buf[249] == 54 && buf[250] == 4 && get_be32(buf + 251) == 0xC0A80001U);

    /* Reject zero requested IP and tiny buffers. */
    assert(ms_dhcp_build_request(buf, sizeof(buf), TEST_MAC, TEST_XID, 0, 0xC0A80001U) < 0);
    assert(ms_dhcp_build_discover(buf, 100, TEST_MAC, TEST_XID) < 0);
}

static void test_parse_filters(void)
{
    uint8_t pkt[MS_DHCP_MIN_PACKET];
    uint8_t other_mac[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    ms_dhcp_reply_t r;

    /* Valid OFFER without option 54 falls back to src_ip and default /24 mask. */
    build_server_reply(pkt, MS_DHCP_OFFER, TEST_XID, TEST_MAC, 0xC0A80014U, 0, 0, 0xC0A80001U);
    assert(ms_dhcp_parse_reply(pkt, sizeof(pkt), TEST_MAC, TEST_XID, 0xC0A80001U, &r) == 0);
    assert(r.msg_type == MS_DHCP_OFFER);
    assert(r.yiaddr == 0xC0A80014U);
    assert(r.server_id == 0xC0A80001U);
    assert(r.netmask == 0xFFFFFF00U);
    assert(r.gateway == 0xC0A80001U);

    /* Foreign transaction ID rejected. */
    build_server_reply(pkt, MS_DHCP_OFFER, TEST_XID ^ 1U, TEST_MAC, 0xC0A80014U, 0xC0A80001U, 0xFFFFFF00U, 0xC0A80001U);
    assert(ms_dhcp_parse_reply(pkt, sizeof(pkt), TEST_MAC, TEST_XID, 0xC0A80001U, &r) < 0);

    /* Wrong MAC rejected. */
    build_server_reply(pkt, MS_DHCP_OFFER, TEST_XID, other_mac, 0xC0A80014U, 0xC0A80001U, 0xFFFFFF00U, 0xC0A80001U);
    assert(ms_dhcp_parse_reply(pkt, sizeof(pkt), TEST_MAC, TEST_XID, 0xC0A80001U, &r) < 0);

    /* Zero yiaddr rejected for OFFER/ACK, allowed for NAK. */
    build_server_reply(pkt, MS_DHCP_ACK, TEST_XID, TEST_MAC, 0, 0xC0A80001U, 0, 0);
    assert(ms_dhcp_parse_reply(pkt, sizeof(pkt), TEST_MAC, TEST_XID, 0xC0A80001U, &r) < 0);
    build_server_reply(pkt, MS_DHCP_NAK, TEST_XID, TEST_MAC, 0, 0xC0A80001U, 0, 0);
    assert(ms_dhcp_parse_reply(pkt, sizeof(pkt), TEST_MAC, TEST_XID, 0xC0A80001U, &r) == 0);
    assert(r.msg_type == MS_DHCP_NAK);

    /* Truncated option rejected. */
    build_server_reply(pkt, MS_DHCP_OFFER, TEST_XID, TEST_MAC, 0xC0A80014U, 0xC0A80001U, 0, 0);
    pkt[240] = 54;
    pkt[241] = 200;
    assert(ms_dhcp_parse_reply(pkt, 250, TEST_MAC, TEST_XID, 0xC0A80001U, &r) < 0);
}

static void test_acquire_offer_ack_ignores_foreign_xid(void)
{
    mock_net_t net;
    ms_dhcp_io_t io;
    ms_dhcp_lease_t lease;

    memset(&net, 0, sizeof(net));
    net.link_ready_after = 3;
    /* Packet 0: foreign XID (must be ignored). */
    net.lens[0] = (int)build_server_reply(net.pkts[0], MS_DHCP_OFFER, TEST_XID + 99, TEST_MAC,
                                          0x0A000005U, 0x0A000001U, 0xFF000000U, 0x0A000001U);
    net.srcs[0] = 0x0A000001U;
    net.deliver_on_send[0] = 1;
    /* Packet 1: real OFFER for our XID. */
    net.lens[1] = (int)build_server_reply(net.pkts[1], MS_DHCP_OFFER, TEST_XID, TEST_MAC,
                                          0xC0A8002AU, 0xC0A80001U, 0xFFFFFF00U, 0xC0A80001U);
    net.srcs[1] = 0xC0A80001U;
    net.deliver_on_send[1] = 1;
    /* Packet 2: real ACK after REQUEST (send #2). */
    net.lens[2] = (int)build_server_reply(net.pkts[2], MS_DHCP_ACK, TEST_XID, TEST_MAC,
                                          0xC0A8002AU, 0xC0A80001U, 0xFFFFFF00U, 0xC0A80001U);
    net.srcs[2] = 0xC0A80001U;
    net.deliver_on_send[2] = 2;
    net.count = 3;

    memset(&io, 0, sizeof(io));
    memcpy(io.mac, TEST_MAC, 6);
    io.xid = TEST_XID;
    io.link_up = mock_link_up;
    io.send_bcast = mock_send;
    io.poll_rx = mock_poll;
    io.delay_ms = mock_delay;
    io.ctx = &net;

    assert(ms_dhcp_acquire(&io, &lease) == 0);
    assert(lease.ip == 0xC0A8002AU);
    assert(lease.netmask == 0xFFFFFF00U);
    assert(lease.gateway == 0xC0A80001U);
    assert(net.sends == 2);
}

static void test_acquire_nak_fails(void)
{
    mock_net_t net;
    ms_dhcp_io_t io;
    ms_dhcp_lease_t lease;

    memset(&net, 0, sizeof(net));
    net.lens[0] = (int)build_server_reply(net.pkts[0], MS_DHCP_OFFER, TEST_XID, TEST_MAC,
                                          0xC0A8002AU, 0xC0A80001U, 0xFFFFFF00U, 0xC0A80001U);
    net.srcs[0] = 0xC0A80001U;
    net.deliver_on_send[0] = 1;
    net.lens[1] = (int)build_server_reply(net.pkts[1], MS_DHCP_NAK, TEST_XID, TEST_MAC,
                                          0, 0xC0A80001U, 0, 0);
    net.srcs[1] = 0xC0A80001U;
    net.deliver_on_send[1] = 2;
    net.count = 2;

    memset(&io, 0, sizeof(io));
    memcpy(io.mac, TEST_MAC, 6);
    io.xid = TEST_XID;
    io.send_bcast = mock_send;
    io.poll_rx = mock_poll;
    io.delay_ms = mock_delay;
    io.ctx = &net;

    assert(ms_dhcp_acquire(&io, &lease) < 0);
    assert(net.sends == 2);
}

static void test_acquire_timeout_fails(void)
{
    mock_net_t net;
    ms_dhcp_io_t io;
    ms_dhcp_lease_t lease;

    memset(&net, 0, sizeof(net));
    memset(&io, 0, sizeof(io));
    memcpy(io.mac, TEST_MAC, 6);
    io.xid = TEST_XID;
    io.send_bcast = mock_send;
    io.poll_rx = mock_poll;
    io.delay_ms = mock_delay;
    io.ctx = &net;

    assert(ms_dhcp_acquire(&io, &lease) < 0);
    assert(net.sends == 3);
    assert(net.total_ms >= 3000);
}

int main(void)
{
    test_build_and_checksum();
    test_parse_filters();
    test_acquire_offer_ack_ignores_foreign_xid();
    test_acquire_nak_fails();
    test_acquire_timeout_fails();
    puts("PASS: ministack_dhcp");
    return 0;
}
