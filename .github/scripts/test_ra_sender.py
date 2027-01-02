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
stage = re.search(r'^static u8 ra_stage\[.*;', source, re.M).group(0)
changes = source[source.index('/* Changes only (xeRAbora 3.0.0'):source.index('static void ra_send_one(void)')]
prefix = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include "modules/network/common/ra_client.h"
#include "modules/network/common/ra_snap.h"
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef unsigned iop_sys_clock_t;
#define USE_SMAP_REGS
#define SMAP_REG8(x) rx_backlog
#define RA_PAYLOAD 1472
#define RA_HDR_LEN 42
#define RA_FRAME_LEN (RA_HDR_LEN + RA_PAYLOAD)
#define RA_OFF(id) (ra_fields[id].off)
static u8 ra_frame[RA_FRAME_LEN], *ra_payload = ra_frame + RA_HDR_LEN;
static u8 storage[RA_SNAP_TOTAL] __attribute__((aligned(4)));
static volatile struct ra_snap *ra_snap = (void *)storage;
static char ra_game_id[16] = "SLUS_210.65";
static u32 ra_seq, ra_fail, ra_us, ra_us_max, ra_rxq, ra_skip, ra_snap_bad, ra_sent_sq;
static int ra_err, ra_rx_in_game = 1;
static unsigned rx_backlog;
static u32 ra_disc_us;
static unsigned packets, failed_packet, advance_packet, busy, drains, polls, heartbeats, identifies, marks, sentBytes;
static u32 ra_hb_rx, ra_hb_rau, ra_ee_event = 1, ra_dst_ip;
static struct ra_event ra_event;
typedef struct { void *src, *dest; int size, attr; } SifDmaTransfer_t;
static unsigned events, control_acks;
static int event_dma_busy;
static int sceSifDmaStat(int id) { (void)id; return event_dma_busy ? 0 : -1; }
static int SMAPReadNotice(void *out, unsigned capacity) { (void)out; (void)capacity; return 0; }
static void SysClock2USec(iop_sys_clock_t *t, u32 *sec, u32 *us) {
    (void)t; *sec = 10; *us = 0;
}
static int sceSifSetDma(SifDmaTransfer_t *dma, int n) {
    assert(n == 1 && dma->size == sizeof(ra_event)); events++; return events;
}
static void ra_ctl_send(const char *p, int n) {
    assert(n > 5 && !memcmp(p, "RAK1 ", 5)); control_acks++;
}
static unsigned tick, limit, produce;
static jmp_buf finished;
static void ra_handle_pc(char *, int);
static void ra_fmt(u8 *, u32, int);
static void ra_fmt_err(u8 *, int);
/* A value of snapshot seq: every one is new each time, or each block changes at a pace of its own,
   and all of them at once every 200 frames. */
static int paced;
static u8 value(u32 seq, u32 at) {
    seq %= 1000000;
    return paced ? (u8)(seq / (3 + at / RA_CHG_BLOCK * 7 % 50) + seq / 200 * 31 + at) : (u8)seq;
}
/* What the game's side writes into slot seq % slots; a half one still has the trailer from before. */
static void put(u32 seq, u32 bytes, u32 slots, int half) {
    u8 *at = storage + (slots ? seq % slots * RA_SNAP_TOTAL_FOR(bytes) : 0);
    struct ra_snap *s = (void *)at;
    assert(at + RA_SNAP_TOTAL_FOR(bytes) <= storage + sizeof(storage));
    s->magic = RA_SNAP_MAGIC;
    s->seq = seq;
    s->bytes = s->count = bytes;
    s->slots = slots;
    memcpy(s->game_id, ra_game_id, 16);
    for (u32 i = 0; i < (half ? bytes / 2 : bytes); i++) at[RA_SNAP_HDR + i] = value(seq, i);
    if (!half) *(u32 *)(at + RA_SNAP_TRAILER_OFF(bytes)) = seq;
}
static void snapshot(u32 seq, u32 bytes) {
    memset(storage, 0, sizeof(storage));
    ra_snap = (void *)storage;
    put(seq, bytes, 0, 0);
}
static int ra_tx_busy(void) { return busy; }
static void GetSystemTime(iop_sys_clock_t *t) { *t = 0; }
static u32 ra_usec_delta(iop_sys_clock_t *a, iop_sys_clock_t *b) { (void)a; (void)b; return 1; }
static int ra_tx(u8 *frame, int len);
static int SMAPSendPacket(const void *, unsigned);
static unsigned quiet;
static int ra_discover(void) { assert(quiet == 1); return 1; }
static void ra_frame_init(void);
static void ra_drain_rx(void) { drains++; }
static void ra_poll_pc(void) { polls++; }
static void CpuSuspendIntr(int *state) { *state = 0; }
static void CpuResumeIntr(int state) { (void)state; }
static void ra_heartbeat(void) { heartbeats++; }
static void ra_identify(void) { identifies++; }
static void ra_send_marks(void) { marks++; assert(marks == identifies); }
static void DelayThread(unsigned);
'''
stubs = r'''
static unsigned field(int id) {
    unsigned n = 0;
    for (int i = 0; i < ra_fields[id].width; i++)
        n = n * 10 + ra_payload[RA_OFF(id) + i] - '0';
    return n;
}
static int ra_tx(u8 *frame, int len) { return SMAPSendPacket(frame, (unsigned)len); }
/* The PC, as xeRAbora 3.0.0 reads the packets: a snapshot comes whole, or as changes on top of the one it
   has. Once complete it must be the game's, byte for byte. */
static u32 pc_sq, pc_have, pc_ask, pc_taken, pc_whole, pc_parts;
static void pc_take(u32 sq, u32 pt, u32 np, const u8 *p, u32 vb) {
    static u8 values[RA_SNAP_MAX_BYTES], part[RA_SNAP_PARTS][RA_SNAP_CHUNK_BYTES];
    static u32 len[RA_SNAP_PARTS], got, key;
    const u32 whole = ra_payload[3] == '5', bytes = ra_snap->bytes;
    assert(!memcmp(ra_payload, whole ? "RA15 " : "RA1D ", 5) && pt < np && vb <= RA_SNAP_CHUNK_BYTES);
    if (pc_have && sq == pc_sq) return; /* it has that one */
    if (!whole) {
        u32 head[2];
        memcpy(head, p, sizeof(head));
        assert(np <= RA_SNAP_PARTS_PER_FRAME && vb >= RA_CHG_HEAD && head[1] == bytes);
        if (!pc_have || head[0] % 1000000 != pc_sq) { pc_ask++; return; }
    }
    if (key != sq * 32 + np * 2 + whole) got = 0;
    key = sq * 32 + np * 2 + whole;
    memcpy(part[pt], p, vb); len[pt] = vb; got |= 1u << pt;
    if (whole) pc_have = 0;
    if (got != (1u << np) - 1) return;
    got = 0;
    for (u32 k = 0; k < np; k++) {
        if (whole) { memcpy(values + k * RA_SNAP_CHUNK_BYTES, part[k], len[k]); continue; }
        for (u32 at = RA_CHG_HEAD, n; at < len[k]; at += 2 + n) {
            u32 off = (part[k][at] | part[k][at + 1] << 8) * RA_CHG_BLOCK;
            n = bytes - off < RA_CHG_BLOCK ? bytes - off : RA_CHG_BLOCK;
            assert(off < bytes && at + 2 + n <= len[k]);
            memcpy(values + off, &part[k][at + 2], n);
        }
    }
    for (u32 i = 0; i < bytes; i++) assert(values[i] == value(sq, i));
    pc_sq = sq; pc_have = 1; pc_taken++; pc_whole += whole; pc_parts += np;
}
static int trouble; /* one packet in so many is refused, and as many are lost on the way */
static int SMAPSendPacket(const void *p, unsigned len) {
    assert(p == ra_frame && len == RA_FRAME_LEN);
    unsigned sq = field(RA_F_SQ), nb = field(RA_F_VB);
    int failed = ++packets == failed_packet || (trouble && rand() % trouble == 0);
    sentBytes += nb;
    if (nb && !failed && !(trouble && rand() % trouble == 0))
        pc_take(sq, field(RA_F_PT), field(RA_F_NP), ra_payload + ra_head_len, nb);
    if (packets == advance_packet) snapshot(sq + 1, ra_snap->bytes);
    return failed ? -1 : 1;
}
static int poll(void) {
    int pending = ra_snap_pending();
    if (pending > 0) ra_send_one();
    return pending;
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
    ra_err = ra_chg_ok = 0;
    ra_chg_ask = 1;
    ra_chg_base = ra_whole_sq = 0;
    memset(ra_chg_map, 0, sizeof(ra_chg_map));
    pc_sq = pc_have = pc_ask = pc_taken = pc_whole = pc_parts = 0;
    paced = trouble = 0;
    packets = failed_packet = advance_packet = busy = drains = polls = heartbeats = identifies = marks = 0;
    tick = limit = produce = quiet = 0;
    sentBytes = 0;
    rx_backlog = 0;
    ra_disc_us = RA_QUIET_US;
    ra_rx_in_game = 1;
    snapshot(1, 8);
    ra_head_build();
    assert(ra_head_len <= RA_SNAP_HEAD_BYTES && ra_chunk == RA_SNAP_CHUNK_BYTES);
}
static void loop(unsigned count) {
    limit = count;
    if (!setjmp(finished)) ra_thread(NULL);
}
/* Frames of the game at four polls each, and what the PC gets of them. */
static void frames(u32 count, u32 bytes, int takes_changes, int bad) {
    const u32 slots = RA_SNAP_TOTAL / RA_SNAP_TOTAL_FOR(bytes);
    reset();
    memset(storage, 0, sizeof(storage));
    paced = 1; trouble = bad;
    ra_parse_answer(takes_changes ? "RAO1 OK xeRAbora/v3.0.0 changes" : "RAO1 OK xeRAbora/v2.8.0");
    assert(ra_chg_ok == takes_changes);
    for (u32 seq = 1; seq <= count; seq++) {
        if (bad && rand() % bad == 0 && ra_snap_pending() > 0) {
            /* the game overtakes the sender in the middle of its copy */
            u32 torn = ra_snap_bad, sent = packets, late = ra_cur->seq + slots;
            for (; seq < late; seq++) put(seq, bytes, slots, 0);
            put(seq, bytes, slots, 1);
            ra_send_one();
            assert(ra_snap_bad == torn + 1 && packets == sent);
        }
        put(seq, bytes, slots, 0);
        if (bad && rand() % bad == 0) continue; /* the sender did not get to run */
        for (int i = 0; i < 4; i++) poll();
        if (pc_ask) {
            pc_ask = 0;
            ra_handle_pc("RAF1 0", 6);
        }
    }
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
    assert(poll() == 1 && !packets && !ra_seq && ra_snap_pending() == 1 && ra_skip == 1);
    busy = 0;
    *(u32 *)(storage + RA_SNAP_TRAILER_OFF(8)) = 0;
    ra_send_one();
    assert(!packets && !ra_seq && ra_snap_pending() == 0 && ra_snap_bad == 1);
    *(u32 *)(storage + RA_SNAP_TRAILER_OFF(8)) = 1;
    ra_snap->read_cycles = 12345; ra_snap->frame_cycles = 10000000;
    assert(poll() == 1 && packets == 1 && ra_sent_sq == 1 && ra_snap_pending() == 0);
    assert(field(RA_F_RC) == 12345 && field(RA_F_FC) == 9999999);
    puts("PASS: busy and torn snapshots wait, then send successfully");
    reset(); snapshot(41, RA_SNAP_MAX_BYTES); ra_snap->pad[0] = 17; poll();
    assert(packets == 9 && sentBytes == RA_SNAP_MAX_BYTES && field(RA_F_PT) == 8 && field(RA_F_NP) == 9);
    assert(field(RA_F_W) == 17);
    snapshot(42, 8); poll(); assert(field(RA_F_W) == 0);
    puts("PASS: maximum nine-part snapshot includes every byte and its final part");
    for (unsigned fail = 1; fail <= RA_SNAP_PARTS; fail++) {
        reset(); snapshot(41, RA_SNAP_MAX_BYTES); failed_packet = fail;
        poll();
        assert(ra_fail == 1 && !ra_sent_sq && !pc_taken && ra_snap_pending() == 1);
        failed_packet = 0;
        poll();
        assert(packets == 2 * RA_SNAP_PARTS && ra_sent_sq == 41 && pc_taken == 1 && ra_snap_pending() == 0);
    }
    puts("PASS: failure of any multipart packet leaves the snapshot retryable");
    reset(); snapshot(41, RA_SNAP_MAX_BYTES); advance_packet = 1;
    poll();
    assert(ra_sent_sq == 41 && ra_snap->seq == 42 && ra_snap_pending() == 1);
    poll();
    assert(ra_sent_sq == 42 && ra_snap_pending() == 0);
    ra_sent_sq = UINT32_MAX - 1; snapshot(UINT32_MAX, 8); poll(); snapshot(0, 8);
    assert(poll() == 1 && ra_snap_pending() == 0 && pc_taken == 4);
    puts("PASS: DMA advancement during multipart send and sequence wraparound");

    /* A list of up to three packets goes whole every frame. */
    frames(1000, 3 * RA_SNAP_CHUNK_BYTES, 1, 0);
    assert(pc_taken == 1000 && pc_whole == 1000 && !ra_snap_bad && !pc_ask);
    /* A longer one goes as changes every frame and whole once a second, to a PC that takes them... */
    for (u32 bytes = 3 * RA_SNAP_CHUNK_BYTES + 1; bytes <= RA_SNAP_MAX_BYTES; bytes += 1525) {
        const u32 every = RA_SNAP_SEND_EVERY(bytes);
        frames(2000, bytes, 1, 0);
        assert(pc_taken >= 2000 - 60 && pc_whole <= 2000 / 30 && pc_parts - pc_whole * 9 < 2 * 2000 && !pc_ask);
        /* ...and whole every second or third frame to an older one. */
        frames(2000, bytes, 0, 0);
        assert(pc_taken == pc_whole && pc_taken >= 2000 / every - 1 && pc_taken <= 2000 / every + 1);
        /* Whatever is refused, lost, held up or torn, it comes back. */
        for (int bad = 5; bad <= 20; bad *= 4) {
            frames(2000, bytes, 1, bad);
            assert(ra_snap_bad && ra_fail && pc_sq > 2000 - 30 && pc_taken > (bad == 5 ? 600 : 1400));
        }
    }
    puts("PASS: slots, changes only, and recovery from refused, lost, late and torn snapshots");
    reset(); produce = 1; loop(2500);
    assert(packets == 625 && drains == 625 && polls == 625 && heartbeats == 1);
    assert(identifies == 2500 / RA_KEEPALIVE_TICKS); /* once a second, as the keepalive */
    assert(marks == identifies); /* RAT1 beside RAI1 (xeRAbora 2.8.0) */
    reset(); ra_rx_in_game = 0; loop(501);
    assert(packets == 3 && !drains && !polls && quiet == 1);
    reset(); ra_rx_in_game = 0; rx_backlog = 2;
    assert(poll() == 1 && !packets && ra_skip == 1 && ra_snap_pending() == 1);
    rx_backlog = 0;
    assert(poll() == 1 && packets == 1 && ra_snap_pending() == 0);
    reset(); ra_rx_in_game = 1; rx_backlog = 2;
    poll(); /* Local games may consume SMAP receive directly. */
    assert(packets == 1);
    /* No watch list (the network gamepad in an untracked game): no telemetry at all, only the
       heartbeat, RAI1 and the receive side, as upstream's pad-only raudp (xeRAbora 2.3.0). */
    reset(); ra_snap = NULL; loop(2500);
    assert(packets == 0 && !ra_sent_sq && polls == 625 && drains == 625 && heartbeats == 1);
    assert(identifies == 2500 / RA_KEEPALIVE_TICKS);
    /* A tracked game before its first snapshot: header-only packets name the game early. */
    reset(); memset(storage, 0, sizeof(storage)); loop(16);
    assert(packets == 4 && !ra_sent_sq);
    reset(); busy = 1; loop(20);
    assert(!packets && ra_skip == 20);
    puts("PASS: passive SMB/HTTP RX backpressure, local game sampling, idle keepalive, pad-only silence and quiet period");
    ra_handle_pc("RAR1 ", 5);
    assert(events == 1 && control_acks == 1 && ra_event.kind == RA_EVENT_RESET);
    ra_handle_pc("RAU1 1234567890", 15);
    assert(events == 2 && ra_event.kind == RA_EVENT_UNLOCK);
    ra_handle_pc("RAU1 1234567890", 15);
    assert(events == 2); /* duplicate unlock is one event */
    ra_handle_pc("RAX1 ", 5); assert(events == 2);
    ra_handle_pc("RAU1 1234567890 25 First title", 30);
    assert(events == 3 && !strcmp(ra_event.title,"First title") && RA_EVENT_POINTS(ra_event.kind)==25 && ra_event.commit==ra_event.seq);
    ra_handle_pc("RAU1 1234567890 25 First title", 30);assert(events==3);
    event_dma_busy=1;ra_handle_pc("RAU1 50 1 Next",14);assert(events==3);event_dma_busy=0;
    ra_handle_pc("RAU1 50 1 Next",14);assert(events==4 && !strcmp(ra_event.title,"Next"));
    char padded[128]="RAU1 51 10";
    ra_handle_pc(padded,128);assert(events==5 && !ra_event.title[0] && RA_EVENT_POINTS(ra_event.kind)==10);
    ra_handle_pc("RAU1 4294967296 5 Bad",21);assert(events==5);
    ra_handle_pc("RAU1 ",5);assert(events==5);
    char test_unlock[] = "RAU1 0 0"; /* xeRAbora --test-unlock sends this unpadded */
    ra_handle_pc(test_unlock, sizeof(test_unlock) - 1);
    assert(events == 6 && control_acks == 6 && ra_event.kind == RA_EVENT_UNLOCK && ra_event.arg == 0);
    ra_handle_pc(test_unlock, sizeof(test_unlock) - 1);
    assert(events == 6); /* the unicast and broadcast copies give one pulse */
    puts("PASS: title/points, richer duplicate upgrade, padded legacy notices, DMA ownership and overflowing IDs");
    puts("PASS: read-cost fields, PC reset event, unlock deduplication and unknown-event rejection");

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
    ra_handle_pc("RAJ1 0000000c 4000 80808080", 27); /* held button pressed */
    assert(ra_pad_seq == 12 && ra_pad_ttl == RA_PAD_HOLD_TICKS && (ra_pad_read(rep, RA_PAD_LEN) == 2) && (rep[1] & 0x40) == 0);
    ra_pad_ttl -= 10;
    ra_handle_pc("RAJ1 0000000c 4000 80808080", 27); /* identical repeated seq refreshes hold */
    assert(ra_pad_seq == 12 && ra_pad_ttl == RA_PAD_HOLD_TICKS && (ra_pad_read(rep, RA_PAD_LEN) == 2) && (rep[1] & 0x40) == 0);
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
program = (prefix + constants + '\n' + fields + '\n' + pad_state + '\n' + stage + '\n' +
           '\n'.join(function(n) for n in ('ra_hex_at', 'ra_from_pc', 'ra_fmt', 'ra_fmt_err', 'ra_copy')) + '\n' +
           changes + '\n'.join(function(n) for n in ('ra_send_one', 'ra_snap_pending', 'ra_parse_answer',
                                                    'ra_pad_take', 'ra_pad_read', 'ra_thread', 'ra_dec_at',
                                                    'ra_fmt_hex8', 'ra_handle_pc')) + stubs)
with tempfile.TemporaryDirectory(prefix='ra-sender-') as work:
    path = Path(work) / 'sender.c'
    exe = Path(work) / 'sender'
    path.write_text(program, encoding='utf-8')
    # IOP pointers are 32-bit; on a 64-bit host the copy helper only examines
    # their low alignment bits. Suppress that one target-size warning.
    subprocess.run(['gcc', '-std=gnu99', '-O2', '-fno-strict-aliasing', '-Wall', '-Wextra',
                    '-Werror', '-Wno-pointer-to-int-cast', '-Wno-int-to-pointer-cast', '-I', str(root),
                    str(path), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)

# Ministack RX ring, bounds validation, peer filtering, and zero-MAC probe guard (raudp_ms).
ms_block = source[source.index('#define RA_MS_SLOTS 8'):source.index('static int ra_discover(void)')]
ms_program = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define RA_MINISTACK 1
#define RA_IP_HLEN 20
#define RA_UDP_HLEN 8
#define RA_HDR_LEN 42
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef struct udp_socket udp_socket_t;
typedef struct udp_packet udp_packet_t;
static udp_socket_t *ra_ms_sock = (udp_socket_t *)1;
static u32 ra_dst_ip = 0x1401A8C0u; /* 192.168.1.20 */
static u8 fifo_payload[300];
static int handled, probe_sends, arp_hit;
static char last_msg[256];
static int last_len;
static u32 ra_swap32(u32 v) { return (v >> 24) | ((v >> 8) & 0xFF00) | ((v << 8) & 0xFF0000) | (v << 24); }
static void smap_fifo_read(u16 off, void *dst, u32 bytes) {
    assert(off == 40 && (bytes & 3) == 0 && bytes <= sizeof(fifo_payload));
    memcpy(dst, fifo_payload, bytes);
}
static void udp_packet_init(udp_packet_t *pkt, u32 ip_dst, u16 port_dst) {
    (void)ip_dst; (void)port_dst;
    if (arp_hit) memset(pkt, 0xAA, 6);
}
static int udp_packet_send_ll(udp_socket_t *s, udp_packet_t *pkt, u16 len, const void *d, u16 dlen) {
    (void)s; (void)pkt; (void)len; (void)d; (void)dlen;
    probe_sends++;
    return 0;
}
static void ra_handle_pc(char *s, int len) {
    handled++;
    memcpy(last_msg, s, len + 1);
    last_len = len;
}
''' + function('ra_from_pc') + '\n' + ms_block + '\n' + function('ra_poll_pc') + r'''
static void make_hdr(u8 *hdr, u8 a, u8 b, u8 c, u8 d, u16 sport, u16 iplen, u16 udplen) {
    memset(hdr, 0, RA_HDR_LEN);
    hdr[6]=0x11; hdr[7]=0x22; hdr[8]=0x33; hdr[9]=0x44; hdr[10]=0x55; hdr[11]=0x66;
    hdr[16]=(u8)(iplen>>8); hdr[17]=(u8)iplen;
    hdr[26]=a; hdr[27]=b; hdr[28]=c; hdr[29]=d;
    hdr[34]=(u8)(sport>>8); hdr[35]=(u8)sport;
    hdr[38]=(u8)(udplen>>8); hdr[39]=(u8)udplen;
}
int main(void) {
    u8 hdr[RA_HDR_LEN];
    const char *ok = "RAU1 42 10";
    /* Reject short header, oversized UDP length, and zero-length payload. */
    make_hdr(hdr, 192, 168, 1, 20, 18194, 28 + 10, 8 + 10);
    assert(ra_ms_rx(NULL, NULL, hdr, 41) == -1 && ra_ms_wr == 0);
    make_hdr(hdr, 192, 168, 1, 20, 18194, 28 + 4, 8 + 10);
    assert(ra_ms_rx(NULL, NULL, hdr, 42) == -1 && ra_ms_wr == 0);
    make_hdr(hdr, 192, 168, 1, 20, 18194, 28, 8);
    assert(ra_ms_rx(NULL, NULL, hdr, 42) == -1 && ra_ms_wr == 0);
    /* Queue valid PC packet + stranger packet; ra_poll_pc only dispatches PC's. */
    memset(fifo_payload, 0, sizeof(fifo_payload));
    memcpy(fifo_payload + 2, ok, 10);
    make_hdr(hdr, 192, 168, 1, 99, 18194, 28 + 10, 8 + 10);
    assert(ra_ms_rx(NULL, NULL, hdr, 42) == -1 && ra_ms_wr == 1);
    make_hdr(hdr, 192, 168, 1, 20, 18194, 28 + 10, 8 + 10);
    assert(ra_ms_rx(NULL, NULL, hdr, 42) == -1 && ra_ms_wr == 2);
    ra_poll_pc();
    assert(ra_ms_rd == 2 && handled == 1 && last_len == 10 && !strcmp(last_msg, ok));
    /* Zero-MAC probe is suppressed; resolved MAC transmits. */
    arp_hit = 0; ra_ms_send_probe(ra_dst_ip, 18194, "RAP1", 4); assert(probe_sends == 0);
    arp_hit = 1; ra_ms_send_probe(ra_dst_ip, 18194, "RAP1", 4); assert(probe_sends == 1);
    puts("PASS: raudp_ms RX ring bounds, peer filter and zero-MAC probe suppression");
    return 0;
}
'''
with tempfile.TemporaryDirectory(prefix='ra-sender-ms-') as work:
    path = Path(work) / 'sender_ms.c'
    exe = Path(work) / 'sender_ms'
    path.write_text(ms_program, encoding='utf-8')
    subprocess.run(['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror', str(path), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
