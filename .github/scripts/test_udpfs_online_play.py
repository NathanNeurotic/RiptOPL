#!/usr/bin/env python3
"""Online play over UDPFS: the game's own network stack shares the adapter with the disc's.

Runs the real frame sorting (udpfs_smap/include/online_mux.h) on frames of every kind, and checks that the
shims are packed and loaded only for a game with Online Play on, and that its SMAP is then not faked.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
failed = []


def read(path):
    return (ROOT / path).read_text(encoding='utf-8').replace('\r\n', '\n')


def check(ok, what):
    if not ok:
        failed.append(what)


HARNESS = r'''
#include <stdio.h>
#include <string.h>
#include "online_mux.h"
#define HOST 0xC0A8010Au /* 192.168.1.10, the UDPFS stack */
#define GAME 0xC0A8010Bu /* 192.168.1.11, the game's own */
static uint8_t f[64];
static int bad;
static void frame(int bcast, unsigned type, uint32_t dst, unsigned proto, unsigned port)
{
    memset(f, 0, sizeof(f));
    memset(f, bcast ? 255 : 2, 6);
    f[12] = type >> 8; f[13] = type; f[14] = 0x45; f[23] = proto;
    f[30] = dst >> 24; f[31] = dst >> 16; f[32] = dst >> 8; f[33] = dst;
    f[36] = port >> 8; f[37] = port;
}
static void want(const char *what, int shared, const uint16_t *ports, unsigned n, unsigned expected)
{
    unsigned got = smap_online_targets(f, 44, HOST, shared, ports, n);
    if (got != expected) { printf("%s: got %u, expected %u\n", what, got, expected); bad = 1; }
}
int main(void)
{
    const uint16_t disc[] = {0xF5F6};
    frame(1, 0x0806, 0, 0, 0);           want("ARP", 0, 0, 0, 3);
    frame(0, 0x0800, HOST, 17, 5000);    want("UDP to the UDPFS address", 0, 0, 0, SMAP_TO_HOST);
    frame(0, 0x0800, HOST, 17, 5000);    want("UDP to an address both use", 1, 0, 0, 3);
    frame(0, 0x0800, HOST, 17, 0xF5F6);  want("the disc's UDP on an address both use", 1, disc, 1, SMAP_TO_HOST);
    frame(0, 0x0800, HOST, 6, 80);       want("TCP to an address both use", 1, disc, 1, 3);
    frame(0, 0x0800, GAME, 17, 0xF5F6);  want("UDP to the game's address", 0, disc, 1, SMAP_TO_GAME);
    frame(0, 0x0800, GAME, 6, 80);       want("TCP to the game's address", 0, 0, 0, SMAP_TO_GAME);
    frame(1, 0x0800, 0xffffffffu, 17, 68); want("DHCP broadcast", 0, disc, 1, 3);
    frame(1, 0x0800, 0xffffffffu, 17, 0xF5F6); want("the disc's broadcast", 0, disc, 1, SMAP_TO_HOST);
    if (smap_online_targets(f, 13, HOST, 0, 0, 0) != 0) { puts("a runt was delivered"); bad = 1; }
    return bad;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    source = Path(tmp) / 'mux.c'
    source.write_text(HARNESS)
    subprocess.run(['cc', '-Wall', '-fsanitize=address,undefined', '-I', str(ROOT / 'modules/network/udpfs_smap/include'),
                    str(source), '-o', tmp + '/mux'], check=True)
    run = subprocess.run([tmp + '/mux'], capture_output=True, text=True)
    check(run.returncode == 0, 'online_mux.h: ' + (run.stdout + run.stderr).strip())

# The real registration, port and delivery code: the disc's ports are reserved as its stack binds them, and
# removing the game's callback waits for a frame that is on its way through it.
xfer = read('modules/network/udpfs_smap/src/xfer.c')
udp = read('modules/network/udpfs_ministack/src/ministack_udp.c')
RX_HARNESS = r'''
#include <stdio.h>
#include <stdint.h>
#include "online_mux.h"
static int sleeps, wake_after, frames_host, frames_game;
static uint8_t g_hdr_buf[64];
static void CpuSuspendIntr(int *s) { *s = 0; }
static void CpuResumeIntr(int s) { (void)s; }
static void DelayThread(int us);
@STATE@
static int (*g_rx_callback)(uint16_t len, const uint8_t *hdr, uint16_t hdr_len);
@XFER@
static void DelayThread(int us) { (void)us; if (++sleeps == wake_after) g_game_rx_busy = 0; }
typedef struct udp_socket udp_socket_t;
typedef int (*udp_port_handler)(udp_socket_t *, void *, const uint8_t *, uint16_t);
struct udp_socket { uint16_t port_src; udp_port_handler handler; void *handler_arg; };
@UDP@
static int host(uint16_t n, const uint8_t *h, uint16_t m) { (void)n, (void)h, (void)m; return ++frames_host; }
static int game(uint16_t n, const uint8_t *h, uint16_t m) { (void)n, (void)h, (void)m; frames_game += g_game_rx_busy ? 1 : 100; return 0; }
static int other(uint16_t n, const uint8_t *h, uint16_t m) { (void)n, (void)h, (void)m; return 0; }
#define WANT(x) do { if (!(x)) { puts(#x); return 1; } } while (0)
int main(void)
{
    static const uint8_t to_disc[] = {2,2,2,2,2,2, 0,0,0,0,0,0, 8,0, 0x45,0,0,0, 0,0,0,0, 0,17,0,0, 0,0,0,0, 192,168,1,10, 0,0, 0xF5,0xF6};
    for (unsigned i = 0; i < sizeof(to_disc); i++) g_hdr_buf[i] = to_disc[i];
    g_rx_callback = host;
    smap_set_host_ip(0xC0A8010Au);
    WANT(smap_claim_game_rx_callback(game) == 0);
    dispatch_rx_mux(60, 44);
    WANT(frames_host == 1 && frames_game == 1); /* no port bound yet: an address both use */
    WANT(udp_bind(0xF5F6, 0, 0) != 0);
    dispatch_rx_mux(60, 44);
    WANT(frames_host == 2 && frames_game == 1); /* the disc's own from here on */
    WANT(!g_game_rx_busy);
    WANT(smap_register_game_rx_callback(other) == -1);
    g_game_rx_busy = 1; wake_after = 3;
    WANT(smap_release_game_rx_callback(game) == 0 && sleeps == 3);
    WANT(smap_register_game_rx_callback(other) == 0);
    g_game_rx_busy = 1; sleeps = 0; wake_after = -1;
    WANT(smap_register_game_rx_callback(0) == -2 && sleeps == 1000); /* never waits for good */
    return 0;
}
'''


def part(text, start, end):
    at = text.index(start)
    return text[at:text.index(end, at)]


rx = (RX_HARNESS.replace('@STATE@', part(xfer, 'static int (*g_game_rx_callback)', '\n\n'))
      .replace('@XFER@', part(xfer, 'static int game_rx_wait(void)', '\n/*\n * Read bytes') + part(xfer, 'static void dispatch_rx_mux(', '\nint HandleRxIntr('))
      .replace('@UDP@', part(udp, '#define UDP_MAX_PORTS', '\nint udp_packet_send_ll(')))
with tempfile.TemporaryDirectory() as tmp:
    source = Path(tmp) / 'rx.c'
    source.write_text(rx)
    subprocess.run(['cc', '-Wall', '-fsanitize=address,undefined', '-I', str(ROOT / 'modules/network/udpfs_smap/include'),
                    str(source), '-o', tmp + '/rx'], check=True)
    run = subprocess.run([tmp + '/rx'], capture_output=True, text=True)
    check(run.returncode == 0, "xfer.c, the game's callback: " + (run.stdout + run.stderr).strip())

# A frame that outlasts the wait: smap_inet refuses to stop and keeps what its callback still uses, and stops once
# the callback has returned. The module is stopped from inside the real callback, as by a thread that preempts it.
inet = read('modules/network/smap_inet/src/main.c')
STOP_HARNESS = r'''
#include <stdio.h>
#include <string.h>
#include <stdint.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef int32_t s32;
#define _TAMTYPES_H_
#include "netdev.h"
#include "online_mux.h"
#define MODULE_NO_RESIDENT_END 1
#define SHIM_FAKE_MOD_ID 0x1F00
static uint8_t g_hdr_buf[64];
static int sleeps, stop_result, unload_result, queued, unregistered;
static void CpuSuspendIntr(int *s) { *s = 0; }
static void CpuResumeIntr(int s) { (void)s; }
static void DelayThread(int us) { (void)us; sleeps++; }
static void SetEventFlag(int id, u32 bits) { (void)id, (void)bits; }
@STATE@
static int (*g_rx_callback)(uint16_t len, const uint8_t *hdr, uint16_t hdr_len);
@XFER@
static int org_StopModule(int id, int n, char *a, int *r) { (void)id, (void)n, (void)a, (void)r; return -1; }
static int org_UnloadModule(int id) { (void)id; return -1; }
static void smap_fifo_read(uint16_t offset, void *dst, uint32_t bytes);
@INET@
static void smap_fifo_read(uint16_t offset, void *dst, uint32_t bytes)
{
    (void)offset, (void)dst, (void)bytes;
    stop_result = Hook_StopModule(SHIM_FAKE_MOD_ID, 0, NULL, NULL);
    unload_result = Hook_UnloadModule(SHIM_FAKE_MOD_ID);
}
static sceInetPkt_t packet;
static uint8_t data[1536];
static sceInetPkt_t *alloc_pkt(sceInetDevOps_t *o, int n) { (void)o, (void)n; packet.rp = data; return &packet; }
static void enq(sceInetPktQ_t *q, sceInetPkt_t *p) { (void)q, (void)p; queued++; }
static sceInetPkt_t *deq(sceInetPktQ_t *q) { (void)q; return NULL; }
static void free_pkt(sceInetDevOps_t *o, sceInetPkt_t *p) { (void)o, (void)p; }
static int unregister(sceInetDevOps_t *o) { (void)o; return unregistered++; }
static int eenet(uint16_t n, const uint8_t *h, uint16_t m) { (void)n, (void)h, (void)m; return 0; }
#define WANT(x) do { if (!(x)) { puts(#x); return 1; } } while (0)
int main(void)
{
    g_netdev_alloc_pkt = alloc_pkt; g_netdev_pkt_enq = enq; g_netdev_pkt_deq = deq;
    g_netdev_free_pkt = free_pkt; g_netdev_unregister = unregister;
    g_dev_ops.evfid = -1; g_attached = 1;
    memset(g_hdr_buf, 2, sizeof(g_hdr_buf));
    WANT(smap_inet_start(NULL, 0) == 0);
    dispatch_rx_mux(60, 44);
    WANT(stop_result == -209 && unload_result == -210 && sleeps == 2000); /* refused, after both waits */
    WANT(queued == 1 && unregistered == 0 && g_attached);                 /* the frame's callback could finish */
    WANT(Hook_StopModule(SHIM_FAKE_MOD_ID, 0, NULL, NULL) == SHIM_FAKE_MOD_ID);
    WANT(unregistered == 1 && !g_attached && g_netdev_pkt_enq == NULL);
    g_game_rx_busy = 1;
    WANT(smap_claim_game_rx_callback(eenet) == -1); /* not while a frame is on its way to the last owner */
    g_game_rx_busy = 0;
    WANT(smap_claim_game_rx_callback(eenet) == 0);
    g_attached = 1; g_netdev_unregister = unregister;
    WANT(smap_inet_start(NULL, 0) == -1 && smap_inet_detach() == 0); /* smap_eenet has the adapter: nothing to wait for */
    return 0;
}
'''
stop = (STOP_HARNESS.replace('@STATE@', part(xfer, 'static int (*g_game_rx_callback)', '\n\n'))
        .replace('@XFER@', part(xfer, 'static int game_rx_wait(void)', '\n/*\n * Read bytes') + part(xfer, 'static void dispatch_rx_mux(', '\nint HandleRxIntr('))
        .replace('@INET@', part(inet, 'typedef int (*fn_RegisterNetDevice)', '/* MODLOAD hooks */') + part(inet, '/* Virtual INET device state */', 'static int is_smap_path(') +
                 part(inet, 'static int smap_inet_rx_cb(', 'static int smap_inet_xmit(') + part(inet, 'static int smap_inet_detach(', 'static int Hook_LoadStartModule(') +
                 part(inet, 'static int Hook_StopModule(', 'static int Hook_SearchModuleByName(')))
with tempfile.TemporaryDirectory() as tmp:
    source = Path(tmp) / 'stop.c'
    source.write_text(stop)
    (Path(tmp) / 'tamtypes.h').write_text('')
    subprocess.run(['cc', '-w', '-fsanitize=address,undefined', '-I', tmp, '-I', str(ROOT / 'modules/network/smap_inet/src'),
                    '-I', str(ROOT / 'modules/network/udpfs_smap/include'), str(source), '-o', tmp + '/stop'], check=True)
    run = subprocess.run([tmp + '/stop'], capture_output=True, text=True)
    check(run.returncode == 0, 'smap_inet, stopped while a frame is on its way: ' + (run.stdout + run.stderr).strip())
check(0 <= inet.find('if (smap_register_game_rx_callback(smap_inet_rx_cb) < 0)') < inet.find('g_started = 1;'),
      'smap_inet: a refused callback is not reported as a started adapter')

# Both shims program the same EMAC3 GROUP_HASH1..4 registers: verify INET and EENET agree with hardware bit order.
eenet_adapter = read('modules/network/smap_eenet/src/adapter.c')
MCAST_HARNESS = r'''
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define sceInetNDCC_SET_MULTICAST_LIST 1
#define SMAP_E3_RX_MCAST 1u
#define SMAP_E3_RX_BCAST 2u
static uint32_t inet_hash[4], inet_rx_mode;
static void smap_set_multicast_hash(const uint32_t h[4]) { memcpy(inet_hash, h, sizeof(inet_hash)); }
static void smap_set_rx_mode(uint32_t flags) { inet_rx_mode = flags; }
@INET_CRC@
static int inet_set_mcast(void *ptr, int len)
{
    switch (sceInetNDCC_SET_MULTICAST_LIST) {
@INET_CASE@
    }
    return -1;
}
@EENET_MCAST@
#define WANT(x) do { if (!(x)) { puts(#x); return 1; } } while (0)
static int check_one(const uint8_t mac[6], const uint32_t want[4])
{
    uint8_t req[10];
    int32_t one = 1;
    uint32_t eenet_hash[4];
    memcpy(req, &one, 4);
    memcpy(req + 4, mac, 6);
    WANT(inet_set_mcast((void *)mac, 6) == 0);
    WANT(inet_rx_mode == (SMAP_E3_RX_MCAST | SMAP_E3_RX_BCAST));
    WANT(memcmp(inet_hash, want, sizeof(inet_hash)) == 0);
    WANT(multicast_hash(req, sizeof(req), eenet_hash) == 0);
    WANT(memcmp(eenet_hash, want, sizeof(eenet_hash)) == 0);
    return 0;
}
int main(void)
{
    static const uint8_t m1[6] = {0x01, 0x00, 0x5e, 0x00, 0x00, 0x01};
    static const uint8_t m2[6] = {0x01, 0x00, 0x5e, 0x00, 0x00, 0x02};
    static const uint8_t m3[6] = {0x01, 0x00, 0x5e, 0x7f, 0xff, 0xfa};
    static const uint8_t m4[6] = {0x33, 0x33, 0x00, 0x00, 0x00, 0x01};
    static const uint32_t w1[4] = {0u, 0u, 0x8000u, 0u};
    static const uint32_t w2[4] = {0u, 0u, 0u, 0x0100u};
    static const uint32_t w3[4] = {0u, 0x0800u, 0u, 0u};
    static const uint32_t w4[4] = {0x4000u, 0u, 0u, 0u};
    static const uint32_t w_both[4] = {0x4000u, 0u, 0x8000u, 0u};
    static const uint32_t w_zero[4] = {0u, 0u, 0u, 0u};
    static const uint32_t w_all[4] = {0xffffu, 0xffffu, 0xffffu, 0xffffu};
    uint8_t pair[12], req[16];
    int32_t two = 2;
    uint32_t eenet_hash[4];
    if (check_one(m1, w1) || check_one(m2, w2) || check_one(m3, w3) || check_one(m4, w4))
        return 1;
    memcpy(pair, m1, 6);
    memcpy(pair + 6, m4, 6);
    memcpy(req, &two, 4);
    memcpy(req + 4, pair, 12);
    WANT(inet_set_mcast(pair, sizeof(pair)) == 0);
    WANT(memcmp(inet_hash, w_both, sizeof(inet_hash)) == 0);
    WANT(multicast_hash(req, sizeof(req), eenet_hash) == 0);
    WANT(memcmp(eenet_hash, w_both, sizeof(eenet_hash)) == 0);
    WANT(inet_set_mcast(NULL, 0) == 0);
    WANT(memcmp(inet_hash, w_zero, sizeof(inet_hash)) == 0);
    WANT(inet_rx_mode == SMAP_E3_RX_BCAST);
    WANT(inet_set_mcast(NULL, 6) == -1);
    WANT(inet_set_mcast(pair, -6) == -1);
    WANT(inet_set_mcast(NULL, -1) == 0); /* all multicast frames */
    WANT(memcmp(inet_hash, w_all, sizeof(inet_hash)) == 0);
    WANT(inet_rx_mode == (SMAP_E3_RX_MCAST | SMAP_E3_RX_BCAST));
    return 0;
}
'''
mcast = (MCAST_HARNESS.replace('@INET_CRC@', part(inet, 'static uint32_t eth_crc32(', 'static int smap_inet_rx_cb('))
         .replace('@INET_CASE@', part(inet, 'case sceInetNDCC_SET_MULTICAST_LIST:', 'case sceInetNDCC_GET_RX_PACKETS:'))
         .replace('@EENET_MCAST@', part(eenet_adapter, 'static int multicast_hash(', 'static int receive_frame(')))
with tempfile.TemporaryDirectory() as tmp:
    source = Path(tmp) / 'mcast.c'
    source.write_text(mcast)
    subprocess.run(['cc', '-w', '-fsanitize=address,undefined', str(source), '-o', tmp + '/mcast'], check=True)
    run = subprocess.run([tmp + '/mcast'], capture_output=True, text=True)
    check(run.returncode == 0, 'smap_inet/smap_eenet multicast hash: ' + (run.stdout + run.stderr).strip())

# smap_transmit reads whole words: smap_inet sends an aligned packet and drops one that is not, and frees both.
XMIT_HARNESS = r'''
#include <stdio.h>
#include <stdint.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef int32_t s32;
#define _TAMTYPES_H_
#include "netdev.h"
static sceInetDevOps_t g_dev_ops;
static int g_started = 1, sent, freed, next;
static u32 g_tx_packets, g_tx_bytes;
static _Alignas(4) uint8_t data[64];
static sceInetPkt_t packets[2];
static sceInetPkt_t *deq(sceInetPktQ_t *q) { (void)q; return next < 2 ? &packets[next++] : NULL; }
static void free_pkt(sceInetDevOps_t *o, sceInetPkt_t *p) { (void)o, (void)p; freed++; }
static sceInetPkt_t *(*g_netdev_pkt_deq)(sceInetPktQ_t *) = deq;
static void (*g_netdev_free_pkt)(sceInetDevOps_t *, sceInetPkt_t *) = free_pkt;
static int smap_transmit(void *h, uint16_t n, const void *d, uint16_t m) { (void)n, (void)d, (void)m; sent += h == data ? 1 : 100; return 0; }
@INET@
int main(void)
{
    packets[0].rp = data + 2; packets[0].wp = data + 62;
    packets[1].rp = data;     packets[1].wp = data + 60;
    smap_inet_xmit(NULL, 0);
    if (sent != 1 || freed != 2) { printf("sent %d, freed %d\n", sent, freed); return 1; }
    return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    source = Path(tmp) / 'xmit.c'
    source.write_text(XMIT_HARNESS.replace('@INET@', part(inet, 'static int smap_inet_xmit(', 'static int smap_inet_value(')))
    (Path(tmp) / 'tamtypes.h').write_text('')
    subprocess.run(['cc', '-w', '-fsanitize=address,undefined', '-I', tmp, '-I', str(ROOT / 'modules/network/smap_inet/src'),
                    str(source), '-o', tmp + '/xmit'], check=True)
    run = subprocess.run([tmp + '/xmit'], capture_output=True, text=True)
    check(run.returncode == 0, 'smap_inet, an unaligned packet: ' + (run.stdout + run.stderr).strip())

# smap_eenet's queue and receive credit: four frames wait, one goes out for each credit, and a credit that the EE
# takes back is not used. The credit command comes in interrupt context, where a semaphore cannot be polled.
CREDIT_HARNESS = r'''
#include <stdio.h>
#include <string.h>
#include <stdint.h>
@DEFINES@
struct command { uint32_t header[4], route; int32_t value; uint32_t reserved[2]; };
struct packet { uint32_t bytes; uint8_t frame[FRAME_MAX]; };
static struct packet rx_ring[RX_FRAMES], to_ee;
static uint32_t rx_scratch[FRAME_MAX / 4u];
static struct { uint32_t ee_in_cmd, ee_buffer; } ep = {1, 0x1000};
static struct command frame_cmd;
static unsigned head, tail, count;
static volatile int active = 1, terminating, epoch, rx_credit;
static uint32_t rx_dropped;
static int sent, last, woken, nr;
static int lock(void) { return 0; }
static void unlock(int s) { (void)s; }
static void wake(void) { woken++; }
static void smap_fifo_read(uint16_t offset, void *dst, uint32_t bytes) { (void)offset; memset(dst, ++nr, bytes); }
static int d_send(int m, uint32_t c, struct command *p, int n, void *src, void *dst, int bytes)
{ (void)m, (void)c, (void)p, (void)n, (void)dst, (void)bytes; last = ((struct packet *)src)->frame[0]; return ++sent; }
@EENET@
static void credit(int value) { struct command c = {0}; c.value = value; credit_command(&c, NULL); }
#define WANT(x) do { if (!(x)) { puts(#x); return 1; } } while (0)
int main(void)
{
    int i;
    for (i = 0; i < 4; i++) WANT(receive_frame(60, NULL, 0) == 0);
    WANT(receive_frame(60, NULL, 0) == -1 && count == 4 && woken == 4);
    WANT(receive_one() == 0 && sent == 0); /* no credit yet */
    credit(1); credit(0);
    WANT(receive_one() == 0 && sent == 0);
    credit(1); credit(-1);
    WANT(receive_one() == 0 && sent == 0);
    for (i = 1; i <= 4; i++) {
        credit(1);
        WANT(receive_one() == 1 && sent == i && last == i);
        WANT(receive_one() == 0 && sent == i);
    }
    credit(1);
    WANT(receive_one() == 0 && rx_credit); /* nothing to send: the credit stays */
    return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    source = Path(tmp) / 'credit.c'
    source.write_text(CREDIT_HARNESS.replace('@DEFINES@', part(eenet_adapter, '#define FRAME_MAX', '/* What the worker'))
                      .replace('@EENET@', part(eenet_adapter, 'static int receive_frame(', 'static void outgoing_command(') +
                               part(eenet_adapter, 'static void credit_command(', 'static int terminated(') +
                               part(eenet_adapter, 'static int receive_one(', 'static int launch_failed(')))
    subprocess.run(['cc', '-w', '-fsanitize=address,undefined', str(source), '-o', tmp + '/credit'], check=True)
    run = subprocess.run([tmp + '/credit'], capture_output=True, text=True)
    check(run.returncode == 0, 'smap_eenet, queue and credit: ' + (run.stdout + run.stderr).strip())

# A game may stop and unload its adapter driver and load it again, as Call of Duty 3 does after a cancelled connection.
eenet_main = read('modules/network/smap_eenet/src/main.c')
check(eenet_main.count('eent_stop() < 0') == 2 and 'not supported' not in eenet_main,
      'smap_eenet: the game can stop and unload the adapter')
check(0 <= eenet_adapter.find('CancelAlarm(link_alarm, 0);') < eenet_adapter.find('    loaded = 0;\n    ExitThread();'),
      'smap_eenet: a worker that ended leaves no alarm behind, and the adapter can start again')
check('control_pending |= 1 | 4;' in eenet_adapter and 'if (pending & 4)\n            old_state = old_media = 0xffffffffu;' in eenet_adapter,
      'smap_eenet: an adapter that starts again reports its link again')
check('ioplib_hookExportEntry(lib, 19, hook_loadopt)' in eenet_main,
      'smap_eenet: LoadModuleWithOption (export 19) is hooked')

# The import declarations name the slots the export table has.
exports = re.findall(r'DECLARE_EXPORT\((\w+)\)', read('modules/network/udpfs_smap/src/exports.tab'))
imports = re.findall(r'DECLARE_IMPORT\((\d+), (\w+)\)', read('modules/network/udpfs_smap/include/smap.h'))
check(len(imports) == 12 and all(exports[int(slot)] == name for slot, name in imports), 'smap.h and exports.tab name the same slots')

system = read('src/platform/system.cpp')
check('if (gSysOnlinePlay && (modules & (CORE_IRX_UDPFS | CORE_IRX_UDPFS_FILES))) {' in system and
      '    gSysOnlinePlay = 0;\n' in system, 'system.cpp: the shims are packed for one UDPFS launch with Online Play')
iopmgr = read('ee_core/src/iopmgr.c')
order = [iopmgr.find(s) for s in ('LoadOPLModule(OPL_MODULE_ID_UDPFS_SMAP,', 'OPL_MODULE_ID_UDPFS_FHI : OPL_MODULE_ID_UDPFS_BD',
                                  'LoadOPLModule(OPL_MODULE_ID_SMAP_INET,', 'LoadOPLModule(OPL_MODULE_ID_SMAP_EENET,')]
check(order[0] >= 0 and order == sorted(order), 'iopmgr.c: the shims load after the UDPFS chain')
for path, condition in (('src/sources/udpfssupport.cpp', 'if (!onlinePlay)'),
                        ('src/sources/bdmlaunch.cpp', 'if (netBlockProtocol != NET_BOOT_UDPFS || !onlinePlay)')):
    source = read(path)
    check(re.search(re.escape(condition) + r'\n\s*settings->common\.fakemodule_flags \|= FAKE_MODULE_FLAG_SMAP', source) is not None and
          'FAKE_MODULE_FLAG_NO_NET;' in source and 'sysSetOnlinePlay(onlinePlay);' in source, path + ": the game's SMAP is faked unless Online Play is on")
    check(0 <= source.find('sbOnlinePlay(configSet)') < source.find('sysSetOnlinePlay('), path + ': the setting is read before the teardown')
check('int online = gUdpfsOnlinePlay;\n\n    configGetInt(configSet, CONFIG_ITEM_ONLINE_PLAY, &online);' in read('src/sources/supportbase.cpp'),
      'supportbase.cpp: a game without a choice of its own follows the global setting')

# Without Online Play the real MODLOAD hooks answer as on a console without a network adapter.
util = read('modules/iopcore/cdvdman/ioplib_util.c')


def cut(start, end):
    at = util.index(start)
    return util[at:util.index(end, at) + len(end)]


hooks = '\n'.join(cut(start, '\n}\n') for start in (
    'static const struct FakeModule *checkFakemodByFile(', 'static const struct FakeModule *checkFakemodByName(',
    'static const struct FakeModule *checkFakemodById(', 'static int Hook_LoadStartModule(', 'static int Hook_StartModule(',
    'static int Hook_LoadModuleBuffer(', 'static int Hook_SearchModuleByName('))
HOOK_HARNESS = r'''
#include <stdio.h>
#include <string.h>
#include <stdint.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef int16_t s16;
#define DPRINTF(...)
#define UDPFS_DRIVER
#define __USE_DEV9
@FLAGS@
static struct { struct { int fakemodule_flags; } common; } cdvdman_settings;
static int LoadStartModule(char *p, int n, char *a, int *r) { (void)p, (void)n, (void)a; *r = 0; return 7; }
static int StartModule(int id, char *p, int n, char *a, int *r) { (void)p, (void)n, (void)a; *r = 0; return id; }
static int LoadModuleBuffer(void *p) { (void)p; return 8; }
static int SearchModuleByName(char *p) { (void)p; return 9; }
static int loadStartSpuIop(char *p, int n, char *a, int *r) { return LoadStartModule(p, n, a, r); }
@LIST@
@HOOKS@
static void show(const char *file, const char *name)
{
    char path[64], image[0x8e + 32] = {0};
    int res = -1, id, loaded;
    snprintf(path, sizeof(path), "cdrom0:\\IRX\\%s;1", file);
    strcpy(image + 0x8e, name);
    id = Hook_LoadStartModule(path, 0, NULL, &res);
    loaded = Hook_LoadModuleBuffer(image);
    printf("%s %s %d %s %d\n", file, id < 0 ? "fails" : id == 7 ? "real" : "fake", res, loaded < 0 ? "fails" : loaded == 8 ? "real" : "fake",
           Hook_SearchModuleByName((char *)name) < 0 ? 0 : 1);
    if (loaded >= 0xdead0) {
        Hook_StartModule(loaded, (char *)name, 0, NULL, &res);
        printf("  start %d\n", res);
    }
}
int main(void)
{
    struct FakeModule *modlist;
    cdvdman_settings.common.fakemodule_flags = @SET@;
    @INIT@
    show("DEV9.IRX", "dev9"); show("SMAP.IRX", "INET_SMAP_driver"); show("ENT_SMAP.IRX", "ent_smap"); show("INET.IRX", "INET_service");
    return 0;
}
'''


def answers(flags):
    source = (HOOK_HARNESS.replace('@FLAGS@', '\n'.join(re.findall(r'^#define FAKE_MODULE_FLAG_.*$', read('modules/iopcore/common/cdvd_config.h'), re.M)))
              .replace('@LIST@', cut('struct FakeModule\n', '\n};\n') + cut('enum FAKE_MODULE_ID {', '\n};\n') + cut('static struct FakeModule modulefake_list[] = {', '};\n\n'))
              .replace('@HOOKS@', hooks).replace('@SET@', flags)
              .replace('@INIT@', cut('    // Clear the flags of unused modules', '\n#endif\n')))
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / 'hooks.c'
        path.write_text(source)
        subprocess.run(['cc', '-w', '-fsanitize=address,undefined', str(path), '-o', tmp + '/hooks'], check=True)
        return subprocess.run([tmp + '/hooks'], check=True, capture_output=True, text=True).stdout.split('\n')[:-1]


DEV9, SMAP = 'FAKE_MODULE_FLAG_DEV9', 'FAKE_MODULE_FLAG_SMAP'
check(answers(DEV9 + ' | ' + SMAP + ' | FAKE_MODULE_FLAG_NO_NET') ==
      ['DEV9.IRX fake 1 fake 0', '  start 1', 'SMAP.IRX fails -1 fails 0', 'ENT_SMAP.IRX fails -1 fails 0', 'INET.IRX real 0 real 1'],
      'ioplib_util.c: off, DEV9 does not stay and no adapter driver loads')
check(answers(DEV9) == ['DEV9.IRX fake 0 fake 1', '  start 0', 'SMAP.IRX real 0 real 1', 'ENT_SMAP.IRX real 0 real 1', 'INET.IRX real 0 real 1'],
      'ioplib_util.c: on, DEV9 is there and the adapter drivers are left to the shims')
check(answers(DEV9 + ' | ' + SMAP) ==
      ['DEV9.IRX fake 0 fake 1', '  start 0', 'SMAP.IRX fake 2 fake 1', '  start 2', 'ENT_SMAP.IRX fake 2 fake 1', '  start 2', 'INET.IRX real 0 real 1'],
      'ioplib_util.c: UDPBD answers as before')

if failed:
    print('UDPFS online play checks FAILED:')
    for what in failed:
        print('  - ' + what)
    sys.exit(1)
print('UDPFS online play: frame sorting, export slots, packing, load order and faking all as intended')
