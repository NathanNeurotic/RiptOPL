"""Exercise production RA sender functions with simulated IOP/DMA events.

Host tests cover sequencing, packet data and polling, not real SMAP timing.
"""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / 'modules/network/raudp/raudp.c').read_text()


def function(name):
    start = re.search(r'^(?:static\s+)?[^\n]+\b' + name + r'\([^\n]*\)\n\{', source, re.M).start()
    end = source.index('\n}', start) + 2
    return source[start:end]


constants = '\n'.join(line for line in source.splitlines()
                      if re.match(r'#define RA_(POLL_US|IDLE_TICKS|KEEPALIVE_TICKS|HEARTBEAT_TICKS|QUIET_US)\b', line))
fields = source[source.index('struct ra_field\n'):source.index('/* ---- Formatting helpers')]
pad_state = source[source.index('#define RA_PAD_LEN'):source.index('/* "RAJ1 <seq:8>')]
prefix = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include "modules/network/common/ra_snap.h"
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef unsigned iop_sys_clock_t;
#define USE_SMAP_REGS
#define SMAP_REG8(x) rx_backlog
#define RA_PAYLOAD 1472
#define RA_HDR_LEN 42
#define RA_EVENT_ACK_TIMEOUT_US 500000u
#define RA_MP_DEADLINE_US 3000000
#define RA_FRAME_LEN (RA_HDR_LEN + RA_PAYLOAD)
#define RA_OFF(id) (ra_fields[id].off)
static u8 ra_frame[RA_FRAME_LEN], *ra_payload = ra_frame + RA_HDR_LEN;
static u8 ra_stage[RA_SNAP_MAX_BYTES] __attribute__((aligned(4)));
static u8 storage[RA_SNAP_TOTAL] __attribute__((aligned(4)));
static volatile struct ra_snap *ra_snap = (void *)storage;
static char ra_game_id[16] = "SLUS_210.65";
static u32 ra_seq, ra_fail, ra_us, ra_us_max, ra_rxq, ra_skip, ra_snap_bad, ra_sent_sq;
static int ra_err, ra_sent_any, ra_rx_in_game = 1;
static unsigned rx_backlog;
static u32 ra_disc_us;
static unsigned packets, failed_packet, advance_packet, busy, drains, polls, heartbeats, identifies, sentBytes;
static u32 ra_hb_rx, ra_hb_rau, ra_ee_event = 1, ra_dst_ip;
static u32 ra_event_session = 0x51A7C0DEu;
static struct ra_event ra_event, ra_event_queue[RA_EVENT_QUEUE_CAPACITY], ee_event;
static struct ra_event_ack ee_ack;
static volatile struct ra_event_ack *ra_event_ack = &ee_ack;
static u32 ra_event_head, ra_event_tail, ra_event_count, ra_event_seq;
static u32 ra_event_overflow, ra_event_dma_fail, ra_event_sent_seq, ra_event_sent_us, ra_event_retries;
static int ra_event_dma_id, ra_event_wait_ack;
static u8 ra_mp_active;
static u32 ra_mp_start_us, ra_mp_sq, ra_mp_nb, ra_mp_parts=1, ra_mp_next_part;
typedef struct { void *src, *dest; int size, attr; } SifDmaTransfer_t;
static unsigned events, control_acks;
static int event_dma_busy, event_dma_fail_next;
static char last_control_ack[48];
static int sceSifDmaStat(int id) { (void)id; return event_dma_busy ? 0 : -1; }
static int SMAPReadNotice(void *out, unsigned capacity) { (void)out; (void)capacity; return 0; }
static void SysClock2USec(iop_sys_clock_t *t, u32 *sec, u32 *us) {
    (void)t; *sec = 10; *us = 0;
}
static int sceSifSetDma(SifDmaTransfer_t *dma, int n) {
    assert(n == 1 && dma->size == sizeof(ra_event));
    if (event_dma_fail_next) { event_dma_fail_next=0; return 0; }
    memcpy(&ee_event, dma->src, dma->size);
    events++;
    event_dma_busy=1;
    return events;
}
static void ra_ctl_send(const char *p, int n) {
    assert(n > 5 && !memcmp(p, "RAK1 ", 5));
    assert(n < (int)sizeof(last_control_ack));
    memcpy(last_control_ack,p,n);last_control_ack[n]=0;control_acks++;
}
static unsigned tick, limit, produce;
static jmp_buf finished;
static void ra_handle_pc(char *, int);
static void ra_fmt(u8 *, u32, int);
static void ra_fmt_err(u8 *, int);
static void snapshot(u32 seq, u32 bytes) {
    memset(storage, 0, sizeof(storage));
    ra_snap = (void *)storage;
    ra_snap->magic = RA_SNAP_MAGIC;
    ra_snap->seq = seq;
    ra_snap->bytes = bytes;
    ra_snap->count = bytes;
    memcpy((void *)ra_snap->game_id, ra_game_id, 16);
    memset(storage + RA_SNAP_HDR, (u8)(seq % 1000000), bytes);
    *(u32 *)(storage + RA_SNAP_TRAILER_OFF(bytes)) = seq;
}
static int ra_tx_busy(void) { return busy; }
static void GetSystemTime(iop_sys_clock_t *t) { *t = 0; }
static u32 ra_usec_delta(iop_sys_clock_t *a, iop_sys_clock_t *b) { (void)a; (void)b; return 1; }
static int SMAPSendPacket(const void *, unsigned);
static unsigned quiet;
static int ra_discover(void) { assert(quiet == 1); return 1; }
static int ra_discover_startup(void);
static u32 ra_now_us(void);
static void ra_schedule_tx(u32, int, u32, u32 *);
static int ra_smb_rx_busy(void);
static int SMAPSendPacketRA(const void *, unsigned);
static void ra_frame_init(void);
static void ra_drain_rx(void) { drains++; }
static void ra_poll_pc(void) { polls++; }
static void CpuSuspendIntr(int *state) { *state = 0; }
static void CpuResumeIntr(int state) { (void)state; }
static void ra_heartbeat(void) { heartbeats++; }
static void ra_identify(void) { identifies++; }
static void DelayThread(unsigned);
'''
stubs = r'''
static unsigned field(int id) {
    unsigned n = 0;
    for (int i = 0; i < ra_fields[id].width; i++)
        n = n * 10 + ra_payload[RA_OFF(id) + i] - '0';
    return n;
}
static int SMAPSendPacket(const void *p, unsigned len) {
    assert(p == ra_frame && len == RA_FRAME_LEN);
    unsigned sq = field(RA_F_SQ), nb = field(RA_F_VB);
    sentBytes += nb;
    for (unsigned i = 0; i < nb; i++)
        assert(ra_payload[ra_head_len + i] == (u8)sq);
    packets++;
    if (packets == advance_packet) snapshot(sq + 1, ra_snap->bytes);
    return packets == failed_packet ? -1 : 1;
}
static int SMAPSendPacketRA(const void *p, unsigned len) { return SMAPSendPacket(p,len); }
static int ra_smb_rx_busy(void) { return !ra_rx_in_game && rx_backlog != 0; }
static int ra_discover_startup(void) { return ra_discover(); }
static u32 ra_now_us(void) { return tick * RA_POLL_US; }
static void ra_schedule_tx(u32 now_us, int pending, u32 iter, u32 *idle) {
    if (pending == 0 && *idle < RA_KEEPALIVE_TICKS)
        ++*idle;
    if (pending > 0 || (pending < 0 && iter % RA_IDLE_TICKS == 0) ||
        (pending == 0 && *idle >= RA_KEEPALIVE_TICKS)) {
        if (ra_send_one(now_us))
            *idle = 0;
    }
}
static void ra_frame_init(void) { ra_head_build(); }
static void DelayThread(unsigned us) {
    if (us != RA_POLL_US) {
        assert(us == RA_QUIET_US);
        quiet++;
        return;
    }
    if (++tick == limit) longjmp(finished, 1);
    if (produce && tick % 4 == 0) snapshot(ra_snap->seq + 1, 8);
}
static void reset(void) {
    ra_seq = ra_fail = ra_us = ra_us_max = ra_rxq = ra_skip = ra_snap_bad = ra_sent_sq = 0;
    ra_err = ra_sent_any = 0;
    packets = failed_packet = advance_packet = busy = drains = polls = heartbeats = identifies = 0;
    tick = limit = produce = quiet = 0;
    sentBytes = 0;
    rx_backlog = 0;
    ra_disc_us = RA_QUIET_US;
    memset(ra_event_queue,0,sizeof(ra_event_queue));
    memset(&ra_event,0,sizeof(ra_event));
    memset(&ee_event,0,sizeof(ee_event));
    memset(&ee_ack,0,sizeof(ee_ack));
    ra_event_ack=&ee_ack;
    ra_event_head=ra_event_tail=ra_event_count=ra_event_seq=0;
    ra_event_overflow=ra_event_dma_fail=ra_event_sent_seq=ra_event_sent_us=ra_event_retries=0;
    ra_event_dma_id=ra_event_wait_ack=0;
    ra_event_session=0x51A7C0DEu;
    ra_mp_active=0;ra_mp_start_us=ra_mp_sq=ra_mp_nb=ra_mp_next_part=0;ra_mp_parts=1;
    events=control_acks=0;event_dma_busy=event_dma_fail_next=0;
    last_control_ack[0]=0;
    ra_rx_in_game = 1;
    snapshot(1, 8);
    ra_head_build();
    assert(ra_head_len <= RA_SNAP_HEAD_BYTES && ra_chunk == RA_SNAP_CHUNK_BYTES);
}
static void loop(unsigned count) {
    limit = count;
    if (!setjmp(finished)) ra_thread(NULL);
}
int main(void) {
    /* Every source/destination alignment, boundary length and untouched byte. */
    u8 src[RA_SNAP_MAX_BYTES + 8], dst[RA_SNAP_MAX_BYTES + 8];
    for (unsigned i = 0; i < sizeof(src); i++) src[i] = (u8)(i * 17);
    for (unsigned a = 0; a < 4; a++) for (unsigned b = 0; b < 4; b++)
        for (unsigned n = 0; n <= RA_SNAP_MAX_BYTES; n++) {
            memset(dst, 0xCC, sizeof(dst));
            ra_copy(dst + b, src + a, n);
            assert(!memcmp(dst + b, src + a, n));
            for (unsigned i = 0; i < b; i++) assert(dst[i] == 0xCC);
            for (unsigned i = b + n; i < sizeof(dst); i++) assert(dst[i] == 0xCC);
        }
    puts("PASS: aligned/unaligned copies and write boundaries");
    reset();
    busy = 1;
    ra_send_one(0);
    assert(!packets && !ra_seq && ra_snap_pending() == 1 && ra_skip == 1);
    busy = 0;
    *(u32 *)(storage + RA_SNAP_TRAILER_OFF(8)) = 0;
    ra_send_one(0);
    assert(!packets && !ra_seq && ra_snap_pending() == 1 && ra_snap_bad == 1);
    *(u32 *)(storage + RA_SNAP_TRAILER_OFF(8)) = 1;
    ra_snap->read_cycles = 12345; ra_snap->frame_cycles = 10000000;
    ra_send_one(0);
    assert(packets == 1 && ra_sent_sq == 1 && ra_snap_pending() == 0);
    assert(field(RA_F_RC) == 12345 && field(RA_F_FC) == 9999999);
    puts("PASS: busy and torn snapshots remain pending, then send successfully");
    reset(); snapshot(41, RA_SNAP_MAX_BYTES); ra_snap->pad[0] = 17; for (unsigned i=0;i<RA_SNAP_PARTS;i++) ra_send_one(0);
    assert(packets == 9 && sentBytes == RA_SNAP_MAX_BYTES && field(RA_F_PT) == 8 && field(RA_F_NP) == 9);
    assert(field(RA_F_W) == 17);
    snapshot(42, 8); ra_send_one(0); assert(field(RA_F_W) == 0);
    puts("PASS: maximum nine-part snapshot includes every byte and its final part");
    for (unsigned fail = 1; fail <= RA_SNAP_PARTS; fail++) {
        reset(); snapshot(41, RA_SNAP_MAX_BYTES); failed_packet = fail;
        for (unsigned i=0;i<fail;i++) ra_send_one(0);
        assert(ra_fail == 1 && !ra_sent_any && ra_snap_pending() == 1);
        failed_packet = 0;
        for (unsigned i=0;i<RA_SNAP_PARTS;i++) ra_send_one(0);
        assert(packets == fail + RA_SNAP_PARTS && ra_sent_sq == 41 && ra_snap_pending() == 0);
    }
    puts("PASS: failure of any multipart packet leaves the snapshot retryable");
    reset(); snapshot(41, RA_SNAP_MAX_BYTES); advance_packet = 1;
    for (unsigned i=0;i<RA_SNAP_PARTS;i++) ra_send_one(0);
    assert(ra_sent_sq == 41 && ra_snap->seq == 42 && ra_snap_pending() == 1);
    for (unsigned i=0;i<RA_SNAP_PARTS;i++) ra_send_one(0);
    assert(ra_sent_sq == 42 && ra_snap_pending() == 0);
    snapshot(UINT32_MAX, 8); ra_send_one(0); snapshot(0, 8);
    assert(ra_snap_pending() == 1);
    ra_send_one(0); assert(ra_snap_pending() == 0);
    puts("PASS: DMA advancement during multipart send and sequence wraparound");
    reset(); produce = 1; loop(2500);
    assert(packets == 625 && drains == 625 && polls == 625 && heartbeats == 1);
    assert(identifies == 2500 / RA_KEEPALIVE_TICKS); /* once a second, as the keepalive */
    reset(); ra_rx_in_game = 0; loop(501);
    assert(packets == 3 && !drains && !polls && quiet == 1);
    reset(); ra_rx_in_game = 0; rx_backlog = 2;
    ra_send_one(0);
    assert(!packets && ra_skip == 1 && ra_snap_pending() == 1);
    rx_backlog = 0;
    ra_send_one(0);
    assert(packets == 1 && ra_snap_pending() == 0);
    reset(); ra_rx_in_game = 1; rx_backlog = 2;
    ra_send_one(0); /* Local games may consume SMAP receive directly. */
    assert(packets == 1);
    reset(); ra_snap = NULL; loop(16);
    assert(packets == 4 && !ra_sent_any);
    reset(); busy = 1; loop(20);
    assert(!packets && ra_skip == 20);
    puts("PASS: passive SMB/HTTP RX backpressure, local game sampling, idle keepalive and quiet period");
    reset();
    ra_handle_pc("RAR1 ", 5);
    assert(ra_event_count == 1 && events == 0 && control_acks == 0);
    ra_event_pump();
    assert(events == 1 && control_acks == 1 && ee_event.kind == RA_EVENT_RESET &&
           ee_event.reserved[0] == ra_event_session && ra_event_wait_ack);
    ra_event_pump(); /* DMA still active: do not touch the source or send another event. */
    assert(events == 1 && ra_event_count == 1);
    event_dma_busy=0;
    ra_event_pump(); /* DMA completion alone is not an acknowledgement. */
    assert(events == 1 && ra_event_count == 1);
    ee_ack.magic=RA_EVENT_ACK_MAGIC;ee_ack.session=ra_event_session^1u;
    ee_ack.seq=ee_event.seq;ee_ack.commit=ee_event.seq;
    ra_event_pump();assert(ra_event_count==1); /* stale session cannot release the queue */
    ee_ack.session=ra_event_session;
    ra_event_pump();assert(ra_event_count==0 && !ra_event_wait_ack);
    puts("PASS: event DMA ownership, reverse ACK handshake and stale-session rejection");

    reset();
    ra_handle_pc("RAU1 1234567890", 15);
    assert(ra_event_count == 1 && events == 0);
    ra_handle_pc("RAU1 1234567890", 15);
    assert(ra_event_count == 1); /* duplicate unlock is one event */
    ra_handle_pc("RAX1 ", 5); assert(ra_event_count == 1);
    ra_handle_pc("RAU1 1234567890 25 First title", 30);
    assert(ra_event_count == 2 && !strcmp(ra_event_queue[1].title,"First title") &&
           RA_EVENT_POINTS(ra_event_queue[1].kind)==25 && ra_event_queue[1].commit==ra_event_queue[1].seq);
    ra_handle_pc("RAU1 1234567890 25 First title", 30);assert(ra_event_count==2);
    event_dma_busy=1;ra_handle_pc("RAU1 50 1 Next",14);
    assert(ra_event_count==3); /* receive path keeps working during a DMA */
    char padded[128]="RAU1 51 10";
    ra_handle_pc(padded,128);
    assert(ra_event_count==4 && !ra_event_queue[3].title[0] && RA_EVENT_POINTS(ra_event_queue[3].kind)==10);
    ra_handle_pc("RAU1 4294967296 5 Bad",21);assert(ra_event_count==4);
    ra_handle_pc("RAU1 ",5);assert(ra_event_count==4);
    char test_unlock[] = "RAU1 0 0"; /* xeRAbora --test-unlock sends this unpadded */
    ra_handle_pc(test_unlock, sizeof(test_unlock) - 1);
    assert(ra_event_count == 5 && ra_event_queue[4].kind == RA_EVENT_UNLOCK && ra_event_queue[4].arg == 0);
    ra_handle_pc(test_unlock, sizeof(test_unlock) - 1);
    assert(ra_event_count == 5); /* the unicast and broadcast copies give one pulse */
    ra_handle_pc("RAU1 60 16777216 Clamp",22);
    assert(ra_event_count==6 && RA_EVENT_POINTS(ra_event_queue[5].kind)==0xFFFFFFu);
    puts("PASS: title/points, richer duplicate upgrade, padded notices, receive during DMA and strict decimal bounds");

    /* Queue capacity is fixed. Drop-newest is explicit and counted; the DMA
       head cannot be overwritten until the matching session/sequence ACK. */
    reset();
    for (unsigned i=0;i<RA_EVENT_QUEUE_CAPACITY+1;i++) {
        char msg[64];
        int n=snprintf(msg,sizeof(msg),"RAU1 %u 10 Burst%u",100+i,i);
        ra_handle_pc(msg,n);
    }
    assert(ra_event_count==RA_EVENT_QUEUE_CAPACITY && ra_event_overflow==1);
    assert(control_acks==1 && strstr(last_control_ack,"-002")!=NULL);
    ra_event_pump();
    assert(events==1 && ee_event.arg==100 && ra_event_count==RA_EVENT_QUEUE_CAPACITY);
    event_dma_busy=0;ra_event_pump();
    assert(events==1 && ee_event.arg==100 && ra_event_count==RA_EVENT_QUEUE_CAPACITY);
    ee_ack.magic=RA_EVENT_ACK_MAGIC;ee_ack.session=ra_event_session;ee_ack.seq=ee_event.seq;ee_ack.commit=ee_event.seq;
    ra_event_pump();
    assert(events==2 && ee_event.arg==101 && ra_event_count==RA_EVENT_QUEUE_CAPACITY-1);
    puts("PASS: bounded 8-entry FIFO, drop counter, explicit overflow ACK and ordered no-overwrite delivery");

    reset();
    ra_handle_pc("RAU1 70 1 Retry",14);
    event_dma_fail_next=1;ra_event_pump();
    assert(ra_event_dma_fail==1 && ra_event_count==1 && events==0);
    ra_event_pump();
    assert(events==1 && ee_event.arg==70 && ra_event_wait_ack);
    puts("PASS: failed SIF submission is retried without losing the queue head");

    reset();
    ra_handle_pc("RAU1 80 1 Retry",15);
    ra_event_pump();
    u32 retry_seq=ee_event.seq;
    event_dma_busy=0;ra_event_pump(); /* first DMA complete, ACK still absent */
    assert(events==1 && ra_event_wait_ack && ra_event_count==1);
    tick += (RA_EVENT_ACK_TIMEOUT_US/RA_POLL_US)+1;
    ra_event_pump();
    assert(events==2 && ra_event_retries==1 && ee_event.seq==retry_seq && ra_event_count==1);
    event_dma_busy=0;
    ee_ack.magic=RA_EVENT_ACK_MAGIC;ee_ack.session=ra_event_session;
    ee_ack.seq=retry_seq;ee_ack.commit=retry_seq;
    ra_event_pump();
    assert(ra_event_count==0 && !ra_event_wait_ack);
    puts("PASS: missing ACK triggers a same-sequence IOP resend; delayed ACK still releases it");

    /* The worker pumps events every 4 ms even if no additional datagram arrives. */
    reset();
    ra_handle_pc("RAU1 71 1 Worker",15);
    loop(1);
    assert(events==1 && ee_event.arg==71);
    puts("PASS: IOP worker advances the event transport independently of RX polling");

    /* Network gamepad sequence ordering and hold expiry reset. */
    u8 rep[RA_PAD_LEN];
    ra_rx_in_game = 1;
    assert(ra_pad_read(rep, RA_PAD_LEN) == 0 && ra_pad_wanted == 1);
    ra_handle_pc("RAJ1 0000000a 4000 80808080", 27);
    assert(ra_pad_seq == 10 && ra_pad_ttl == RA_PAD_HOLD_TICKS);
    assert(ra_pad_read(rep, RA_PAD_LEN) == 2 && (rep[1] & 0x40) == 0); /* Cross pressed */
    ra_handle_pc("RAJ1 0000000b 0000 80808080", 27);
    assert(ra_pad_seq == 11 && ra_pad_read(rep, RA_PAD_LEN) == 2 && (rep[1] & 0x40) == 0x40); /* released */
    ra_pad_ttl -= 10;
    int ttl_before = ra_pad_ttl;
    ra_handle_pc("RAJ1 0000000a 4000 80808080", 27); /* late older copy */
    assert(ra_pad_seq == 11 && ra_pad_ttl == ttl_before);
    assert(ra_pad_read(rep, RA_PAD_LEN) == 2 && (rep[1] & 0x40) == 0x40);
    ra_handle_pc("RAJ1 0000000b 4000 80808080", 27); /* duplicate seq does not refresh */
    assert(ra_pad_ttl == ttl_before && (ra_pad_read(rep, RA_PAD_LEN) == 2) && (rep[1] & 0x40) == 0x40);
    ra_handle_pc("RAJ1 7fffffff 4000 80808080", 27);
    assert(ra_pad_seq == 0x7FFFFFFFu);
    ra_handle_pc("RAJ1 80000000 4000 80808080", 27);
    assert(ra_pad_seq == 0x80000000u);
    ra_handle_pc("RAJ1 ffffffff 4000 80808080", 27);
    assert(ra_pad_seq == 0xFFFFFFFFu);
    ra_handle_pc("RAJ1 00000000 0000 80808080", 27); /* wraparound newer */
    assert(ra_pad_seq == 0u && ra_pad_read(rep, RA_PAD_LEN) == 2 && (rep[1] & 0x40) == 0x40);
    ra_handle_pc("RAJ1 ffffffff 4000 80808080", 27); /* pre-wrap older rejected */
    assert(ra_pad_seq == 0u);
    /* Past the 500 ms freshness window while the 3 s port hold is still live,
       a remounted PAD tab (seq = 1) starts a new baseline immediately. */
    ra_pad_ttl = RA_PAD_HOLD_TICKS - RA_PAD_FRESH_TICKS;
    ra_handle_pc("RAJ1 00000001 4000 80808080", 27);
    assert(ra_pad_seq == 1 && ra_pad_ttl == RA_PAD_HOLD_TICKS && ra_pad_read(rep, RA_PAD_LEN) == 2 && (rep[1] & 0x40) == 0);
    /* Tick down the hold in ra_thread until expiry resets ra_pad_seq. */
    reset();
    ra_pad_ttl = 2;
    ra_pad_seq = 50;
    loop(3);
    assert(ra_pad_ttl == 0 && ra_pad_seq == 0);
    ra_handle_pc("RAJ1 00000001 4000 80808080", 27); /* restarted PC accepted */
    assert(ra_pad_seq == 1 && ra_pad_ttl == RA_PAD_HOLD_TICKS && (ra_pad_read(rep, RA_PAD_LEN) == 2) && (rep[1] & 0x40) == 0);
    puts("PASS: RAJ1 wrap-aware sequence ordering and 500 ms freshness baseline reset");
}
'''
program = (prefix + constants + '\n' + fields + '\n' + pad_state + '\n' +
           '\n'.join(function(n) for n in ('ra_hex_at', 'ra_from_pc', 'ra_fmt', 'ra_fmt_err', 'ra_copy',
                                         'ra_mp_expire', 'ra_send_one', 'ra_snap_pending', 'ra_pad_take', 'ra_pad_read',
                                         'ra_fmt_hex8', 'ra_parse_decimal',
                                         'ra_event_send_ack', 'ra_event_enqueue', 'ra_event_ack_read',
                                         'ra_event_pump', 'ra_handle_pc', 'ra_thread')) + stubs)
with tempfile.TemporaryDirectory(prefix='ra-sender-') as work:
    path = Path(work) / 'sender.c'
    exe = Path(work) / 'sender'
    path.write_text(program, encoding='utf-8')
    # IOP pointers are 32-bit; on a 64-bit host the copy helper only examines
    # their low alignment bits. Suppress that one target-size warning.
    subprocess.run(['gcc', '-std=gnu99', '-O2', '-fno-strict-aliasing', '-Wall', '-Wextra',
                    '-Werror', '-Wno-pointer-to-int-cast', '-Wno-int-to-pointer-cast',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined',
                    '-fno-omit-frame-pointer', '-I', str(root),
                    str(path), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
