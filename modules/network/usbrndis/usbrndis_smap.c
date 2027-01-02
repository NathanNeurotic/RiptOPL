/*
 * USB tethering (RNDIS) SMAP-compatible shim backend for retail PS2 Online Play.
 * Exports the exact 16-slot "smap" v1.0 table imported by smap_inet and smap_eenet,
 * backed by rndis_core (nixietab/PS2RNDIS).
 */
#include <stdint.h>
#include "irx_imports.h"
#include "rndis_core.h"

IRX_ID("smap_driver", 2, 1);

extern struct irx_export_table _exp_smap;

static const uint8_t *g_rx_frame = NULL;
static uint16_t g_rx_len = 0;
static uint8_t g_hdr_buf[64] __attribute__((aligned(4)));

static int (*g_game_rx_callback)(uint16_t len, const uint8_t *hdr, uint16_t hdr_len) = NULL;
static int (*g_game_rx_owner)(uint16_t len, const uint8_t *hdr, uint16_t hdr_len) = NULL;
static volatile int g_game_rx_busy = 0;

static int game_rx_wait(void)
{
    int i;

    for (i = 0; i < 1000 && g_game_rx_busy; i++)
        DelayThread(100);

    return g_game_rx_busy ? -2 : 0;
}

int SMAPGetMACAddress(uint8_t *buffer)
{
    static const uint8_t fallback_mac[6] = {0x02, 0x50, 0x53, 0x32, 0x52, 0x4E};

    if (buffer == NULL)
        return -1;
    if (!rndis_core_link_up())
        rndis_core_wait_link(5000);
    if (rndis_core_link_up())
        rndis_core_get_mac(buffer);
    else
        memcpy(buffer, fallback_mac, 6);
    return 0;
}

int smap_transmit(void *header, uint16_t headersize, const void *data, uint16_t datasize)
{
    if (!rndis_core_link_up())
        rndis_core_wait_link(2000);
    return rndis_core_send_frame(header, (int)headersize, data, (int)datasize);
}

int smap_register_rx_callback(int (*cb)(uint16_t len, const uint8_t *hdr, uint16_t hdr_len), uint16_t n_bytes)
{
    (void)cb;
    (void)n_bytes;
    return 0;
}

void smap_fifo_read(uint16_t offset, void *dst, uint32_t bytes)
{
    uint8_t *d = (uint8_t *)dst;
    uint32_t avail = 0;

    if (d == NULL || bytes == 0)
        return;

    if (g_rx_frame != NULL && offset < g_rx_len) {
        avail = (uint32_t)(g_rx_len - offset);
        if (avail > bytes)
            avail = bytes;
        memcpy(d, g_rx_frame + offset, (size_t)avail);
    }
    if (avail < bytes)
        memset(d + avail, 0, (size_t)(bytes - avail));
}

int smap_register_game_rx_callback(int (*cb)(uint16_t len, const uint8_t *hdr, uint16_t hdr_len))
{
    int old;

    CpuSuspendIntr(&old);
    if (g_game_rx_owner != NULL && cb != g_game_rx_owner) {
        CpuResumeIntr(old);
        return -1;
    }
    g_game_rx_callback = cb;
    CpuResumeIntr(old);
    return cb != NULL ? 0 : game_rx_wait();
}

int smap_claim_game_rx_callback(int (*cb)(uint16_t len, const uint8_t *hdr, uint16_t hdr_len))
{
    int old;

    if (cb == NULL)
        return -1;
    CpuSuspendIntr(&old);
    if (g_game_rx_callback != NULL ? g_game_rx_callback != cb : g_game_rx_busy) {
        CpuResumeIntr(old);
        return -1;
    }
    g_game_rx_owner = cb;
    g_game_rx_callback = cb;
    CpuResumeIntr(old);
    return 0;
}

int smap_release_game_rx_callback(int (*cb)(uint16_t len, const uint8_t *hdr, uint16_t hdr_len))
{
    int old;

    CpuSuspendIntr(&old);
    if (cb == NULL || g_game_rx_owner != cb) {
        CpuResumeIntr(old);
        return -1;
    }
    g_game_rx_callback = NULL;
    g_game_rx_owner = NULL;
    CpuResumeIntr(old);
    return game_rx_wait();
}

int smap_reserve_host_udp_port(uint16_t port)
{
    (void)port;
    return 0;
}

void smap_set_host_ip(uint32_t ip)
{
    (void)ip;
}

void smap_get_link_status(uint8_t *link_status, uint8_t *link_mode)
{
    if (link_status != NULL)
        *link_status = rndis_core_link_up() ? 1 : 0;
    if (link_mode != NULL)
        *link_mode = 0x08; /* 100Base-TX Full Duplex */
}

void smap_set_multicast_hash(const uint32_t hash[4])
{
    (void)hash;
}

void smap_set_rx_mode(uint32_t rx_mode_flags)
{
    (void)rx_mode_flags;
}

void rndis_backend_link_changed(int up)
{
    (void)up;
}

void rndis_backend_rx_frame(const u8 *frame, int len)
{
    int (*game_cb)(uint16_t, const uint8_t *, uint16_t);
    uint16_t game_hdr_len;
    int old;

    if (frame == NULL || len < RNDIS_FRAME_MIN || len > RNDIS_FRAME_MAX)
        return;

    g_rx_frame = frame;
    g_rx_len = (uint16_t)len;

    CpuSuspendIntr(&old);
    game_cb = g_game_rx_callback;
    g_game_rx_busy = (game_cb != NULL);
    CpuResumeIntr(old);

    if (game_cb != NULL) {
        game_hdr_len = (44u < (uint16_t)len) ? 44u : (uint16_t)len;
        smap_fifo_read(0, g_hdr_buf, (uint32_t)((game_hdr_len + 3u) & ~3u));
        game_cb((uint16_t)len, g_hdr_buf, game_hdr_len);
        g_game_rx_busy = 0;
    }

    g_rx_frame = NULL;
    g_rx_len = 0;
}

int _start(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    if (rndis_core_start() < 0)
        return MODULE_NO_RESIDENT_END;

    if (RegisterLibraryEntries(&_exp_smap) != 0) {
        rndis_core_stop();
        return MODULE_NO_RESIDENT_END;
    }

    return MODULE_RESIDENT_END;
}
