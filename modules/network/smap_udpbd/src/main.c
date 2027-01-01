#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <iomanX.h>
#include <loadcore.h>
#include <smapregs.h>
#include <thbase.h>
#include <irx.h>
#include <sysclib.h>

#include "main.h"
#include "xfer.h"
#include "ministack.h"
#include "ministack_dhcp.h"
#include "mstack_xchg.h"
#include "udpbd.h"

extern volatile int g_smap_defer_udpbd;
int smap_is_ready(void);

// Last SDK 3.1.0 has INET family version "2.26.0"
// SMAP module is the same as "2.25.0"
IRX_ID(MODNAME, 0x2, 0x1A);

//While the header of the export table is small, the large size of the export table (as a whole) places it in data instead of sdata.
extern struct irx_export_table _exp_smap __attribute__((section("data")));

static uint32_t udpbd_netmask = 0xFFFFFF00U;
static uint32_t udpbd_gateway = 0;
static uint8_t udpbd_dhcp_state = MSTACK_NET_STATIC;

static struct
{
    udp_packet_t h;
    uint8_t more[MS_DHCP_MIN_PACKET];
} __attribute__((aligned(64))) udpbd_dhcp_tx;

static uint8_t udpbd_dhcp_rx[MS_DHCP_MAX_PACKET + 8] __attribute__((aligned(64)));
static volatile int udpbd_dhcp_got;
static volatile uint16_t udpbd_dhcp_len;
static volatile uint32_t udpbd_dhcp_src;

static int udpbd_dhcp_rx_handler(udp_socket_t *socket, uint16_t pointer, void *arg)
{
    USE_SMAP_REGS;
    uint32_t w0, w1, w_udp;
    uint16_t udplen, len, words, i;
    uint32_t *dst = (uint32_t *)udpbd_dhcp_rx;

    (void)socket;
    (void)arg;
    if (udpbd_dhcp_got)
        return -1;

    /* IP src is at frame offset 26..29 (straddling words 24 and 28). */
    SMAP_REG16(SMAP_R_RXFIFO_RD_PTR) = pointer + 24;
    w0 = SMAP_REG32(SMAP_R_RXFIFO_DATA);
    w1 = SMAP_REG32(SMAP_R_RXFIFO_DATA);
    /* UDP length is at frame offset 38..39 (upper half of word 36). */
    SMAP_REG16(SMAP_R_RXFIFO_RD_PTR) = pointer + 36;
    w_udp = SMAP_REG32(SMAP_R_RXFIFO_DATA);
    udplen = ntohs((uint16_t)(w_udp >> 16));
    if (udplen < sizeof(udp_header_t))
        return -1;
    len = udplen - sizeof(udp_header_t);
    if (len > MS_DHCP_MAX_PACKET)
        len = MS_DHCP_MAX_PACKET;

    /* Payload starts at frame offset 42; read from word 40 so payload lands at udpbd_dhcp_rx + 2. */
    words = (uint16_t)((2 + len + 3) >> 2);
    SMAP_REG16(SMAP_R_RXFIFO_RD_PTR) = pointer + 40;
    for (i = 0; i < words; i++)
        dst[i] = SMAP_REG32(SMAP_R_RXFIFO_DATA);

    udpbd_dhcp_src = (((w0 >> 16) & 0xFFU) << 24) |
                     (((w0 >> 24) & 0xFFU) << 16) |
                     ((w1 & 0xFFU) << 8) |
                     ((w1 >> 8) & 0xFFU);
    udpbd_dhcp_len = len;
    udpbd_dhcp_got = 1;
    return 0;
}

static int udpbd_dhcp_link_up(void *ctx)
{
    (void)ctx;
    return smap_is_ready();
}

static int udpbd_dhcp_send_bcast(void *ctx, const uint8_t *payload, uint16_t len)
{
    (void)ctx;
    if (len > MS_DHCP_MIN_PACKET)
        return -1;
    udp_packet_init(&udpbd_dhcp_tx.h, 0xFFFFFFFFU, MS_DHCP_SERVER_PORT);
    udpbd_dhcp_tx.h.udp.port_src = htons(MS_DHCP_CLIENT_PORT);
    udpbd_dhcp_tx.h.udp.len = htons((uint16_t)(sizeof(udp_header_t) + len));
    udpbd_dhcp_tx.h.udp.csum = ms_dhcp_udp_checksum(0, 0xFFFFFFFFU, MS_DHCP_CLIENT_PORT, MS_DHCP_SERVER_PORT, payload, len);
    memcpy((uint8_t *)&udpbd_dhcp_tx + offsetof(udp_packet_t, align), payload, len);
    return ip_packet_send_ll((ip_packet_t *)&udpbd_dhcp_tx.h, (uint16_t)(sizeof(udp_header_t) + len), NULL, 0);
}

static int udpbd_dhcp_poll_rx(void *ctx, uint8_t *buf, uint16_t cap, uint32_t *src_ip)
{
    uint16_t len;

    (void)ctx;
    if (!udpbd_dhcp_got)
        return 0;
    len = udpbd_dhcp_len;
    if (len > cap)
        len = cap;
    memcpy(buf, udpbd_dhcp_rx + 2, len);
    if (src_ip != NULL)
        *src_ip = udpbd_dhcp_src;
    udpbd_dhcp_got = 0;
    return (int)len;
}

static void udpbd_dhcp_delay_ms(void *ctx, unsigned int ms)
{
    (void)ctx;
    DelayThread((int)(ms * 1000U));
}

static int udpbd_mstack_devctl(iomanX_iop_file_t *f, const char *name, int cmd, void *arg, unsigned int arglen, void *buf, unsigned int buflen)
{
    uint32_t ip = ms_ip_get_ip();
    uint8_t *out = (uint8_t *)buf;

    (void)f;
    (void)name;
    (void)arg;
    (void)arglen;
    if (cmd == MSTACK_DEVCTL_GET_IP) {
        if (out == NULL || buflen < 4)
            return -EINVAL;
        out[0] = ip >> 24;
        out[1] = ip >> 16;
        out[2] = ip >> 8;
        out[3] = ip;
        return 4;
    }
    if (cmd == MSTACK_DEVCTL_GET_NET) {
        if (out == NULL || buflen < 16)
            return -EINVAL;
        out[0] = ip >> 24;
        out[1] = ip >> 16;
        out[2] = ip >> 8;
        out[3] = ip;
        out[4] = udpbd_netmask >> 24;
        out[5] = udpbd_netmask >> 16;
        out[6] = udpbd_netmask >> 8;
        out[7] = udpbd_netmask;
        out[8] = udpbd_gateway >> 24;
        out[9] = udpbd_gateway >> 16;
        out[10] = udpbd_gateway >> 8;
        out[11] = udpbd_gateway;
        out[12] = udpbd_dhcp_state;
        out[13] = 0;
        out[14] = 0;
        out[15] = 0;
        return 16;
    }
    return -EINVAL;
}

static int udpbd_mstack_ok(iomanX_iop_device_t *d)
{
    (void)d;
    return 0;
}

static int udpbd_mstack_unsupported(void)
{
    return -EIO;
}

static iomanX_iop_device_ops_t udpbd_mstack_ops = {
    (void *)udpbd_mstack_ok,
    (void *)udpbd_mstack_ok,
    (void *)udpbd_mstack_unsupported,
    (void *)udpbd_mstack_unsupported,
    (void *)udpbd_mstack_unsupported,
    (void *)udpbd_mstack_unsupported,
    (void *)udpbd_mstack_unsupported,
    (void *)udpbd_mstack_unsupported,
    (void *)udpbd_mstack_unsupported,
    (void *)udpbd_mstack_unsupported,
    (void *)udpbd_mstack_unsupported,
    (void *)udpbd_mstack_unsupported,
    (void *)udpbd_mstack_unsupported,
    (void *)udpbd_mstack_unsupported,
    (void *)udpbd_mstack_unsupported,
    (void *)udpbd_mstack_unsupported,
    (void *)udpbd_mstack_unsupported,
    (void *)udpbd_mstack_unsupported,
    (void *)udpbd_mstack_unsupported,
    (void *)udpbd_mstack_unsupported,
    (void *)udpbd_mstack_unsupported,
    (void *)udpbd_mstack_unsupported,
    (void *)udpbd_mstack_unsupported,
    (void *)udpbd_mstack_devctl,
    (void *)udpbd_mstack_unsupported,
    (void *)udpbd_mstack_unsupported,
    (void *)udpbd_mstack_unsupported};

static iomanX_iop_device_t udpbd_mstack_device = {
    "mstack",
    IOP_DT_FS | IOP_DT_FSEXT,
    1,
    "udpbd ministack info",
    &udpbd_mstack_ops};

static void run_udpbd_dhcp(uint32_t fallback_ip)
{
    udp_socket_t *sock;
    ms_dhcp_io_t io;
    ms_dhcp_lease_t lease;
    iop_sys_clock_t clk;

    ms_ip_set_ip(0);
    udpbd_dhcp_got = 0;
    sock = udp_bind(htons(MS_DHCP_CLIENT_PORT), udpbd_dhcp_rx_handler, NULL);
    if (sock == NULL) {
        ms_ip_set_ip(fallback_ip);
        udpbd_dhcp_state = MSTACK_NET_DHCP_FALLBACK;
        return;
    }

    memset(&io, 0, sizeof(io));
    SMAPGetMACAddress(io.mac);
    GetSystemTime(&clk);
    io.xid = clk.lo ^ (((uint32_t)io.mac[2] << 24) | ((uint32_t)io.mac[3] << 16) |
                       ((uint32_t)io.mac[4] << 8) | (uint32_t)io.mac[5]);
    if (io.xid == 0)
        io.xid = 0x50533202U;
    io.link_up = udpbd_dhcp_link_up;
    io.send_bcast = udpbd_dhcp_send_bcast;
    io.poll_rx = udpbd_dhcp_poll_rx;
    io.delay_ms = udpbd_dhcp_delay_ms;

    if (ms_dhcp_acquire(&io, &lease) == 0) {
        ms_ip_set_ip(lease.ip);
        udpbd_netmask = lease.netmask;
        udpbd_gateway = lease.gateway;
        udpbd_dhcp_state = MSTACK_NET_DHCP_OK;
    } else {
        ms_ip_set_ip(fallback_ip);
        udpbd_dhcp_state = MSTACK_NET_DHCP_FALLBACK;
    }

    udp_unbind(sock);
}

uint32_t parse_ip(const char *sIP)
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
    int result;
    int i;
    int use_dhcp = 0;

    if (RegisterLibraryEntries(&_exp_smap) != 0) {
        M_DEBUG("smap: module already loaded\n");
        return MODULE_NO_RESIDENT_END;
    }

    // Set our IP BEFORE smap_init(). This ordering is load-bearing, not style: smap_init() spawns the
    // interrupt handler thread, which runs udpbd_init() -> udpbd_send_info() -- i.e. it TRANSMITS. Parse
    // ip= after that and the first INFO broadcast goes out sourced from ministack.c's compiled-in
    // default (192.168.1.10), so the server answers the address it saw in recvfrom() and the reply is
    // delivered to nobody. When dhcp=1 is passed (menu only), defer udpbd_init() until DHCP completes.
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

    g_smap_defer_udpbd = use_dhcp;

    // NOW bring up the adapter. Everything that transmits hangs off this call, so by the time the
    // first udpbd_send_info() goes out, ip_addr is already ours.
    if ((result = smap_init(argc, argv)) < 0) {
        M_DEBUG("smap: smap_init -> %d\n", result);
        ReleaseLibraryEntries(&_exp_smap);
        return MODULE_NO_RESIDENT_END;
    }

    if (use_dhcp) {
        run_udpbd_dhcp(ms_ip_get_ip());
        DelDrv(udpbd_mstack_device.name);
        AddDrv(&udpbd_mstack_device);
#ifndef NO_BDM
        udpbd_init();
#endif
    }

    return MODULE_RESIDENT_END;
}
