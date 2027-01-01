#include <stddef.h>
#include <stdio.h>
#include <loadcore.h>
#include <irx.h>
#include <sysclib.h>
#include <thbase.h>

#include "main.h"
#include "smap.h"
#include "ministack_eth.h"
#include "ministack_ip.h"
#include "ministack_udp.h"
#include "ministack_dhcp.h"
#include "mstack_xchg.h"
#include "udptty.h"

int mstack_xchg_init(void); /* ministack_xchg.c: the mstack: UDP exchange device */

IRX_ID(MODNAME, 0x1, 0x0);

extern struct irx_export_table _exp_mstack;

static struct
{
    udp_packet_t h;
    uint8_t more[MS_DHCP_MIN_PACKET];
} __attribute__((aligned(64))) dhcp_tx;

static uint8_t dhcp_rx[MS_DHCP_MAX_PACKET + 8] __attribute__((aligned(64)));
static volatile int dhcp_rx_got;
static volatile uint16_t dhcp_rx_len;
static volatile uint32_t dhcp_rx_src;

static int dhcp_rx_handler(udp_socket_t *socket, void *arg, const uint8_t *hdr, uint16_t hdr_len)
{
    const udp_packet_t *pkt = (const udp_packet_t *)hdr;
    uint16_t udplen, len;

    (void)socket;
    (void)arg;
    if (dhcp_rx_got || hdr_len < sizeof(udp_packet_t))
        return -1;
    udplen = ntohs(pkt->udp.len);
    if (udplen < sizeof(udp_header_t) || ntohs(pkt->ip.len) < sizeof(ip_header_t) ||
        udplen > ntohs(pkt->ip.len) - sizeof(ip_header_t))
        return -1;
    len = udplen - sizeof(udp_header_t);
    if (len > MS_DHCP_MAX_PACKET)
        len = MS_DHCP_MAX_PACKET;

    smap_fifo_read(40, dhcp_rx, (2 + len + 3) & ~3);
    dhcp_rx_src = ((uint32_t)pkt->ip.addr_src.addr[0] << 24) |
                  ((uint32_t)pkt->ip.addr_src.addr[1] << 16) |
                  ((uint32_t)pkt->ip.addr_src.addr[2] << 8) |
                  (uint32_t)pkt->ip.addr_src.addr[3];
    dhcp_rx_len = len;
    dhcp_rx_got = 1;
    return 0;
}

static int dhcp_link_up(void *ctx)
{
    uint8_t up = 0, mode = 0;

    (void)ctx;
    smap_get_link_status(&up, &mode);
    return up != 0;
}

static int dhcp_send_bcast(void *ctx, const uint8_t *payload, uint16_t len)
{
    (void)ctx;
    if (len > MS_DHCP_MIN_PACKET)
        return -1;
    udp_packet_init(&dhcp_tx.h, 0xFFFFFFFFU, MS_DHCP_SERVER_PORT);
    dhcp_tx.h.udp.port_src = htons(MS_DHCP_CLIENT_PORT);
    dhcp_tx.h.udp.len = htons((uint16_t)(sizeof(udp_header_t) + len));
    dhcp_tx.h.udp.csum = ms_dhcp_udp_checksum(0, 0xFFFFFFFFU, MS_DHCP_CLIENT_PORT, MS_DHCP_SERVER_PORT, payload, len);
    memcpy((uint8_t *)&dhcp_tx + offsetof(udp_packet_t, align), payload, len);
    return ip_packet_send_ll((ip_packet_t *)&dhcp_tx.h, (uint16_t)(sizeof(udp_header_t) + len), NULL, 0);
}

static int dhcp_poll_rx(void *ctx, uint8_t *buf, uint16_t cap, uint32_t *src_ip)
{
    uint16_t len;

    (void)ctx;
    if (!dhcp_rx_got)
        return 0;
    len = dhcp_rx_len;
    if (len > cap)
        len = cap;
    memcpy(buf, dhcp_rx + 2, len);
    if (src_ip != NULL)
        *src_ip = dhcp_rx_src;
    dhcp_rx_got = 0;
    return (int)len;
}

static void dhcp_delay_ms(void *ctx, unsigned int ms)
{
    (void)ctx;
    DelayThread((int)(ms * 1000U));
}

static void run_menu_dhcp(uint32_t fallback_ip)
{
    udp_socket_t *sock;
    ms_dhcp_io_t io;
    ms_dhcp_lease_t lease;
    iop_sys_clock_t clk;

    ms_ip_set_ip(0);
    dhcp_rx_got = 0;
    sock = udp_bind(MS_DHCP_CLIENT_PORT, dhcp_rx_handler, NULL);
    if (sock == NULL) {
        ms_ip_set_ip(fallback_ip);
        mstack_set_net_info(0, 0, MSTACK_NET_DHCP_FALLBACK);
        return;
    }

    memset(&io, 0, sizeof(io));
    SMAPGetMACAddress(io.mac);
    GetSystemTime(&clk);
    io.xid = clk.lo ^ (((uint32_t)io.mac[2] << 24) | ((uint32_t)io.mac[3] << 16) |
                       ((uint32_t)io.mac[4] << 8) | (uint32_t)io.mac[5]);
    if (io.xid == 0)
        io.xid = 0x50533201U;
    io.link_up = dhcp_link_up;
    io.send_bcast = dhcp_send_bcast;
    io.poll_rx = dhcp_poll_rx;
    io.delay_ms = dhcp_delay_ms;

    if (ms_dhcp_acquire(&io, &lease) == 0) {
        ms_ip_set_ip(lease.ip);
        mstack_set_net_info(lease.netmask, lease.gateway, MSTACK_NET_DHCP_OK);
    } else {
        ms_ip_set_ip(fallback_ip);
        mstack_set_net_info(0, 0, MSTACK_NET_DHCP_FALLBACK);
    }

    udp_unbind(sock);
}

static uint32_t parse_ip(const char *sIP)
{
    int cp = 0;
    uint32_t part[4] = {0, 0, 0, 0};

    while (*sIP != 0) {
        if (*sIP == '.') {
            cp++;
            if (cp >= 4)
                return 0; // Too many dots
        } else if (*sIP >= '0' && *sIP <= '9') {
            part[cp] = (part[cp] * 10) + (*sIP - '0');
            if (part[cp] > 255)
                return 0; // Too big number
        } else {
            return 0; // Invalid character
        }
        sIP++;
    }

    if (cp != 3)
        return 0; // Too little dots

    return IP_ADDR((uint8_t)part[0], (uint8_t)part[1], (uint8_t)part[2], (uint8_t)part[3]);
}

int _start(int argc, char *argv[])
{
    int i;
    int use_dhcp = 0;

    /* Register RX callback with the smap driver, pre-reading 44 bytes (ETH+IP+UDP + app hdr) */
    smap_register_rx_callback(handle_rx_eth, 44);

    /* Parse command line IP address and optional dhcp=1 (menu only; LaunchStation and games pass ip= alone). */
    for (i = 1; i < argc; i++) {
        M_DEBUG("argv[%d] = %s\n", i, argv[i]);
        if (!strncmp(argv[i], "ip=", 3)) {
            uint32_t ip = parse_ip(&argv[i][3]);
            if (ip != 0)
                ms_ip_set_ip(ip);
        } else if (!strncmp(argv[i], "dhcp=1", 6)) {
            use_dhcp = 1;
        }
    }

    if (use_dhcp)
        run_menu_dhcp(ms_ip_get_ip());

    /* Online play: tell the adapter's driver which address is this stack's, so it can sort the
       received frames between it and the game's own stack. */
    smap_set_host_ip(ms_ip_get_ip());

#ifdef UDPTTY
    udptty_init();
#endif

    if (RegisterLibraryEntries(&_exp_mstack) != 0) {
        M_DEBUG("module already loaded\n");
        return MODULE_NO_RESIDENT_END;
    }

    /* Only once resident: a second load's memory is freed, and "mstack" must not point into it. */
    mstack_xchg_init();

    return MODULE_RESIDENT_END;
}
