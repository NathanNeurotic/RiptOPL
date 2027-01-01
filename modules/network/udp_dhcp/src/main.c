/*
 * Asks the router for the PS2's address (DHCP), hands the answer to the EE and leaves again.
 *
 * The UDPFS and UDPBD drivers get their address as an ip= argument. They are loaded in games too, where a DHCP
 * client would only cost memory, so RiptOPL loads this module before them, in the menu, when the address is to
 * come from the router. It brings the source of udpfs_smap along and not the driver itself: that one cannot be
 * unloaded, and UDPBD has one of its own.
 *
 * argv[1] = the address in the EE's memory, in hex, where the dhcp_lease_t goes. Nothing is written there
 * without an answer.
 */
#include <kerr.h>
#include <sifman.h>

#include "dhcp.h"

#include "../../udpfs_smap/src/smap.c"
#include "../../udpfs_smap/src/xfer.c"

IRX_ID("udp_dhcp", 1, 0);

static uint8_t rx_frame[DHCP_FRAME_MAX] __attribute__((aligned(4)));
static volatile int rx_len; /* 0: rx_frame is free */

/* A frame has come in (the driver's thread). One for UDP port 68 is kept until dhcp_receive() fetches it. */
static int on_frame(uint16_t len, const uint8_t *hdr, uint16_t hdr_len)
{
    if (rx_len == 0 && len <= sizeof(rx_frame) && hdr[36] == 0 && hdr[37] == 68) {
        smap_fifo_read(0, rx_frame, len);
        rx_len = len;
    }
    return -1; /* the driver goes on to the next one */
}

int dhcp_receive(uint8_t *frame)
{
    int len;

    DelayThread(10000);
    len = rx_len;
    memcpy(frame, rx_frame, len);
    rx_len = 0;
    return len;
}

void dhcp_send(const uint8_t *frame, int len)
{
    smap_transmit((void *)frame, len, NULL, 0);
}

/* Undoes smap_init(): nothing may point into this module once it is gone. */
static void smap_stop(void)
{
    int i;

    SmapDriverData.NetDevStopFlag = 1;                 /* the driver's thread stops waiting for the link, */
    DeleteEventFlag(SmapDriverData.Dev9IntrEventFlag); /* and ends */
    while (DeleteThread(SmapDriverData.IntrHandlerThreadID) == KE_NOT_DORMANT)
        DelayThread(10000);

    dev9IntrDisable(DEV9_SMAP_ALL_INTR_MASK);
    for (i = 2; i < 7; i++)
        dev9RegisterIntrCb(i, NULL);
    dev9RegisterPreDmaCb(1, NULL);
    dev9RegisterPostDmaCb(1, NULL);
    DeleteSema(tx_sema);
}

int _start(int argc, char *argv[])
{
    static dhcp_lease_t lease __attribute__((aligned(16)));
    iop_sys_clock_t now;
    SifDmaTransfer_t dma;
    uint8_t mac[6];
    int i, state;

    SmapDriverData.EnableLinkCheckTimer = 1; /* no alarm from the driver: it would outlive this module */
    if (argc < 2 || smap_init(0, NULL) < 0)
        return MODULE_NO_RESIDENT_END;
    SMAPGetMACAddress(mac);
    smap_register_rx_callback(on_frame, 44);

    /* The driver looks for the cable's link 3 seconds after its start, and once more after another 3. */
    for (i = 0; i < 800 && !SmapDriverData.SmapIsInitialized; i++)
        DelayThread(10000);
    GetSystemTime(&now); /* the number of this request: another one at every start */
    if (SmapDriverData.SmapIsInitialized && dhcp_ask(mac, now.lo, &lease)) {
        dma.src = &lease;
        dma.dest = (void *)strtoul(argv[1], NULL, 16);
        dma.size = sizeof(lease);
        dma.attr = 0;
        do {
            CpuSuspendIntr(&state);
            i = sceSifSetDma(&dma, 1);
            CpuResumeIntr(state);
        } while (i == 0);
        while (sceSifDmaStat(i) >= 0)
            ;
    }

    smap_stop();
    return MODULE_NO_RESIDENT_END;
}
