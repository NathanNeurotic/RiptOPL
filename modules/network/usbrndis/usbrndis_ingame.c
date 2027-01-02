/*
 * In-game USB tethering (RNDIS) SMSTCPIP interface driver.
 * Drop-in replacement for smap_ingame over USB RNDIS (nixietab/PS2RNDIS).
 */
#include "irx_imports.h"
#include "smstcpip.h"
#include "rndis_core.h"

IRX_ID("smap_driver", 2, 1);

#define IFNAME0 's'
#define IFNAME1 'm'

#define ERR_OK 0

typedef struct ip_addr IPAddr;
typedef struct netif NetIF;
typedef struct pbuf PBuf;

static NetIF NIF;
static volatile int netif_registered;

int SMAPSendPacket(const void *data, unsigned int length)
{
    if (data == NULL || length == 0 || length > RNDIS_FRAME_MAX)
        return -1;
    return rndis_core_send_frame(data, (int)length, NULL, 0);
}

#ifdef RETROACHIEVEMENTS
extern struct irx_export_table _exp_smap_driver;

static unsigned char ra_notice[4 + 128];
static volatile unsigned int ra_notice_size;

int SMAPReadNotice(void *out, unsigned int capacity)
{
    int state, n;

    CpuSuspendIntr(&state);
    n = (int)ra_notice_size;
    if (n > 0 && (unsigned int)n <= capacity) {
        int i;
        for (i = 0; i < n; i++)
            ((unsigned char *)out)[i] = ra_notice[i];
        ra_notice_size = 0;
    } else {
        n = 0;
    }
    CpuResumeIntr(state);
    return n;
}

static void ra_tap_notice(const unsigned char *p, unsigned int n)
{
    unsigned int bytes;

    if (n < 47 || p[12] != 8 || p[13] != 0 || p[14] != 0x45 || p[23] != 17 ||
        p[36] != (18195 >> 8) || p[37] != (18195 & 255))
        return;
    bytes = ((unsigned int)p[38] << 8) | p[39];
    if (bytes < 13 || bytes > 136 || 34 + bytes > n || p[42] != 'R' || p[43] != 'A')
        return;
    if (!ra_notice_size) {
        unsigned int i;
        for (i = 0; i < 4; i++)
            ra_notice[i] = p[26 + i];
        for (i = 0; i < bytes - 8; i++)
            ra_notice[4 + i] = p[42 + i];
        ra_notice_size = 4 + bytes - 8;
    }
}
#endif

static err_t SMapLowLevelOutput(NetIF *pNetIF, PBuf *pOutput)
{
    static unsigned char FrameBuffer[RNDIS_FRAME_MAX + 4];
    int TotalLength;
    const void *buffer;
    struct pbuf *pbuf;

    (void)pNetIF;

    if (pOutput->next != NULL) {
        TotalLength = 0;
        pbuf = pOutput;
        while (pbuf != NULL) {
            int chunk = pbuf->len;
            if (TotalLength + chunk > RNDIS_FRAME_MAX)
                chunk = RNDIS_FRAME_MAX - TotalLength;
            if (chunk > 0) {
                memcpy(&FrameBuffer[TotalLength], pbuf->payload, (size_t)chunk);
                TotalLength += chunk;
            }
            if (TotalLength >= RNDIS_FRAME_MAX)
                break;
            pbuf = pbuf->next;
        }
        buffer = FrameBuffer;
    } else {
        buffer = pOutput->payload;
        TotalLength = pOutput->tot_len;
    }

    SMAPSendPacket(buffer, (unsigned int)TotalLength);
    return ERR_OK;
}

static err_t SMapOutput(NetIF *pNetIF, PBuf *pOutput, IPAddr *pIPAddr)
{
    PBuf *pBuf = etharp_output(pNetIF, pIPAddr, pOutput);
    return pBuf != NULL ? SMapLowLevelOutput(pNetIF, pBuf) : ERR_OK;
}

static err_t SMapIFInit(NetIF *pNetIF)
{
    pNetIF->name[0] = IFNAME0;
    pNetIF->name[1] = IFNAME1;
    pNetIF->output = &SMapOutput;
    pNetIF->linkoutput = &SMapLowLevelOutput;
    pNetIF->hwaddr_len = NETIF_MAX_HWADDR_LEN;
    pNetIF->flags |= (NETIF_FLAG_UP | NETIF_FLAG_LINK_UP | NETIF_FLAG_BROADCAST);
    pNetIF->mtu = 1500;

    rndis_core_get_mac(pNetIF->hwaddr);
    return ERR_OK;
}

void rndis_backend_link_changed(int up)
{
    if (up && netif_registered)
        rndis_core_get_mac(NIF.hwaddr);
}

void rndis_backend_rx_frame(const u8 *frame, int len)
{
    PBuf *pbuf, *q;
    int off, copy;

    if (!netif_registered || len < RNDIS_FRAME_MIN || len > RNDIS_FRAME_MAX)
        return;

#ifdef RETROACHIEVEMENTS
    ra_tap_notice(frame, (unsigned int)len);
#endif

    pbuf = pbuf_alloc(PBUF_RAW, (u16)((len + 3) & ~3), PBUF_POOL);
    if (pbuf == NULL)
        return;

    off = 0;
    for (q = pbuf; q != NULL && off < len; q = q->next) {
        copy = len - off;
        if (copy > (int)q->len)
            copy = (int)q->len;
        memcpy(q->payload, frame + off, (size_t)copy);
        off += copy;
    }

    ps2ip_input(pbuf, &NIF);
}

int _start(int argc, char *argv[])
{
    IPAddr IP, NM, GW;
    int i, ra_optional = 0;

    if (argc >= 4) {
        IP.addr = inet_addr(argv[1]);
        NM.addr = inet_addr(argv[2]);
        GW.addr = inet_addr(argv[3]);
    } else {
        IP4_ADDR(&IP, 192, 168, 0, 80);
        IP4_ADDR(&NM, 255, 255, 255, 0);
        IP4_ADDR(&GW, 192, 168, 0, 1);
    }

    for (i = 4; i < argc; i++) {
        if (argv[i] != NULL && strcmp(argv[i], "-ra_optional") == 0)
            ra_optional = 1;
    }

    if (rndis_core_start() < 0)
        return MODULE_NO_RESIDENT_END;

    rndis_core_wait_link(6000);
    if (ra_optional && !rndis_core_link_up()) {
        rndis_core_stop();
        return MODULE_NO_RESIDENT_END;
    }

#ifdef RETROACHIEVEMENTS
    RegisterLibraryEntries(&_exp_smap_driver);
#endif

    netif_add(&NIF, &IP, &NM, &GW, NULL, &SMapIFInit, tcpip_input);
    netif_set_default(&NIF);
    netif_registered = 1;
    if (rndis_core_link_up())
        rndis_core_get_mac(NIF.hwaddr);

    return MODULE_RESIDENT_END;
}
