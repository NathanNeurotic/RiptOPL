/*
  raudp: sends RetroAchievements telemetry from inside the running game.

  ee_core takes a snapshot of the watched memory addresses every frame
  and DMAs it into a buffer in this module's memory (ra_snap.h). This
  module wraps each snapshot in one or more UDP packets and hands the
  Ethernet frames straight to the SMAP driver.

  Why bypass the TCP/IP stack. lwip_sendto() posts a message to the
  tcpip thread and waits for it. That mailbox is shared with the game's
  own traffic (SMB reads when the game runs from a share), it is small,
  and 60 sends per second pushed the game's frames out of it: the game
  stalled and a send took 700 us on average with peaks of 18 ms. Building
  the frame here and calling SMAPSendPacket() directly takes about
  100 us, loses nothing, and touches no stack pools. The only shared
  resource is the transmit FIFO, protected by a mutex inside the driver.

  Polite sending. SMAPSendPacket() busy-waits while the controller is
  still transmitting the previous frame, holding the mutex the whole
  time. Waiting there starves the stack thread and the game (audio,
  loading). So before sending we look at the transmitter's busy bit and
  skip our frame when it is set. The game has priority; skipped frames
  are counted and reported in the packet header.

  Finding the PC. Bypassing the stack also means no ARP, so the
  destination MAC must come from somewhere. Once, at start-up, this
  module uses the stack the normal way: it opens a UDP socket,
  broadcasts "RAP1 <own-ip> <port>" and waits for the PC client to
  answer "RAO1". The PC's IP is the reply's source address. Its MAC is
  already in the stack's ARP table by then, because etharp_ip_input()
  records the sender of every incoming IP packet from the local subnet;
  etharp_lookup_mac() (an export added to SMSTCPIP) reads it out. From
  then on every telemetry frame is built by hand.
  Nothing is stored between runs: the IOP is reset on every game launch,
  so a stale address cannot survive. Until the PC answers, telemetry
  stays silent and the query repeats, every second at first and then
  every 30 seconds, so the PC client may start after the game.

  The socket stays open afterwards for what travels the other way:
  "RAU1 <id> <points>" from the PC when an achievement unlocks, and
  "RAR1" when the PC asks the console to leave the game for the loader.
  It is polled without waiting once per telemetry period, and each
  message is handed to ee_core as a small record DMA'd into a buffer
  there (struct ra_event), where the VBLANK handler picks it up: a
  notice over the game, or the in-game reset.

  Licenced under Academic Free License version 3.0, like ee_core.
*/

#include <tamtypes.h>
#include <loadcore.h>
#include <thbase.h>
#include <intrman.h>
#include <sifman.h>
#include <smapregs.h>
#include "smap_tx.h"
#include "smstcpip.h" /* lwip_*: used only during discovery */
#include "ra_snap.h"

/* Added to SMSTCPIP (etharp.c), export 42. Not part of smstcpip.h. */
int etharp_lookup_mac(unsigned int ipaddr, unsigned char *mac_out);

#define MODNAME "raudp"
IRX_ID(MODNAME, 15, 0);

extern struct irx_export_table _exp_raudp;

/* ---- Addresses -------------------------------------------------------
   Own IP arrives as a load argument (the same ipconfig string ee_core
   gives SMAP). The PC's IP and MAC come from discovery. Own MAC is read
   from the controller registers. All IPs are in network byte order. */
static u32 ra_src_ip = 0;
static u32 ra_server_ip = 0, ra_gateway_ip = 0, ra_netmask_ip = 0;
static u32 ra_dst_ip = 0;
static u8 ra_dst_mac[6];

#include "../common/ra_client.h"

static int ra_caduceus;
static int ra_host_pinned;

#define RA_DST_PORT 18194 /* PC client listens here */
#define RA_SRC_PORT 18195 /* our port: discovery socket and telemetry source */

/* Hold-off after start so the game can finish loading. */
#define RA_QUIET_US (30 * 1000 * 1000)

/* The EE lands a snapshot every frame, 16.7 ms. Polling four times a
   frame and sending only a new seq catches each one; sleeping a whole
   frame plus the work per pass falls behind and misses one in twelve. */
#define RA_POLL_US         4000
#define RA_IDLE_TICKS      4    /* no snapshot: one header-only packet per frame */
#define RA_KEEPALIVE_TICKS 250  /* a second without a new snapshot: repeat the last */
#define RA_HEARTBEAT_TICKS 2500 /* every ten seconds */

/* ---- Frame layout ----------------------------------------------------
   One static Ethernet + IPv4 + UDP frame. Headers are filled once; each
   send updates only the payload. Payload is the largest that fits
   without IP fragmentation. */
#define RA_PAYLOAD   1472
#define RA_ETH_HLEN  14
#define RA_IP_HLEN   20
#define RA_UDP_HLEN  8
#define RA_HDR_LEN   (RA_ETH_HLEN + RA_IP_HLEN + RA_UDP_HLEN)
#define RA_FRAME_LEN (RA_HDR_LEN + RA_PAYLOAD)

static u8 ra_frame[RA_FRAME_LEN] __attribute__((aligned(16)));
static u8 *ra_payload = &ra_frame[RA_HDR_LEN];

/* Looking for the PC while a game runs. Off on SMB and HTTP: both roads to
   the PC read from resources the game needs. The raw one frees every
   SMAP receive descriptor it walks, and the game streams its disc
   through that ring; the lwIP one posts to the stack mailbox the SMB
   client waits on. ee_core decides and says so in a load argument. */
static int ra_rx_in_game = 1;

/* The game's serial, from the same argument. The snapshot carries it
   too, but a game RetroAchievements does not know has no watch list and
   therefore no snapshot, and the PC would see a header of zeroes. */
static char ra_game_id[16] = {0};

/* Counters reported in every packet. */
static u32 ra_seq = 0;      /* packets sent or skipped */
static u32 ra_fail = 0;     /* SMAPSendPacket() errors */
static int ra_err = 0;      /* last error code */
static u32 ra_us = 0;       /* time spent sending the last snapshot */
static u32 ra_us_max = 0;   /* worst case */
static u32 ra_rxq = 0;      /* controller receive FIFO depth at send time */
static u32 ra_skip = 0;     /* sends deferred because the transmitter was busy */
static u32 ra_snap_bad = 0; /* torn copies detected (retried on the next poll) */
static u32 ra_sent_sq = 0;  /* seq of the last snapshot sent */
static int ra_sent_any = 0;

/* Snapshot buffer, owned by this module, written by the EE over SIF DMA.
   The address arrives as a load argument. */
static volatile struct ra_snap *ra_snap = NULL;

/* Event buffer in ee_core and acknowledgement buffer in IOP RAM. Both
   addresses are supplied by iopmgr; the ACK record is separate from the
   snapshot allocation so its DMA can never be overwritten by telemetry. */
static u32 ra_ee_event = 0;
static u32 ra_event_ack_iop = 0;
static volatile struct ra_event_ack *ra_event_ack = NULL;
static u32 ra_event_session = 0;

/* One stable DMA source plus a bounded IOP-side FIFO. The head remains
   owned until EE acknowledges the exact (session, sequence) pair. */
static struct ra_event ra_event __attribute__((aligned(64)));
static struct ra_event ra_event_queue[RA_EVENT_QUEUE_CAPACITY] __attribute__((aligned(64)));
static u32 ra_event_head, ra_event_tail, ra_event_count;
static u32 ra_event_seq, ra_event_overflow, ra_event_dma_fail;
static u32 ra_event_sent_seq, ra_event_sent_us, ra_event_retries;
static int ra_event_dma_id, ra_event_wait_ack;
#define RA_EVENT_ACK_TIMEOUT_US 500000u

/* Counters for the heartbeat: what this side saw, said to the
   PC every ten seconds, because a silent link cannot be told apart
   from a dead one by staring at the screen. */
static u32 ra_hb_rx = 0;  /* datagrams that reached ra_poll_pc */
static u32 ra_hb_rau = 0; /* unlock notices among them */

/* The image hash of the game's watch list, behind the host in the load
   argument; empty when the list carries none (an older client's list). */
static char ra_game_hash[RA_HASH_LEN + 1] = {0};

/* Discovery socket, kept open for the PC's messages. */
static int ra_sock = -1;

/* ---- Packet header ---------------------------------------------------
   Text header, then the raw snapshot bytes. Fields are fixed width so
   the PC client can parse them without a tokenizer, and the layout is
   computed here instead of by hand, so a field change cannot leave an
   offset stale.

     RA15 seq=000000 sz=0000 us=00000 mx=00000 rxq=000 fail=000000
          err=+000 sk=000000 lk=0000 sq=000000 ds=000000 bad=0000
          n=0000 vb=0000 pt=0 np=0 id=SLUS_210.65~~~~ <values>

   seq  packet counter            sq   snapshot number from the EE
   sz   payload size              ds   frames the EE skipped (DMA busy)
   us   last send time, us        bad  torn copies here, retried
   mx   worst send time, us       n    entries in the watch list
   rxq  receive FIFO depth        vb   value bytes in this packet
   fail send errors               pt   part index, from 0
   err  last error code           np   number of parts
   sk   sends deferred, tx busy   id   game serial, padded with '~'
   lk   link mode: speed (100/010/999) and duplex (F/H)
   rc   EE ticks the reads for this snapshot took
   fc   EE ticks between the last two VBLANKs: rc/fc is the share of a frame
   w    xeRAbora patch status: zero without patches, otherwise writes plus one

   "id" must stay last: the PC client finds the binary tail as the
   offset of " id=" plus 4 plus 15 plus one space. */
struct ra_field
{
    const char *label;
    int width;
    int off; /* filled by ra_head_build() */
};

static struct ra_field ra_fields[] = {
    {"seq", 6, 0},
    {"sz", 4, 0},
    {"us", 5, 0},
    {"mx", 5, 0},
    {"rxq", 3, 0},
    {"fail", 6, 0},
    {"err", 4, 0},
    {"sk", 6, 0},
    {"lk", 4, 0},
    {"sq", 6, 0},
    {"ds", 6, 0},
    {"bad", 4, 0},
    {"n", 4, 0},
    {"vb", 4, 0},
    {"pt", 1, 0},
    {"np", 1, 0},
    {"rc", 7, 0},
    {"fc", 7, 0},
    {"w", 4, 0},
    {"id", 15, 0},
};

#define RA_FIELD_COUNT (sizeof(ra_fields) / sizeof(ra_fields[0]))

enum ra_field_id {
    RA_F_SEQ = 0,
    RA_F_SZ,
    RA_F_US,
    RA_F_MX,
    RA_F_RXQ,
    RA_F_FAIL,
    RA_F_ERR,
    RA_F_SK,
    RA_F_LK,
    RA_F_SQ,
    RA_F_DS,
    RA_F_BAD,
    RA_F_N,
    RA_F_VB,
    RA_F_PT,
    RA_F_NP,
    RA_F_RC, /* EE ticks spent reading this snapshot */
    RA_F_FC, /* EE ticks per frame, to read rc as a share of the frame */
    RA_F_W,
    RA_F_ID,
};

#define RA_OFF(id) (ra_fields[id].off)

static int ra_head_len = 0;

/* Value bytes per packet. Derived from the real header length so a
   header change can never silently truncate the tail. */
static u32 ra_chunk = RA_SNAP_CHUNK_BYTES;

/* Serial as-is, padded with '~'. Not '_': serials contain underscores
   (SLUS_210.65). */
static void ra_id_put(const char *src)
{
    int i;

    for (i = 0; i < 15; i++) {
        char c = src[i];

        ra_payload[RA_OFF(RA_F_ID) + i] =
            (c >= 0x20 && c < 0x7F) ? (u8)c : (u8)'~';
    }
}

static void ra_head_build(void)
{
    static const char tag[] = "RA15";
    int pos = 0;
    unsigned int i;
    int j;

    for (j = 0; tag[j] != '\0'; j++)
        ra_payload[pos++] = (u8)tag[j];

    for (i = 0; i < RA_FIELD_COUNT; i++) {
        const char *l = ra_fields[i].label;

        ra_payload[pos++] = ' ';
        for (j = 0; l[j] != '\0'; j++)
            ra_payload[pos++] = (u8)l[j];
        ra_payload[pos++] = '=';

        ra_fields[i].off = pos;
        for (j = 0; j < ra_fields[i].width; j++)
            ra_payload[pos++] = '0';
    }

    ra_payload[pos++] = ' ';
    ra_head_len = pos;

    ra_chunk = (u32)(RA_PAYLOAD - ra_head_len);
    if (ra_chunk > RA_SNAP_CHUNK_BYTES)
        ra_chunk = RA_SNAP_CHUNK_BYTES;

    ra_id_put(ra_game_id);
}

/* ---- Formatting helpers (no libc in this module) ---------------------- */

static void ra_fmt(u8 *dst, u32 v, int width)
{
    int i;

    for (i = width - 1; i >= 0; i--) {
        dst[i] = (u8)('0' + (v % 10));
        v /= 10;
    }
}

static void ra_fmt_err(u8 *dst, int v)
{
    u32 a;

    if (v < 0) {
        dst[0] = '-';
        a = (u32)(-v);
    } else {
        dst[0] = '+';
        a = (u32)v;
    }

    ra_fmt(dst + 1, a, 3);
}

/* Parses `len` hex digits at s[off]. Returns 0 on a bad digit. */
static u32 ra_hex_at(const char *s, int off, int len)
{
    u32 v = 0;
    int i;

    for (i = 0; i < len; i++) {
        char c = s[off + i];

        v <<= 4;
        if (c >= '0' && c <= '9')
            v |= (u32)(c - '0');
        else if (c >= 'A' && c <= 'F')
            v |= (u32)(c - 'A' + 10);
        else if (c >= 'a' && c <= 'f')
            v |= (u32)(c - 'a' + 10);
        else
            return 0;
    }

    return v;
}

/* Writes "a.b.c.d" for an address in network byte order. Returns length. */
/* Eight hex digits. */
static void ra_fmt_hex8(char *dst, u32 v)
{
    static const char hex[] = "0123456789abcdef";
    int i;

    for (i = 7; i >= 0; i--) {
        dst[i] = hex[v & 0xF];
        v >>= 4;
    }
}

static int ra_fmt_ip(char *dst, u32 ip)
{
    int pos = 0, k;

    for (k = 0; k < 4; k++) {
        u32 o = (ip >> (8 * k)) & 0xFF;

        if (k > 0)
            dst[pos++] = '.';
        if (o >= 100)
            dst[pos++] = (char)('0' + o / 100);
        if (o >= 10)
            dst[pos++] = (char)('0' + (o / 10) % 10);
        dst[pos++] = (char)('0' + o % 10);
    }

    dst[pos] = '\0';

    return pos;
}

/* IPv4 header checksum: one's complement sum of 16-bit words. */
static u16 ra_ip_checksum(const u8 *hdr, int len)
{
    u32 sum = 0;
    int i;

    for (i = 0; i < len; i += 2)
        sum += ((u32)hdr[i] << 8) | hdr[i + 1];

    while (sum >> 16)
        sum = (sum & 0xFFFF) + (sum >> 16);

    return (u16)(~sum);
}

static u32 ra_usec_delta(iop_sys_clock_t *from, iop_sys_clock_t *to)
{
    iop_sys_clock_t d;
    u32 sec = 0, usec = 0;

    d.hi = 0;
    d.lo = to->lo - from->lo;
    SysClock2USec(&d, &sec, &usec);

    return sec * 1000000 + usec;
}

/* ---- Frame headers, filled once ---------------------------------------- */

static void ra_frame_init(void)
{
    USE_SMAP_EMAC3_REGS;
    u32 mac_hi, mac_lo;
    u16 total_len = RA_IP_HLEN + RA_UDP_HLEN + RA_PAYLOAD;
    u16 udp_len = RA_UDP_HLEN + RA_PAYLOAD;
    u16 csum;
    u8 *e = ra_frame;
    u8 *ip = &ra_frame[RA_ETH_HLEN];
    u8 *udp = &ra_frame[RA_ETH_HLEN + RA_IP_HLEN];
    int i;

    ra_head_build();

    /* Ethernet. Own MAC from the controller, as SMAPGetMACAddress() does. */
    for (i = 0; i < 6; i++)
        e[i] = ra_dst_mac[i];

    mac_hi = SMAP_EMAC3_GET32(SMAP_R_EMAC3_ADDR_HI);
    mac_lo = SMAP_EMAC3_GET32(SMAP_R_EMAC3_ADDR_LO);
    e[6] = (u8)(mac_hi >> 8);
    e[7] = (u8)mac_hi;
    e[8] = (u8)(mac_lo >> 24);
    e[9] = (u8)(mac_lo >> 16);
    e[10] = (u8)(mac_lo >> 8);
    e[11] = (u8)mac_lo;

    e[12] = 0x08; /* EtherType IPv4 */
    e[13] = 0x00;

    /* IPv4. No fragmentation, so identification stays zero. */
    ip[0] = 0x45; /* version 4, 5 words */
    ip[1] = 0x00; /* TOS */
    ip[2] = (u8)(total_len >> 8);
    ip[3] = (u8)total_len;
    ip[4] = 0x00; /* identification */
    ip[5] = 0x00;
    ip[6] = 0x00; /* flags, fragment offset */
    ip[7] = 0x00;
    ip[8] = 64;    /* TTL */
    ip[9] = 17;    /* UDP */
    ip[10] = 0x00; /* checksum, below */
    ip[11] = 0x00;
    /* Network byte order already: the low byte in memory is the first octet. */
    ip[12] = (u8)(ra_src_ip);
    ip[13] = (u8)(ra_src_ip >> 8);
    ip[14] = (u8)(ra_src_ip >> 16);
    ip[15] = (u8)(ra_src_ip >> 24);
    ip[16] = (u8)(ra_dst_ip);
    ip[17] = (u8)(ra_dst_ip >> 8);
    ip[18] = (u8)(ra_dst_ip >> 16);
    ip[19] = (u8)(ra_dst_ip >> 24);

    csum = ra_ip_checksum(ip, RA_IP_HLEN);
    ip[10] = (u8)(csum >> 8);
    ip[11] = (u8)csum;

    /* UDP. The checksum is optional in IPv4 and left at zero. */
    udp[0] = (u8)(RA_SRC_PORT >> 8);
    udp[1] = (u8)RA_SRC_PORT;
    udp[2] = (u8)(RA_DST_PORT >> 8);
    udp[3] = (u8)RA_DST_PORT;
    udp[4] = (u8)(udp_len >> 8);
    udp[5] = (u8)udp_len;
    udp[6] = 0x00;
    udp[7] = 0x00;

    /* Payload padding. */
    for (i = ra_head_len; i < RA_PAYLOAD - 1; i++)
        ra_payload[i] = '.';
    ra_payload[RA_PAYLOAD - 1] = '\n';

    ra_fmt(&ra_payload[RA_OFF(RA_F_SZ)], RA_PAYLOAD, 4);

    /* Link mode as negotiated by the driver. 10 Mbit or half duplex
       would explain collisions with incoming traffic. */
    {
        u32 mode1 = SMAP_EMAC3_GET32(SMAP_R_EMAC3_MODE1);
        u32 media = mode1 & SMAP_E3_MEDIA_MSK;
        u8 *lk = &ra_payload[RA_OFF(RA_F_LK)];

        if (media == SMAP_E3_MEDIA_100M) {
            lk[0] = '1';
            lk[1] = '0';
            lk[2] = '0';
        } else if (media == SMAP_E3_MEDIA_10M) {
            lk[0] = '0';
            lk[1] = '1';
            lk[2] = '0';
        } else {
            lk[0] = '9';
            lk[1] = '9';
            lk[2] = '9';
        }

        lk[3] = (mode1 & SMAP_E3_FDX_ENABLE) ? 'F' : 'H';
    }
}

/* Whether the transmitter is busy. GNP_0 in TxMODE0 stays set until the
   controller has finished the previous frame; SMAPSendPacket() would
   busy-wait on it. */
static int ra_tx_busy(void)
{
    USE_SMAP_EMAC3_REGS;

    return (SMAP_EMAC3_GET(SMAP_R_EMAC3_TxMODE0) & SMAP_E3_TX_GNP_0) != 0;
}

/* Passive mode must not consume the game's RX descriptors. A bounded raw ARP
   request lets the existing receive stack learn a separate companion's MAC. */
static int ra_request_mac(u32 ip)
{
    USE_SMAP_EMAC3_REGS;
    static u8 frame[60] __attribute__((aligned(16)));
    u32 hi, lo;
    int i;

    if (ra_tx_busy())
        return 0;
    for (i = 0; i < (int)sizeof(frame); i++)
        frame[i] = i < 6 ? 0xff : 0;
    hi = SMAP_EMAC3_GET32(SMAP_R_EMAC3_ADDR_HI);
    lo = SMAP_EMAC3_GET32(SMAP_R_EMAC3_ADDR_LO);
    frame[6] = hi >> 8;
    frame[7] = hi;
    frame[8] = lo >> 24;
    frame[9] = lo >> 16;
    frame[10] = lo >> 8;
    frame[11] = lo;
    frame[12] = 0x08;
    frame[13] = 0x06;
    frame[15] = 1;    // Ethernet
    frame[16] = 0x08; // IPv4
    frame[18] = 6;
    frame[19] = 4;
    frame[21] = 1; // request
    for (i = 0; i < 6; i++)
        frame[22 + i] = frame[6 + i];
    for (i = 0; i < 4; i++) {
        frame[28 + i] = ra_src_ip >> (i * 8);
        frame[38 + i] = ip >> (i * 8);
    }
    return SMAPSendPacketRA(frame, sizeof(frame)) >= 0;
}

/* ---- Monotonic clock & shared SMB RX ownership check ------------------ */

static u32 ra_now_us(void)
{
    iop_sys_clock_t clk;
    u32 sec = 0, usec = 0;

    GetSystemTime(&clk);
    SysClock2USec(&clk, &sec, &usec);
    return sec * 1000000U + usec;
}

static int ra_smb_rx_busy(void)
{
    USE_SMAP_REGS;

    ra_rxq = SMAP_REG8(SMAP_R_RXFIFO_FRAME_CNT);
    return (!ra_rx_in_game && ra_rxq != 0);
}

/* ---- Bounded ACK FIFO + Dedicated RAH1 / RAI1 Slots ------------------- */

#define RA_CTL_MAX         64
#define RA_ACK_Q_SIZE      4
#define RA_MP_FAIR_BURST   2       /* Max διαδοχικά fragments πριν δοθεί σειρά σε control */
#define RA_MP_DEADLINE_US  50000U  /* Monotonic deadline εκκρεμούς snapshot (50 ms) */
#define RA_CTL_DEADLINE_US 500000U /* Monotonic deadline εκκρεμούς control packet (500 ms) */

typedef struct {
    u8  frame[RA_HDR_LEN + RA_CTL_MAX] __attribute__((aligned(16)));
    u16 len;
    u8  pending;
    u32 enqueue_us;
} ra_ctl_slot_t;

static ra_ctl_slot_t ra_ack_q[RA_ACK_Q_SIZE];
static u8  ra_ack_head = 0;
static u8  ra_ack_tail = 0;
static u8  ra_ack_count = 0;
static u32 ra_ack_overflow = 0;
static u8 ra_ctl_turn = 0;

static ra_ctl_slot_t ra_ctl_rah;
static ra_ctl_slot_t ra_ctl_rai;

static void ra_ctl_build_frame(ra_ctl_slot_t *s, const char *msg, int len, u32 now_us)
{
    u8 *ip = &s->frame[RA_ETH_HLEN];
    u8 *udp = &s->frame[RA_ETH_HLEN + RA_IP_HLEN];
    u16 total_len, udp_len, csum;
    int i;

    for (i = 0; i < RA_HDR_LEN; i++)
        s->frame[i] = ra_frame[i];
    for (i = 0; i < len; i++)
        s->frame[RA_HDR_LEN + i] = (u8)msg[i];
    while (RA_HDR_LEN + len < 60)
        s->frame[RA_HDR_LEN + len++] = ' ';

    total_len = (u16)(RA_IP_HLEN + RA_UDP_HLEN + len);
    ip[2] = (u8)(total_len >> 8);
    ip[3] = (u8)total_len;
    ip[10] = 0;
    ip[11] = 0;
    csum = ra_ip_checksum(ip, RA_IP_HLEN);
    ip[10] = (u8)(csum >> 8);
    ip[11] = (u8)csum;

    udp_len = (u16)(RA_UDP_HLEN + len);
    udp[4] = (u8)(udp_len >> 8);
    udp[5] = (u8)udp_len;
    udp[6] = 0;
    udp[7] = 0;

    s->len = (u16)(RA_HDR_LEN + len);
    s->pending = 1;
    s->enqueue_us = now_us;
}

/* Μόνο enqueue — ποτέ spin, ποτέ απευθείας TX εκτός scheduler/SMB RX check */
static void ra_ctl_send(const char *msg, int len)
{
    u32 now_us;

    if (len <= 0 || len > RA_CTL_MAX)
        return;

    now_us = ra_now_us();

    if (len >= 4 && msg[0] == 'R' && msg[1] == 'A' && msg[2] == 'K' && msg[3] == '1') {
        if (ra_ack_count >= RA_ACK_Q_SIZE) {
            ra_ack_overflow++;
            ra_fail++;
            ra_err = -2;
            return;
        }
        ra_ctl_build_frame(&ra_ack_q[ra_ack_head], msg, len, now_us);
        ra_ack_head = (u8)((ra_ack_head + 1U) % RA_ACK_Q_SIZE);
        ra_ack_count++;
    } else if (len >= 4 && msg[0] == 'R' && msg[1] == 'A' && msg[2] == 'H' && msg[3] == '1') {
        ra_ctl_build_frame(&ra_ctl_rah, msg, len, now_us);
    } else if (len >= 4 && msg[0] == 'R' && msg[1] == 'A' && msg[2] == 'I' && msg[3] == '1') {
        ra_ctl_build_frame(&ra_ctl_rai, msg, len, now_us);
    }
}

static int ra_ctl_has_pending(void)
{
    return (ra_ack_count > 0U || ra_ctl_rah.pending || ra_ctl_rai.pending);
}

static void ra_ctl_expire(u32 now_us)
{
    while (ra_ack_count > 0U) {
        ra_ctl_slot_t *s = &ra_ack_q[ra_ack_tail];
        if ((u32)(now_us - s->enqueue_us) < RA_CTL_DEADLINE_US)
            break;
        s->pending = 0;
        ra_ack_tail = (u8)((ra_ack_tail + 1U) % RA_ACK_Q_SIZE);
        ra_ack_count--;
        ra_fail++;
        ra_err = -4;
    }
    if (ra_ctl_rah.pending && (u32)(now_us - ra_ctl_rah.enqueue_us) >= RA_CTL_DEADLINE_US) {
        ra_ctl_rah.pending = 0;
        ra_fail++;
        ra_err = -4;
    }
    if (ra_ctl_rai.pending && (u32)(now_us - ra_ctl_rai.enqueue_us) >= RA_CTL_DEADLINE_US) {
        ra_ctl_rai.pending = 0;
        ra_fail++;
        ra_err = -4;
    }
}

/* Επιστρέφει 1 αν στάλθηκε πακέτο στο SMAPSendPacketRA, 0 διαφορετικά */
static int ra_ctl_try_send_slot(ra_ctl_slot_t *s, int is_ack)
{
    int ret;

    if (ra_smb_rx_busy() || ra_tx_busy()) {
        ra_skip++;
        return 0;
    }

    ret = SMAPSendPacketRA(s->frame, s->len);
    if (ret >= 0) {
        s->pending = 0;
        if (is_ack) {
            ra_ack_tail = (u8)((ra_ack_tail + 1U) % RA_ACK_Q_SIZE);
            ra_ack_count--;
        }
        return 1;
    }
    if (ret == -2 || ret == -4) {
        ra_skip++;
        return 0;
    }
    s->pending = 0;
    if (is_ack) {
        ra_ack_tail = (u8)((ra_ack_tail + 1U) % RA_ACK_Q_SIZE);
        ra_ack_count--;
    }
    ra_fail++;
    ra_err = ret;
    return 0;
}

static int ra_ctl_drain(u32 now_us)
{
    ra_ctl_expire(now_us);
    /* Rotate across ACK, heartbeat and identity so a sustained ACK stream
       cannot indefinitely hide the other classes. Preserve ACK FIFO order. */
    unsigned int i;
    for (i = 0; i < 3U; i++) {
        unsigned int cls = (ra_ctl_turn + i) % 3U;
        ra_ctl_slot_t *slot = NULL;
        if (cls == 0U && ra_ack_count > 0U)
            slot = &ra_ack_q[ra_ack_tail];
        else if (cls == 1U && ra_ctl_rah.pending)
            slot = &ra_ctl_rah;
        else if (cls == 2U && ra_ctl_rai.pending)
            slot = &ra_ctl_rai;
        if (slot != NULL) {
            int sent = ra_ctl_try_send_slot(slot, cls == 0U);
            if (sent || !slot->pending)
                ra_ctl_turn = (u8)((cls + 1U) % 3U);
            return sent;
        }
    }
    return 0;
}

/* ---- Sending one snapshot ---------------------------------------------- */

/* The snapshot is copied out whole before it is split into packets.
   Otherwise the EE could land the next frame between two sends and the
   parts would describe different moments; a condition such as
   "A == 1 and B == 2 in the same frame" would fire on a mix. */
static u8 ra_stage[RA_SNAP_MAX_BYTES] __attribute__((aligned(4)));

/* Byte loops took the IOP most of a millisecond per snapshot; words when
   both sides share alignment, halfwords when they share parity. */
static void ra_copy(u8 *d, const u8 *src, u32 n)
{
    u32 i = 0;

    if ((((u32)d ^ (u32)src) & 3) == 0) {
        while (i < n && ((u32)(d + i) & 3) != 0) {
            d[i] = src[i];
            i++;
        }
        for (; i + 4 <= n; i += 4)
            *(u32 *)(d + i) = *(const u32 *)(src + i);
    } else if ((((u32)d ^ (u32)src) & 1) == 0) {
        if (i < n && ((u32)(d + i) & 1) != 0) {
            d[i] = src[i];
            i++;
        }
        for (; i + 2 <= n; i += 2)
            *(u16 *)(d + i) = *(const u16 *)(src + i);
    }
    for (; i < n; i++)
        d[i] = src[i];
}

/* ---- Pending Multipart Snapshot State Machine ------------------------- */

static u8  ra_mp_active = 0;
static u8  ra_mp_burst = 0;
static u32 ra_mp_start_us = 0;
static u32 ra_mp_sq = 0;
static u32 ra_mp_nb = 0;
static u32 ra_mp_parts = 1;
static u32 ra_mp_next_part = 0;

static void ra_mp_expire(u32 now_us)
{
    if (ra_mp_active && (u32)(now_us - ra_mp_start_us) >= RA_MP_DEADLINE_US) {
        ra_mp_active = 0;
        ra_fail++;
        ra_err = -4;
    }
}

/* Επιστρέφει 1 αν στάλθηκε fragment, 0 αν έγινε defer/skip/error */
static int ra_send_one(u32 now_us)
{
    iop_sys_clock_t t0, t1;
    u32 off, len;
    int ret;

    ra_mp_expire(now_us);

    if (ra_smb_rx_busy() || ra_tx_busy()) {
        ra_skip++;
        return 0;
    }

    if (!ra_mp_active) {
        u32 nb = 0, sq = 0;

        ra_fmt(&ra_payload[RA_OFF(RA_F_US)], ra_us, 5);
        ra_fmt(&ra_payload[RA_OFF(RA_F_MX)], ra_us_max, 5);
        ra_fmt(&ra_payload[RA_OFF(RA_F_RXQ)], ra_rxq, 3);
        ra_fmt(&ra_payload[RA_OFF(RA_F_FAIL)], ra_fail, 6);
        ra_fmt_err(&ra_payload[RA_OFF(RA_F_ERR)], ra_err);
        ra_fmt(&ra_payload[RA_OFF(RA_F_SK)], ra_skip, 6);

        if (ra_snap != NULL) {
            sq = ra_snap->seq;
            if (ra_snap->magic == RA_SNAP_MAGIC) {
                const u8 *src = (const u8 *)ra_snap + RA_SNAP_HDR;
                u32 tail;

                nb = ra_snap->bytes;
                if (nb > RA_SNAP_MAX_BYTES) {
                    ra_snap_bad++;
                    return 0;
                }

                ra_copy(ra_stage, src, nb);
                ra_fmt(&ra_payload[RA_OFF(RA_F_SQ)], sq, 6);
                ra_fmt(&ra_payload[RA_OFF(RA_F_DS)], ra_snap->dma_skip, 6);
                ra_fmt(&ra_payload[RA_OFF(RA_F_N)], ra_snap->count, 4);
                ra_fmt(&ra_payload[RA_OFF(RA_F_RC)], ra_snap->read_cycles > 9999999 ? 9999999 : ra_snap->read_cycles, 7);
                ra_fmt(&ra_payload[RA_OFF(RA_F_FC)], ra_snap->frame_cycles > 9999999 ? 9999999 : ra_snap->frame_cycles, 7);
                ra_fmt(&ra_payload[RA_OFF(RA_F_W)], ra_snap->pad[0] > 9999 ? 9999 : ra_snap->pad[0], 4);
                ra_id_put((const char *)ra_snap->game_id);
                tail = *(volatile u32 *)((const u8 *)ra_snap + RA_SNAP_TRAILER_OFF(nb));
                if (tail != sq || ra_snap->seq != sq || ra_snap->magic != RA_SNAP_MAGIC) {
                    ra_snap_bad++;
                    return 0;
                }
            } else {
                ra_snap_bad++;
            }
        }

        ra_fmt(&ra_payload[RA_OFF(RA_F_BAD)], ra_snap_bad, 4);

        ra_mp_sq = sq;
        ra_mp_nb = nb;
        ra_mp_parts = (nb > 0) ? ((nb + ra_chunk - 1) / ra_chunk) : 1;
        if (ra_mp_parts > RA_SNAP_PARTS) {
            ra_snap_bad++;
            return 0;
        }
        ra_mp_next_part = 0;
        ra_mp_start_us = now_us;
        ra_mp_active = 1;
    }

    off = ra_mp_next_part * ra_chunk;
    len = ra_mp_nb > off ? ra_mp_nb - off : 0;
    if (len > ra_chunk)
        len = ra_chunk;

    ra_fmt(&ra_payload[RA_OFF(RA_F_SEQ)], ra_seq, 6);
    ra_fmt(&ra_payload[RA_OFF(RA_F_VB)], len, 4);
    ra_fmt(&ra_payload[RA_OFF(RA_F_PT)], ra_mp_next_part, 1);
    ra_fmt(&ra_payload[RA_OFF(RA_F_NP)], ra_mp_parts, 1);
    ra_copy(&ra_payload[ra_head_len], &ra_stage[off], len);

    GetSystemTime(&t0);
    ret = SMAPSendPacketRA(ra_frame, RA_FRAME_LEN);
    GetSystemTime(&t1);

    ra_us = ra_usec_delta(&t0, &t1);
    if (ra_us > ra_us_max)
        ra_us_max = ra_us;

    if (ret >= 0) {
        ra_seq++;
        ra_mp_next_part++;
        if (ra_mp_next_part >= ra_mp_parts) {
            if (ra_mp_nb > 0) {
                ra_sent_sq = ra_mp_sq;
                ra_sent_any = 1;
            }
            ra_mp_active = 0;
        }
        return 1;
    }

    if (ret == -2 || ret == -4) {
        ra_skip++;
        return 0;
    }

    ra_mp_active = 0;
    ra_fail++;
    ra_err = ret;
    return 0;
}


/* At most one successfully queued packet per poll. If both classes are
   pending, permit two data fragments then one control packet, including
   between snapshots. A failed send is not counted as service. */
static int ra_schedule_tx(u32 now_us, int pending, u32 iter, u32 *idle)
{
    int data_due, ctl_due, sent = 0;
    ra_mp_expire(now_us);
    ra_ctl_expire(now_us);
    if (pending == 0 && *idle < RA_KEEPALIVE_TICKS)
        ++*idle;
    data_due = ra_mp_active || pending > 0 ||
               (pending < 0 && iter % RA_IDLE_TICKS == 0) ||
               (pending == 0 && *idle >= RA_KEEPALIVE_TICKS);
    ctl_due = ra_ctl_has_pending();
    if (ctl_due && (!data_due || ra_mp_burst >= RA_MP_FAIR_BURST)) {
        sent = ra_ctl_drain(now_us);
        if (sent) {
            ra_mp_burst = 0;
            return 1;
        }
        ctl_due = 0; /* don't retry the same control in this poll */
    }
    if (data_due && ra_send_one(now_us)) {
        *idle = 0;
        if (ra_mp_burst < RA_MP_FAIR_BURST)
            ra_mp_burst++;
        return 1;
    }
    if (ctl_due && ra_ctl_drain(now_us)) {
        ra_mp_burst = 0;
        return 1;
    }
    return 0;
}

/* -1: no snapshot to speak of; 1: one the PC has not seen; 0: sent already. */
static int ra_snap_pending(void)
{
    if (ra_snap == NULL || ra_snap->magic != RA_SNAP_MAGIC)
        return -1;
    return (!ra_sent_any || ra_snap->seq != ra_sent_sq) ? 1 : 0;
}

/* ---- Discovery --------------------------------------------------------- */

#define RA_DISC_POLL_US 50000              /* poll interval for the reply */
#define RA_DISC_POLLS   20                 /* 20 * 50 ms = 1 s per attempt */
#define RA_DISC_FAST    10                 /* attempts at 1 s intervals */
#define RA_DISC_SLOW_US (30 * 1000 * 1000) /* then one attempt every 30 s */

/* Discovery elapsed time (retained for bounded diagnostic accounting). */
static u32 ra_disc_us = 0;

/* Broadcasts "RAP1 <own-ip> <port>" and waits for "RAO1".

   Own address is in the text because the PC client may run inside a
   container behind NAT, which rewrites the source address; the client
   replies to the address in the packet. The port is the telemetry
   source port, so the reply lands on this socket.

   Returns 1 once both the PC's IP and MAC are known, 0 only if no
   socket could be opened. There is no timeout: while the PC is silent
   the query repeats, first every second, then every 30 seconds. */
static int ra_resolve_mac(u32 ip)
{
    if (etharp_lookup_mac(ip, ra_dst_mac))
        return 1;
    /* Routed packets use the next hop's MAC, never the remote peer's. */
    return ra_gateway_ip != 0 && ra_netmask_ip != 0 &&
           ((ip ^ ra_src_ip) & ra_netmask_ip) != 0 &&
           etharp_lookup_mac(ra_gateway_ip, ra_dst_mac);
}

static int ra_discover(void)
{
    struct sockaddr_in me, to, from;
    socklen_t fromlen;
    char req[48], rx[192];
    int bridge_found = 0, arp_requested = 0;
    int s, on = 1, len, tries = 0, w, got;

    /* Caduceus has a single configured companion host, shared with its paired
       browser. A missing address must not cause a broadcast to an arbitrary PC.
       Xerabora's existing automatic LAN discovery remains unchanged. */
    if ((ra_caduceus || ra_host_pinned) &&
        (ra_server_ip == 0 || ra_server_ip == INADDR_BROADCAST))
        return 0;

    /* SMB owns the receive stack while loading/streaming the ISO. Never open
       or poll a discovery socket in that mode. Use the stack's ARP table,
       requesting a missing companion/next hop once without consuming RX.
       Missing host/MAC disables telemetry rather than disturbing the game. */
    if (!ra_rx_in_game) {
        if (ra_server_ip == 0 || ra_server_ip == INADDR_BROADCAST)
            return 0;
        for (tries = 0; tries < RA_DISC_POLLS; tries++) {
            int have_mac = ra_resolve_mac(ra_server_ip);
            if (have_mac) {
                ra_dst_ip = ra_server_ip;
                return 1;
            }
            u32 nextHop = ra_server_ip;
            if (ra_netmask_ip != 0 && ((ra_server_ip ^ ra_src_ip) & ra_netmask_ip) != 0) {
                if (ra_gateway_ip == 0)
                    return 0;
                nextHop = ra_gateway_ip;
            }
            if (!arp_requested)
                arp_requested = ra_request_mac(nextHop);
            DelayThread(RA_DISC_POLL_US);
        }
        return 0;
    }

    s = lwip_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s < 0)
        return 0;

    lwip_setsockopt(s, SOL_SOCKET, SO_BROADCAST, &on, sizeof(on));

    me.sin_family = AF_INET;
    me.sin_port = htons(RA_SRC_PORT);
    me.sin_addr.s_addr = INADDR_ANY;
    if (lwip_bind(s, (struct sockaddr *)&me, sizeof(me)) < 0) {
        lwip_close(s);
        return 0;
    }

    to.sin_family = AF_INET;
    to.sin_port = htons(RA_DST_PORT);
    to.sin_addr.s_addr = (ra_caduceus || ra_host_pinned) ? ra_server_ip : INADDR_BROADCAST;

    req[0] = 'R';
    req[1] = 'A';
    req[2] = 'P';
    req[3] = '1';
    req[4] = ' ';
    len = 5 + ra_fmt_ip(&req[5], ra_src_ip);
    req[len++] = ' ';
    ra_fmt((u8 *)&req[len], RA_SRC_PORT, 5);
    len += 5;
    req[len] = '\0';

    for (;;) {
        if (ra_caduceus && !bridge_found) {
            to.sin_port = htons(RA_CADUCEUS_PORT);
            lwip_sendto(s, RA_CADUCEUS_PROBE, sizeof(RA_CADUCEUS_PROBE) - 1, 0,
                        (struct sockaddr *)&to, sizeof(to));
        } else {
            to.sin_port = htons(RA_DST_PORT);
            lwip_sendto(s, req, len, 0, (struct sockaddr *)&to, sizeof(to));
        }

        for (w = 0; w < RA_DISC_POLLS; w++) {
            DelayThread(RA_DISC_POLL_US);
            ra_disc_us += RA_DISC_POLL_US;

            /* Eight arguments: SMSTCPIP's recvfrom splits an SMB header
               from the payload. We want the whole datagram in rx. */
            fromlen = sizeof(from);
            got = lwip_recvfrom(s, NULL, 0, rx, sizeof(rx) - 1, MSG_DONTWAIT,
                                (struct sockaddr *)&from, &fromlen);

            if (ra_caduceus && !bridge_found) {
                if (got > 0) {
                    rx[got] = '\0';
                    if (from.sin_port == htons(RA_CADUCEUS_PORT) &&
                        from.sin_addr.s_addr == ra_server_ip &&
                        raCaduceusSessionReply(rx, RA_PROBE_HASH) == 0) {
                        bridge_found = 1;
                        tries = -1;
                        to.sin_addr.s_addr = from.sin_addr.s_addr;
                        break;
                    }
                }
                continue;
            }
            if (got < 8)
                continue; /* recvfrom may not have populated from on failure */
            if ((ra_caduceus || ra_host_pinned) &&
                from.sin_addr.s_addr != to.sin_addr.s_addr)
                continue;
            /* A syntactically similar RAO1 error is not a verified peer.
               Require the successful discovery reply in both RA modes. */
            if (got >= 8 && raClientStarts(rx, "RAO1 OK ")) {
                u32 ip = from.sin_addr.s_addr;

                /* The reply came through the stack, so the stack has
                   already recorded the sender's IP/MAC pair. An IP
                   without a MAC is useless: a frame with no destination
                   would vanish silently. Keep asking in that case. */
                if (ip != 0 && ip != INADDR_BROADCAST && ra_resolve_mac(ip)) {
                    ra_dst_ip = ip;
                    ra_sock = s; /* kept open: the PC's unlock notices arrive here */
                    return 1;
                }
            }
        }

        tries++;
        if (tries >= RA_DISC_FAST) {
            if (!ra_rx_in_game) {
                lwip_close(s);
                return 0;
            }
            DelayThread(RA_DISC_SLOW_US);
            if (ra_disc_us < 0xF0000000)
                ra_disc_us += RA_DISC_SLOW_US;
        }
    }
}

/* ---- Messages from the PC ---------------------------------------------- */

/* Decimal digits at s, stopping at the first non-digit. */
static u32 ra_dec_at(const char *s, int max)
{
    u32 v = 0;
    int i;

    for (i = 0; i < max && s[i] >= '0' && s[i] <= '9'; i++) {
        u32 digit = (u32)(s[i] - '0');
        if (v > (0xFFFFFFFFu - digit) / 10)
            return 0;
        v = v * 10 + digit;
    }

    return v;
}

/* Only the PC this console discovered may end the game or announce an
   unlock; any other host on the LAN could otherwise forge both. ip is
   the IPv4 source address in wire order. */
static int ra_from_pc(const u8 *ip)
{
    return ((u32)ip[0] | (u32)ip[1] << 8 | (u32)ip[2] << 16 | (u32)ip[3] << 24) == ra_dst_ip;
}

/* ---- Network gamepad ---------------------------------------------------
   xeRAbora 2.3.0 (hacan359): the last "RAJ1" state from the PC, kept as the
   DualShock 2 report the pad emulator hands to the game: buttons
   active-low, sticks RX RY LX LY, twelve pressures. net_pademu reads it
   through export 5. States are taken only after the 30 s hold-off, when
   this thread first reads from the network; until then the real pads
   keep the port. */
#define RA_PAD_LEN         18
#define RA_PAD_HOLD_TICKS  750 /* 3 s without a state: the PC's pad is gone */
#define RA_PAD_FRESH_TICKS 125 /* 500 ms without a state releases every button */

static u8 ra_pad[RA_PAD_LEN];
static volatile int ra_pad_ttl = 0; /* counts down from RA_PAD_HOLD_TICKS */
static u32 ra_pad_seq = 0;

/* Set by the pad emulator's first read. Until then no state is taken:
   without net_pademu nothing would ever read it. */
static volatile int ra_pad_wanted = 0;

/* Pressure bytes 6..17 in report order, each with its button bit. */
static const u16 ra_pad_pressure_bit[12] = {
    0x0020, 0x0080, 0x0010, 0x0040, /* right, left, up, down */
    0x1000, 0x2000, 0x4000, 0x8000, /* triangle, circle, cross, square */
    0x0400, 0x0800, 0x0100, 0x0200, /* L1, R1, L2, R2 */
};

/* "RAJ1 <seq:8> <buttons:4> <lx:2><ly:2><rx:2><ry:2>", hex. Buttons
   arrive in libpad order with a set bit for a pressed button. The two
   copies of each datagram (unicast and broadcast) share a seq; while the
   state is fresh, duplicate and older sequences are dropped. After
   RA_PAD_FRESH_TICKS of silence, a remounted PAD tab or restarted PC
   starts a new sequence baseline without dropping the 3 s port hold. */
static void ra_pad_take(const char *rx, int got)
{
    u8 rep[RA_PAD_LEN];
    u32 seq, b;
    int i, state;

    /* From a share the game's stream owns the receive ring and the PC's
       messages arrive only as an occasional notice: no gamepad there. */
    if (got < 27 || !ra_pad_wanted || !ra_rx_in_game)
        return;

    seq = ra_hex_at(rx, 5, 8);
    if (ra_pad_ttl > RA_PAD_HOLD_TICKS - RA_PAD_FRESH_TICKS) {
        u32 diff = seq - ra_pad_seq;
        if (diff == 0 || diff >= 0x80000000u)
            return;
    }

    b = ra_hex_at(rx, 14, 4);
    rep[0] = (u8)(~b & 0xFF);
    rep[1] = (u8)((~b >> 8) & 0xFF);
    rep[2] = (u8)ra_hex_at(rx, 23, 2); /* RX */
    rep[3] = (u8)ra_hex_at(rx, 25, 2); /* RY */
    rep[4] = (u8)ra_hex_at(rx, 19, 2); /* LX */
    rep[5] = (u8)ra_hex_at(rx, 21, 2); /* LY */
    for (i = 0; i < 12; i++)
        rep[6 + i] = (b & ra_pad_pressure_bit[i]) ? 0xFF : 0x00;

    CpuSuspendIntr(&state);
    for (i = 0; i < RA_PAD_LEN; i++)
        ra_pad[i] = rep[i];
    ra_pad_seq = seq;
    ra_pad_ttl = RA_PAD_HOLD_TICKS;
    CpuResumeIntr(state);
}

/* Export 5: copies the gamepad state into dst. A neutral pad once the PC
   has been quiet for RA_PAD_FRESH_TICKS. Returns 2 while the state is
   fresh, 1 while the PC's pad is quiet but still counted as plugged in,
   0 when there is none. */
int ra_pad_read(u8 *dst, int size)
{
    int state, fresh, held, i;

    if (size > RA_PAD_LEN)
        size = RA_PAD_LEN;

    ra_pad_wanted = 1;

    CpuSuspendIntr(&state);
    held = ra_pad_ttl > 0;
    fresh = ra_pad_ttl > RA_PAD_HOLD_TICKS - RA_PAD_FRESH_TICKS;
    for (i = 0; i < size; i++) {
        if (fresh)
            dst[i] = ra_pad[i];
        else if (i < 2)
            dst[i] = 0xFF;
        else if (i < 6)
            dst[i] = 0x80;
        else
            dst[i] = 0x00;
    }
    CpuResumeIntr(state);

    return fresh ? 2 : held;
}

/* Send the existing control acknowledgement only when an event DMA starts,
   or immediately with a negative status when the bounded queue rejects it. */
static void ra_event_send_ack(u32 seq, int status)
{
    char ack[48];
    int n = 0;

    ack[n++] = 'R';
    ack[n++] = 'A';
    ack[n++] = 'K';
    ack[n++] = '1';
    ack[n++] = ' ';
    ra_fmt((u8 *)&ack[n], seq, 6);
    n += 6;
    ack[n++] = ' ';
    ra_fmt_hex8(&ack[n], ra_ee_event);
    n += 8;
    ack[n++] = ' ';
    ra_fmt_err((u8 *)&ack[n], status);
    n += 4;
    ack[n] = '\0';
    ra_ctl_send(ack, n);
}

/* Returns 1 when queued, -2 when full, -3 when the EE transport is absent.
   Sequence numbers advance for rejected events too, so diagnostics expose gaps. */
static int ra_event_enqueue(u32 kind, u32 arg, const char *title, u32 *seq_out)
{
    struct ra_event *slot;
    u32 seq;
    int i;

    seq = ra_event_seq + 1;
    if (seq == 0)
        seq = 1;
    ra_event_seq = seq;
    if (seq_out != NULL)
        *seq_out = seq;

    if (ra_ee_event == 0 || ra_event_ack == NULL || ra_event_session == 0) {
        if (ra_event_overflow != 0xFFFFFFFFu)
            ra_event_overflow++;
        return -3;
    }
    if (ra_event_count >= RA_EVENT_QUEUE_CAPACITY) {
        if (ra_event_overflow != 0xFFFFFFFFu)
            ra_event_overflow++;
        return -2; /* drop newest; never overwrite an unconsumed event */
    }

    slot = &ra_event_queue[ra_event_tail];
    slot->magic = RA_EVENT_MAGIC;
    slot->seq = seq;
    slot->kind = kind;
    slot->arg = arg;
    for (i = 0; i < 64; i++) {
        unsigned char c = title != NULL ? (unsigned char)title[i] : 0;
        if (i == 63)
            c = 0;
        if (c == 0)
            break;
        slot->title[i] = (c >= 32 && c < 127) ? (char)c : ' ';
    }
    if (i < 64)
        slot->title[i] = '\0';
    for (i++; i < 64; i++)
        slot->title[i] = '\0';
    slot->reserved[0] = ra_event_session;
    for (i = 1; i < 11; i++)
        slot->reserved[i] = 0;
    slot->commit = seq;

    ra_event_tail = (ra_event_tail + 1) % RA_EVENT_QUEUE_CAPACITY;
    ra_event_count++;
    return 1;
}

/* Read the EE's cache-line ACK only after its final commit word has landed.
   The session cookie rejects a late SIF DMA from a previous IOP lifetime. */
static int ra_event_ack_read(u32 *seq_out)
{
    volatile struct ra_event_ack *ack = ra_event_ack;
    u32 magic, session, seq, commit;

    if (ack == NULL || seq_out == NULL)
        return 0;
    magic = ack->magic;
    session = ack->session;
    seq = ack->seq;
    commit = ack->commit;
    if (magic != RA_EVENT_ACK_MAGIC || session != ra_event_session ||
        seq == 0 || commit != seq)
        return 0;
    if (ack->magic != magic || ack->session != session || ack->seq != seq)
        return 0;
    *seq_out = seq;
    return 1;
}

/* Non-blocking IOP -> EE delivery. A DMA completion is not an event
   acknowledgement: the queue head is released only after EE's reverse DMA. */
static void ra_event_pump(void)
{
    SifDmaTransfer_t dmat;
    u32 ack_seq;
    int dma;

    if (ra_event_dma_id > 0) {
        if (sceSifDmaStat(ra_event_dma_id) >= 0)
            return;
        ra_event_dma_id = 0;
    }

    if (ra_event_wait_ack) {
        if (ra_event_ack_read(&ack_seq) && ack_seq == ra_event_sent_seq) {
            ra_event_head = (ra_event_head + 1) % RA_EVENT_QUEUE_CAPACITY;
            if (ra_event_count > 0)
                ra_event_count--;
            ra_event_wait_ack = 0;
        } else {
            /* Retry the same immutable queue head if EE never confirms it.
               EE also periodically repeats its ACK while this seq is live. */
            if ((u32)(ra_now_us() - ra_event_sent_us) < RA_EVENT_ACK_TIMEOUT_US)
                return;
            ra_event_wait_ack = 0;
            if (ra_event_retries != 0xFFFFFFFFu)
                ra_event_retries++;
        }
    }

    if (ra_event_count == 0)
        return;
    if (ra_ee_event == 0 || ra_event_ack == NULL)
        return;

    ra_copy((u8 *)&ra_event, (const u8 *)&ra_event_queue[ra_event_head], sizeof(ra_event));
    ra_event.commit = ra_event.seq;
    dmat.src = &ra_event;
    dmat.dest = (void *)ra_ee_event;
    dmat.size = sizeof(ra_event);
    dmat.attr = 0;
    dma = sceSifSetDma(&dmat, 1);
    if (dma <= 0) {
        if (ra_event_dma_fail != 0xFFFFFFFFu)
            ra_event_dma_fail++;
        return; /* retry the same queue head on the next IOP poll */
    }

    ra_event_dma_id = dma;
    ra_event_wait_ack = 1;
    ra_event_sent_seq = ra_event.seq;
    ra_event_sent_us = ra_now_us();
    ra_event_send_ack(ra_event.seq, dma);
}

static int ra_parse_decimal(const char *s, int len, int *pos, u32 *value)
{
    u32 v = 0;
    int start = *pos;

    while (*pos < len && s[*pos] >= '0' && s[*pos] <= '9') {
        u32 digit = (u32)(s[*pos] - '0');
        if (v > (0xFFFFFFFFu - digit) / 10)
            return 0;
        v = v * 10 + digit;
        (*pos)++;
    }
    if (*pos == start)
        return 0;
    *value = v;
    return 1;
}

/* One message from the PC, whichever road it came in on. Network reception
   continues while an earlier event waits for EE acknowledgement. */
static void ra_handle_pc(char *rx, int got)
{
    static u32 last_id = 0xFFFFFFFFu;
    static u32 last_sec = 0;
    static int last_title = 0;
    char title[64];
    int pos, i, result;
    u32 seq, id, points = 0;

    if (got < 5)
        return;
    if (rx[0] == 'R' && rx[1] == 'A' && rx[2] == 'J' && rx[3] == '1' && rx[4] == ' ') {
        ra_pad_take(rx, got);
        return;
    }
    ra_hb_rx++;
    if (rx[0] != 'R' || rx[1] != 'A' || rx[3] != '1' || rx[4] != ' ')
        return;

    if (rx[2] == 'R') {
        result = ra_event_enqueue(RA_EVENT_RESET, 0, NULL, &seq);
        if (result < 0)
            ra_event_send_ack(seq, result);
        return;
    }
    if (rx[2] != 'U')
        return;

    ra_hb_rau++;
    if (got <= 5 || rx[5] < '0' || rx[5] > '9')
        return;

    pos = 5;
    if (!ra_parse_decimal(rx, got, &pos, &id))
        return;
    if (pos < got && rx[pos] != ' ')
        return;
    /* ID zero is reserved for xeRAbora's explicit --test-unlock message. */
    if (id == 0 && (pos >= got || rx[5] != '0' || rx[6] != ' '))
        return;

    if (pos < got) {
        while (pos < got && rx[pos] == ' ')
            pos++;
        if (pos < got && rx[pos] >= '0' && rx[pos] <= '9') {
            if (!ra_parse_decimal(rx, got, &pos, &points))
                return;
            if (points > 0xFFFFFFu)
                points = 0xFFFFFFu;
            while (pos < got && rx[pos] == ' ')
                pos++;
        }
    }

    for (i = 0; i < 64; i++)
        title[i] = '\0';
    for (i = 0; pos < got && rx[pos] != '\0' && i < 63; i++, pos++) {
        unsigned char c = (unsigned char)rx[pos];
        title[i] = (c >= 32 && c < 127) ? (char)c : ' ';
    }
    title[i] = '\0';

    {
        iop_sys_clock_t clk;
        u32 sec, usec;
        GetSystemTime(&clk);
        SysClock2USec(&clk, &sec, &usec);
        if (id == last_id && sec - last_sec < 3 && (last_title || !title[0]))
            return;
        result = ra_event_enqueue(RA_EVENT_MAKE_UNLOCK(points), id, title, &seq);
        if (result < 0) {
            ra_event_send_ack(seq, result);
            return; /* a duplicate copy may retry after the queue drains */
        }
        last_title = title[0] != 0;
        last_id = id;
        last_sec = sec;
    }
}

/* The lwIP road: worked at boot, dead in play. Kept for the boot
   window; costs one non-blocking call per period. */
static void ra_poll_pc(void)
{
    struct sockaddr_in from;
    socklen_t fromlen = sizeof(from);
    char rx[128]; /* an unlock notice is a few dozen bytes */
    int got;

    if (ra_sock < 0)
        return;

    got = lwip_recvfrom(ra_sock, NULL, 0, rx, sizeof(rx) - 1, MSG_DONTWAIT,
                        (struct sockaddr *)&from, &fromlen);
    if (got < 5 || !ra_from_pc((const u8 *)&from.sin_addr.s_addr))
        return;
    rx[got] = '\0';

    ra_handle_pc(rx, got);
}

/* Raw RX for non-streaming media only. SMAP owns the cursor and FIFO
   transaction; parse outside the interrupt-masked section. */
static u8 ra_rxfrm[256] __attribute__((aligned(4)));

static void ra_drain_rx(void)
{
    int budget;
    for (budget = 0; budget < 16; budget++) {
        int len = SMAPReadRawFrame(ra_rxfrm, sizeof(ra_rxfrm));
        int up;
        if (!len)
            return;
        if (len < 60)
            continue;
        if (ra_rxfrm[12] == 0x08 && ra_rxfrm[13] == 0x00 &&
            ra_rxfrm[14] == 0x45 && ra_rxfrm[23] == 17 &&
            !(ra_rxfrm[20] & 0x3f) && ra_rxfrm[21] == 0 &&
            ra_rxfrm[36] == (RA_SRC_PORT >> 8) &&
            ra_rxfrm[37] == (RA_SRC_PORT & 0xff) && ra_from_pc(&ra_rxfrm[26])) {
            int ip_len = ((int)ra_rxfrm[16] << 8) | ra_rxfrm[17];
            up = (((int)ra_rxfrm[38] << 8) | ra_rxfrm[39]) - RA_UDP_HLEN;
            if (up > 0 && ip_len == RA_IP_HLEN + RA_UDP_HLEN + up &&
                RA_HDR_LEN + up <= len && RA_HDR_LEN + up < (int)sizeof(ra_rxfrm)) {
                char *pay = (char *)&ra_rxfrm[RA_HDR_LEN];
                pay[up] = '\0';
                ra_handle_pc(pay, up);
            }
        }
    }
}

/* Every ten seconds: "RAH1 <datagrams> <unlocks> 000000 00000000 0".
   No heartbeat means the send path is down; zero datagrams means nothing
   from the PC survives the trip. The last three fields belonged to the
   badge upload and stay as zeros so the client's parser keeps working. */
static void ra_heartbeat(void)
{
    char hb[48];
    int n = 0;

    hb[n++] = 'R';
    hb[n++] = 'A';
    hb[n++] = 'H';
    hb[n++] = '1';
    hb[n++] = ' ';
    ra_fmt((u8 *)&hb[n], ra_hb_rx, 6);
    n += 6;
    hb[n++] = ' ';
    ra_fmt((u8 *)&hb[n], ra_hb_rau, 6);
    n += 6;
    hb[n++] = ' ';
    ra_fmt((u8 *)&hb[n], 0, 6);
    n += 6;
    hb[n++] = ' ';
    ra_fmt_hex8(&hb[n], 0);
    n += 8;
    hb[n++] = ' ';
    hb[n++] = '0';
    hb[n] = '\0';
    ra_ctl_send(hb, n);
}

/* Every second: "RAI1 <serial> <hash>", so a PC client that has never
   seen this game -- another PC, or one that lost its record -- knows
   which image runs and loads its set (xeRAbora 2.1.0). Nothing without
   a hash, and nothing to the Caduceus bridge, which has no such message. */
static void ra_identify(void)
{
    char msg[RA_CTL_MAX];
    int n = 0, i;

    if (ra_caduceus || ra_game_hash[0] == '\0' || ra_game_id[0] == '\0')
        return;

    msg[n++] = 'R';
    msg[n++] = 'A';
    msg[n++] = 'I';
    msg[n++] = '1';
    msg[n++] = ' ';
    for (i = 0; i < (int)sizeof(ra_game_id) - 1 && ra_game_id[i] != '\0'; i++)
        msg[n++] = ra_game_id[i];
    msg[n++] = ' ';
    for (i = 0; i < RA_HASH_LEN; i++)
        msg[n++] = ra_game_hash[i];
    ra_ctl_send(msg, n);
}

/* Only initial discovery: never reissue RAP1 after a session is established.
   A failed bind or passive ARP lookup need not permanently disable RA. */
#define RA_STARTUP_RETRY_US 5000000U
static int ra_discover_startup(void)
{
    if ((!ra_rx_in_game || ra_host_pinned || ra_caduceus) &&
        (ra_server_ip == 0 || ra_server_ip == INADDR_BROADCAST))
        return 0; /* permanent configuration error */
    if (!ra_rx_in_game && ra_netmask_ip != 0 &&
        ((ra_server_ip ^ ra_src_ip) & ra_netmask_ip) != 0 && ra_gateway_ip == 0)
        return 0; /* no route configured */
    while (!ra_discover())
        DelayThread(RA_STARTUP_RETRY_US);
    return 1;
}

/* ---- Thread and module entry ------------------------------------------- */

static void ra_thread(void *arg)
{
    u32 iter = 0;
    u32 idle = 0; /* polls since the last new snapshot */

    (void)arg;

    /* Keep ALL discovery/socket activity outside early game startup.
       Previously we tried to discover first and only then waited, so
       the initial SMAP traffic could still collide with an IOP reset. */
    DelayThread(RA_QUIET_US);

    if (!ra_discover_startup())
        return; /* permanent configuration error */

    ra_frame_init();

    for (;;) {
        int pending = ra_snap_pending();

        ra_schedule_tx(ra_now_us(), pending, iter, &idle);
        if (!ra_rx_in_game && iter % RA_IDLE_TICKS == 0) {
            char notice[133]; /* the sender's address, then the datagram */
            int length = SMAPReadNotice(notice, 132);
            if (length > 4 && ra_from_pc((const u8 *)notice)) {
                notice[length] = 0;
                ra_handle_pc(notice + 4, length - 4);
            }
        }
        if (ra_rx_in_game && iter % RA_IDLE_TICKS == 0) {
            ra_drain_rx();
            ra_poll_pc();
        } else if (ra_rx_in_game && ra_pad_ttl > 0) {
            /* While a network gamepad is live, read the ring every tick. */
            ra_drain_rx();
        }
        ra_event_pump();

        if (ra_pad_ttl > 0) {
            int intr_state;
            CpuSuspendIntr(&intr_state);
            if (ra_pad_ttl > 0 && --ra_pad_ttl == 0)
                ra_pad_seq = 0;
            CpuResumeIntr(intr_state);
        }
        if (iter % RA_KEEPALIVE_TICKS == 0)
            ra_identify();
        if (++iter % RA_HEARTBEAT_TICKS == 0)
            ra_heartbeat();
        DelayThread(RA_POLL_US);
    }
}

int _shutdown(void)
{
    return 0;
}

/* Arguments, built by ee_core (iopmgr.c). argv[1] is laid out by the
   RA_ARG_* offsets in ra_snap.h, each field optional from the left.
   argv[2] is the own IP in dotted form (followed by routing netmask and gateway,
   used to resolve the next hop). argv[0] is the module name, inserted
   by the IOP loader. */
/* The RA_ARG_HOST field: the companion's address and, behind a ',', the
   image hash of the watch list. The hash counts only whole: exactly
   RA_HASH_LEN hex digits up to the end of the argument. */
static void ra_parse_host(const char *tail)
{
    char host[RA_ARG_HOST_MAX + 1];
    int i, k;

    for (i = 0; i < RA_ARG_HOST_MAX && tail[i] != '\0' && tail[i] != ','; i++)
        host[i] = tail[i];
    host[i] = '\0';
    ra_server_ip = inet_addr(host);

    ra_game_hash[0] = '\0';
    if (tail[i] != ',')
        return;
    tail += i + 1;
    for (k = 0; k < RA_HASH_LEN; k++) {
        char c = tail[k];

        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
            break;
        ra_game_hash[k] = c;
    }
    ra_game_hash[(k == RA_HASH_LEN && tail[k] == '\0') ? RA_HASH_LEN : 0] = '\0';
}

int _start(int argc, char *argv[])
{
    iop_thread_t thread;
    int tid;

    if (argc >= 2 && argv[1] != NULL) {
        int len;

        for (len = 0; len < RA_ARG_MAX && argv[1][len] != '\0'; len++)
            ;

        if (len >= RA_ARG_SNAP + 8)
            ra_snap = (volatile struct ra_snap *)ra_hex_at(argv[1], RA_ARG_SNAP, 8);
        if (len >= RA_ARG_EVENT + 8 && argv[1][RA_ARG_EVENT - 1] == ',')
            ra_ee_event = ra_hex_at(argv[1], RA_ARG_EVENT, 8);
        if (len >= RA_ARG_ACK + 8 && argv[1][RA_ARG_ACK - 1] == ',') {
            int i;
            ra_event_ack_iop = ra_hex_at(argv[1], RA_ARG_ACK, 8);
            if (ra_event_ack_iop != 0 && (ra_event_ack_iop & 63) == 0) {
                ra_event_ack = (volatile struct ra_event_ack *)ra_event_ack_iop;
                for (i = 0; i < RA_EVENT_ACK_BYTES / 4; i++)
                    ((volatile u32 *)ra_event_ack)[i] = 0;
            } else {
                ra_event_ack_iop = 0;
                ra_event_ack = NULL;
            }
        }
        if (len >= RA_ARG_SESSION + 8 && argv[1][RA_ARG_SESSION - 1] == ',')
            ra_event_session = ra_hex_at(argv[1], RA_ARG_SESSION, 8);
        else
            ra_event_session = 0;
        if (ra_ee_event != 0 && (ra_ee_event & 63) != 0)
            ra_ee_event = 0;
        if (len >= RA_ARG_RX + 1 && argv[1][RA_ARG_RX - 1] == ',') {
            int flags = argv[1][RA_ARG_RX] - '0';
            ra_rx_in_game = flags & 1;
            ra_caduceus = (flags & 2) != 0;
            ra_host_pinned = (flags & 4) != 0;
        }
        if (len >= RA_ARG_ID + 1 && argv[1][RA_ARG_ID - 1] == ',') {
            int i;

            for (i = 0; i < RA_ARG_ID_MAX && argv[1][RA_ARG_ID + i] != '\0' && argv[1][RA_ARG_ID + i] != ' '; i++)
                ra_game_id[i] = argv[1][RA_ARG_ID + i];
            ra_game_id[i] = '\0';
        }
        if (len > RA_ARG_HOST && argv[1][RA_ARG_HOST - 1] == ',')
            ra_parse_host(&argv[1][RA_ARG_HOST]);
    }

    /* SMAP passes NUL-delimited IP, netmask and gateway arguments. */
    if (argc >= 3 && argv[2] != NULL)
        ra_src_ip = inet_addr(argv[2]);
    if (argc >= 4 && argv[3] != NULL)
        ra_netmask_ip = inet_addr(argv[3]);
    if (argc >= 5 && argv[4] != NULL)
        ra_gateway_ip = inet_addr(argv[4]);

    /* Without an own address there is nothing to put in the discovery
       request or the IP header. Staying silent beats sending garbage. */
    if (ra_src_ip == 0 || ra_src_ip == INADDR_BROADCAST)
        return MODULE_RESIDENT_END;

    thread.attr = TH_C;
    thread.option = 0;
    thread.thread = ra_thread;
    thread.stacksize = 0x1000;
    thread.priority = 0x68;

    tid = CreateThread(&thread);
    if (tid < 0)
        return MODULE_NO_RESIDENT_END;

    if (RegisterLibraryEntries(&_exp_raudp) < 0) {
        DeleteThread(tid);
        return MODULE_NO_RESIDENT_END;
    }
    if (StartThread(tid, NULL) < 0) {
        ReleaseLibraryEntries(&_exp_raudp);
        DeleteThread(tid);
        return MODULE_NO_RESIDENT_END;
    }

    return MODULE_RESIDENT_END;
}
