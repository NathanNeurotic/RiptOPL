/*
 * NetMan frontend for the PS2 USB RNDIS host driver.
 * Adapted from nixietab/PS2RNDIS (https://github.com/nixietab/PS2RNDIS).
 */
#include "irx_imports.h"
#include "rndis_core.h"

IRX_ID("usbrndis", 1, 3);

static int netif_id = -1;

void rndis_backend_link_changed(int up)
{
    if (netif_id >= 0)
        NetManToggleNetIFLinkState(netif_id, up ? NETMAN_NETIF_ETH_LINK_STATE_UP : NETMAN_NETIF_ETH_LINK_STATE_DOWN);
}

void rndis_backend_rx_frame(const u8 *frame, int len)
{
    void *pkt, *payload;

    pkt = NetManNetProtStackAllocRxPacket((unsigned int)len, &payload);
    if (pkt != NULL) {
        memcpy(payload, frame, len);
        NetManNetProtStackEnQRxPacket(pkt);
    }
}

int rndis_backend_tx_next(void **frame)
{
    return NetManTxPacketNext(frame);
}

void rndis_backend_tx_deq(void)
{
    NetManTxPacketDeQ();
}

static int if_init(void)
{
    return 0;
}

static void if_deinit(void)
{
}

static void if_xmit(void)
{
    rndis_core_kick_tx();
}

static int if_ioctl(unsigned int cmd, void *args, unsigned int args_len, void *out, unsigned int len)
{
    (void)args;
    (void)args_len;
    switch (cmd) {
        case NETMAN_NETIF_IOCTL_ETH_GET_MAC:
            if (len < 6)
                return -1;
            rndis_core_get_mac((u8 *)out);
            return 0;
        case NETMAN_NETIF_IOCTL_GET_LINK_STATUS:
            return rndis_core_link_up() ? NETMAN_NETIF_ETH_LINK_STATE_UP : NETMAN_NETIF_ETH_LINK_STATE_DOWN;
        case NETMAN_NETIF_IOCTL_ETH_GET_LINK_MODE:
            return NETMAN_NETIF_ETH_LINK_MODE_10M_FDX;
        default:
            return -1;
    }
}

static struct NetManNetIF netif = {
    "URN",
    NETMAN_NETIF_ETHERNET,
    0,
    if_init,
    if_deinit,
    if_xmit,
    if_ioctl,
    0};

int _start(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    if ((netif_id = NetManRegisterNetIF(&netif)) < 0)
        return MODULE_NO_RESIDENT_END;

    if (rndis_core_start() < 0) {
        NetManUnregisterNetIF("URN");
        netif_id = -1;
        return MODULE_NO_RESIDENT_END;
    }
    return MODULE_RESIDENT_END;
}
