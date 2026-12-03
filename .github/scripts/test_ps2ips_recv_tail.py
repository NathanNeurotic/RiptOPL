"""The vendored ps2ips RPC server and EE client preserve every TCP/UDP byte, clear metadata on
nonblocking retries/EOF, wait for metadata DMA before RPC return, and match the 144-byte rests_pkt ABI.

do_recv, do_recvfrom, do_accept, do_getsockname, do_getpeername, and do_setsockopt are compiled from
modules/network/ps2ips/ps2ips.c alongside recv_intr from modules/network/ps2ips/ps2ipc.c against a
simulated lwIP 2.2 socket and simulated SIF DMA into EE memory with the IOP's 32-bit rests layout.
"""
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
path = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "modules/network/ps2ips/ps2ips.c"
source = path.read_text(encoding="utf-8", errors="replace")
client_source = (ROOT / "modules/network/ps2ips/ps2ipc.c").read_text(encoding="utf-8", errors="replace")


def block(src, start_marker, end_marker="\n}\n"):
    start = src.index(start_marker)
    return src[start:src.index(end_marker, start) + len(end_marker)]


pieces = [block(source, "#define BUFF_SIZE", "\n"), block(source, "#define MIN(a, b)", "\n"),
          block(source, "#define RDOWN_64(a)", "\n"), block(source, "static char lwip_buffer[", "\n"),
          block(source, "static rests_pkt rests;", "\n"),
          block(source, "static int sif_send("),
          block(source, "static void do_accept("),
          block(source, "static void do_recv("),
          block(source, "static void do_recvfrom("),
          block(source, "static void do_getsockname("),
          block(source, "static void do_getpeername("),
          block(source, "static void do_setsockopt(")]
# The IOP's rests_pkt is 144 bytes (32-bit pointers); the host's is larger.
pieces = [p.replace("sizeof(rests_pkt)", "RESTS_PKT_IOP_SIZE") for p in pieces]

recv_intr_src = block(client_source, "static void recv_intr(")
# Verify ps2ipc.c sizes _intr_data with sizeof(rests_pkt) (144 bytes on PS2).
assert "static u8 _intr_data[sizeof(rests_pkt)]" in client_source

harness = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned char u8;
typedef int s32;
#define MSG_PEEK 0x01
#define MSG_DONTWAIT 0x08
struct sockaddr { u8 sa_len; u8 sa_family; char sa_data[14]; };
typedef struct { s32 ssize; s32 esize; u8 *sbuf; u8 *ebuf; u8 sbuffer[64]; u8 ebuffer[64]; } rests_pkt;
typedef struct { s32 socket; s32 length; s32 flags; void *ee_addr; void *intr_data; } s_recv_pkt;
typedef struct { s32 ret; struct sockaddr sockaddr; } r_recv_pkt;
typedef struct { s32 socket; struct sockaddr sockaddr; s32 len; } cmd_pkt;
typedef struct { s32 s; s32 level; s32 optname; s32 optlen; u8 buffer[128]; } setsockopt_pkt;
struct t_SifDmaTransfer { void *src; void *dest; int size; int attr; };
#define RESTS_PKT_IOP_SIZE 144

/* EE memory: EE address a is ee[a]. The receive buffer and the 144-byte intr_data sit in guarded regions. */
#define EE_SIZE 0x4000
#define BUF_BASE 0x1000
#define INTR 0x3000
static u8 ee[EE_SIZE];
static struct { r_recv_pkt r_recv_pkt; } _rpc_buffer;
#define UNCACHED_SEG(p) (p)
static int buf_lo, buf_hi; /* the caller's buffer [buf_lo, buf_hi) */
static int fails, dma_pending, dma_waits, queue_full, refused, delays;
#define CHECK(c, ...) do { if(!(c)) { fails++; printf("FAIL: " __VA_ARGS__); puts(""); } } while(0)

static rests_pkt rests;
static int sceSifDmaStat(int id) {
    (void)id;
    if (dma_pending > 0) { dma_pending = 0; dma_waits++; return 0; }
    return -1;
}
static void CpuSuspendIntr(int *s) { *s = 0; }
static void CpuResumeIntr(int s) { (void)s; }
static void DelayThread(int us) { (void)us; delays++; }
static int sceSifSetDma(struct t_SifDmaTransfer *t, int n)
{
    int dest = (int)(intptr_t)t->dest;
    (void)n;
    /* SIFMAN's tag queue is full: the first try of each submission is declined with 0. */
    if(queue_full && !refused) { refused = 1; return 0; }
    refused = 0;
    CHECK(dest % 16 == 0 && t->size % 16 == 0, "DMA of %d bytes to %#x is not quadword-aligned", t->size, dest);
    if(t->src == &rests) {
        /* The IOP's layout: four 32-bit words, then sbuffer and ebuffer. */
        u8 image[144];
        s32 words[4] = {rests.ssize, rests.esize, (s32)(intptr_t)rests.sbuf, (s32)(intptr_t)rests.ebuf};
        memcpy(image, words, 16);
        memcpy(image + 16, rests.sbuffer, 64);
        memcpy(image + 80, rests.ebuffer, 64);
        CHECK(dest == INTR && t->size == RESTS_PKT_IOP_SIZE, "rests DMA of %d bytes to %#x", t->size, dest);
        memcpy(ee + dest, image, t->size);
    } else {
        CHECK(dest % 64 == 0 && dest >= buf_lo && dest + t->size <= buf_hi, "aligned DMA [%#x,+%d) leaves the buffer", dest, t->size);
        memcpy(ee + dest, t->src, t->size);
    }
    dma_pending = 1;
    return 1;
}

/* Host view of the EE's recv_intr using translated offsets inside ee[]. */
static void recv_intr(void *data_raw);
static void host_recv_intr(int ret_val)
{
    rests_pkt pkt;
    s32 words[4];
    memcpy(words, ee + INTR, 16);
    pkt.ssize = words[0];
    pkt.esize = words[1];
    pkt.sbuf = ee + words[2];
    pkt.ebuf = ee + words[3];
    memcpy(pkt.sbuffer, ee + INTR + 16, 64);
    memcpy(pkt.ebuffer, ee + INTR + 80, 64);
    _rpc_buffer.r_recv_pkt.ret = ret_val;
    /* Run the real ps2ipc.c recv_intr body against the translated host pointers. */
    @RECV_INTR_CALL@
}

/* A socket holding queued buffers (TCP segments or UDP datagrams). */
#define QMAX 4096
static u8 q[1 << 16];
static int seg_end[QMAX], nseg, qhead, qtail, udp, calls;
static int dlen[QMAX], dhead, dcount;
static void queue_bytes(const u8 *p, int n) { memcpy(q + qtail, p, n); qtail += n; seg_end[nseg++] = qtail; dlen[dcount++] = n; }
static int first_seg_end(void) { for(int i = 0; i < nseg; i++) if(seg_end[i] > qhead) return seg_end[i]; return qhead; }
static int recv_common(void *mem, int len, unsigned int flags)
{
    calls++;
    int n;
    if(udp) {
        if(dhead == dcount) return (flags & MSG_DONTWAIT) ? -1 : 0;
        n = dlen[dhead] < len ? dlen[dhead] : len;
        memcpy(mem, q + qhead, n);
        if(!(flags & MSG_PEEK)) qhead += dlen[dhead++];
        return n;
    }
    if(qhead == qtail) return (flags & MSG_DONTWAIT) ? -1 : 0;
    int end = first_seg_end();
    if(flags & MSG_PEEK)
        n = end - qhead < len ? end - qhead : len;
    else
        n = qtail - qhead < len ? qtail - qhead : len;
    memcpy(mem, q + qhead, n);
    if(!(flags & MSG_PEEK)) qhead += n;
    return n;
}
static int recv(int s, void *mem, int len, unsigned int flags) { (void)s; return recv_common(mem, len, flags); }
static struct sockaddr sender = {16, 2, {0x12, 0x34, 10, 0, 0, 7}};
static int recvfrom(int s, void *mem, int len, unsigned int flags, struct sockaddr *from, int *fromlen)
{
    (void)s;
    int n = recv_common(mem, len, flags);
    if(n > 0 && from && fromlen) { memcpy(from, &sender, *fromlen < 16 ? *fromlen : 16); *fromlen = 16; }
    return n;
}
static int accept(int s, struct sockaddr *addr, int *addrlen)
{
    (void)s;
    assert(addrlen && *addrlen == (int)sizeof(*addr));
    memcpy(addr, &sender, sizeof(*addr));
    return 9;
}
static int getsockname(int s, struct sockaddr *addr, int *addrlen)
{
    (void)s;
    assert(addrlen && *addrlen == (int)sizeof(*addr));
    memcpy(addr, &sender, sizeof(*addr));
    return 0;
}
static int getpeername(int s, struct sockaddr *addr, int *addrlen)
{
    (void)s;
    assert(addrlen && *addrlen == (int)sizeof(*addr));
    memcpy(addr, &sender, sizeof(*addr));
    return 0;
}
static int setsockopt(int s, int level, int optname, const void *optval, int optlen)
{
    (void)s; (void)level; (void)optname; (void)optval;
    assert(optlen >= 0 && optlen <= 128);
    return 0;
}

@PIECES@

static int ee_recv(int from, int addr, int len, int flags)
{
    union { s_recv_pkt s; r_recv_pkt r; u8 raw[64]; } rpc;
    memset(ee + BUF_BASE - 64, 0xA5, EE_SIZE - BUF_BASE + 64 - 0x1000);
    memset(ee + INTR, 0xEE, 0x200);
    buf_lo = addr; buf_hi = addr + len;
    memset(&rpc, 0, sizeof(rpc));
    rpc.s.socket = 3; rpc.s.length = len; rpc.s.flags = flags;
    rpc.s.ee_addr = (void *)(intptr_t)addr; rpc.s.intr_data = (void *)(intptr_t)INTR;
    dma_pending = 0;
    if(from) do_recvfrom(&rpc, sizeof(rpc)); else do_recv(&rpc, sizeof(rpc));
    CHECK(dma_pending == 0, "do_recv/do_recvfrom returned before metadata DMA completed");
    int ret = rpc.r.ret;
    host_recv_intr(ret);
    for(int a = BUF_BASE - 64; a < addr; a++) CHECK(ee[a] == 0xA5, "byte %#x below the buffer was written", a);
    for(int a = addr + (ret > 0 ? ret : 0); a < INTR - 0x100; a++)
        if(ee[a] != 0xA5) { CHECK(0, "byte %#x past the %d bytes returned was written (len %d at %#x)", a, ret, len, addr); break; }
    for(int a = INTR + RESTS_PKT_IOP_SIZE; a < INTR + 0x200; a++)
        if(ee[a] != 0xEE) { CHECK(0, "intr_data overrun at %#x", a); break; }
    if(from && ret > 0) CHECK(memcmp(&rpc.r.sockaddr, &sender, 16) == 0, "recvfrom lost the sender address");
    return ret;
}

static u8 pattern(int i) { return (u8)(i * 131 + (i >> 8) * 7 + 1); }
static void reset(int is_udp) { nseg = qhead = qtail = calls = dhead = dcount = 0; udp = is_udp; }

static void tcp_stream(int from, const int *segs, int nsegs, int total)
{
    static u8 sent[1 << 16], got[1 << 16];
    for(int i = 0; i < total; i++) sent[i] = pattern(i);
    reset(0);
    for(int i = 0, off = 0; off < total; i++) {
        int n = segs[i % nsegs];
        if(n > total - off) n = total - off;
        queue_bytes(sent + off, n); off += n;
    }
    static const int lens[] = {1024, 1000, 777, 200, 113, 65, 64, 17};
    int have = 0, step = 0;
    while(have < total && step < 100000) {
        int addr = BUF_BASE + (step * 37) % 64 + 64;
        int len = lens[step % 8];
        step++;
        int r = ee_recv(from, addr, len, 0);
        if(r <= 0) { CHECK(0, "TCP receive returned %d after %d of %d bytes arrived", r, have, total); return; }
        CHECK(r <= len, "returned %d for a %d-byte buffer", r, len);
        memcpy(got + have, ee + addr, r); have += r;
    }
    CHECK(have == total && qhead == qtail, "TCP stream of %d bytes came back as %d", total, have);
    CHECK(memcmp(got, sent, total) == 0, "TCP stream bytes differ (segments of %d...)", segs[0]);
}

int main(void)
{
    static const int big[] = {1460}, mixed[] = {1460, 536, 100, 7, 1, 64, 65, 113, 1023}, tiny[] = {3, 61, 129};
    for(int from = 0; from < 2; from++) {
        tcp_stream(from, big, 1, 20000);
        tcp_stream(from, mixed, 9, 20000);
        tcp_stream(from, tiny, 3, 5000);
    }

    /* A full SIF tag queue declines each submission once: the bytes still arrive, after a yield. */
    queue_full = 1;
    for(int from = 0; from < 2; from++)
        tcp_stream(from, mixed, 9, 20000);
    CHECK(delays > 0, "a declined SIF DMA submission was not retried");
    queue_full = 0;

    /* Full 113-byte receive at aligned address (tail 49) arrives whole in one RPC. */
    reset(0);
    u8 data[200];
    for(int i = 0; i < 200; i++) data[i] = pattern(i);
    queue_bytes(data, 113);
    int r = ee_recv(0, BUF_BASE + 64, 1024, 0);
    CHECK(r == 113 && memcmp(ee + BUF_BASE + 64, data, 113) == 0, "113-byte receive returned %d", r);

    /* EWOULDBLOCK and EOF clear rests on the server and never replay stale metadata in recv_intr. */
    reset(0);
    CHECK(ee_recv(0, BUF_BASE + 64, 100, MSG_DONTWAIT) == -1, "an empty non-blocking receive did not fail");
    s32 words[4];
    memcpy(words, ee + INTR, 16);
    CHECK(words[0] == 0 && words[1] == 0, "rests was not cleared on EWOULDBLOCK (%d/%d)", words[0], words[1]);

    /* Even if an older server left dirty rests metadata behind, recv_intr ignores it when ret <= 0. */
    memset(ee + BUF_BASE + 64, 0xA5, 128);
    words[0] = 32; words[1] = 16; words[2] = BUF_BASE + 64; words[3] = BUF_BASE + 128;
    memcpy(ee + INTR, words, 16);
    memset(ee + INTR + 16, 0x5A, 128);
    host_recv_intr(-1);
    host_recv_intr(0);
    for(int i = 0; i < 128; i++)
        CHECK(ee[BUF_BASE + 64 + i] == 0xA5, "recv_intr replayed stale metadata on ret <= 0");

    /* UDP datagrams with 48-byte and 49-byte tails both arrive whole. */
    reset(1);
    queue_bytes(data, 100);
    queue_bytes(data, 113);
    queue_bytes(data + 113, 50);
    r = ee_recv(1, BUF_BASE + 64 + 12, 1024, 0);
    CHECK(r == 100 && memcmp(ee + BUF_BASE + 76, data, 100) == 0, "a datagram whose tail fits returned %d", r);
    r = ee_recv(1, BUF_BASE + 64, 1024, 0);
    CHECK(r == 113 && memcmp(ee + BUF_BASE + 64, data, 113) == 0, "a 113-byte datagram with a 49-byte tail returned %d", r);
    r = ee_recv(1, BUF_BASE + 64, 1024, 0);
    CHECK(r == 50 && memcmp(ee + BUF_BASE + 64, data + 113, 50) == 0 && qhead == qtail, "the next datagram returned %d", r);

    /* accept/getsockname/getpeername initialize addrlen; setsockopt rejects oversize optlen. */
    cmd_pkt cp;
    memset(&cp, 0, sizeof(cp));
    do_accept(&cp, sizeof(cp));
    CHECK(cp.socket == 9 && memcmp(&cp.sockaddr, &sender, 16) == 0, "do_accept failed");
    memset(&cp, 0, sizeof(cp));
    do_getsockname(&cp, sizeof(cp));
    CHECK(cp.socket == 0 && memcmp(&cp.sockaddr, &sender, 16) == 0, "do_getsockname failed");
    memset(&cp, 0, sizeof(cp));
    do_getpeername(&cp, sizeof(cp));
    CHECK(cp.socket == 0 && memcmp(&cp.sockaddr, &sender, 16) == 0, "do_getpeername failed");

    setsockopt_pkt sp;
    memset(&sp, 0, sizeof(sp));
    sp.optlen = 129;
    do_setsockopt(&sp, sizeof(sp));
    CHECK(*(int *)&sp == -1, "do_setsockopt accepted oversize optlen");
    memset(&sp, 0, sizeof(sp));
    sp.optlen = 128;
    do_setsockopt(&sp, sizeof(sp));
    CHECK(*(int *)&sp == 0, "do_setsockopt rejected valid optlen");

    if(fails) { printf("%d failure(s)\n", fails); return 1; }
    puts("ok");
    return 0;
}
'''

# Wrap the extracted recv_intr so we can call it cleanly from host_recv_intr.
recv_intr_decl = recv_intr_src + "\n"
pieces_str = "".join(pieces) + "\n" + recv_intr_decl
code = (harness
        .replace("@PIECES@", pieces_str)
        .replace("@RECV_INTR_CALL@", "recv_intr(&pkt);"))

with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / "recv.c"
    exe = Path(tmp) / "recv.exe"
    src.write_text(code, encoding="utf-8")
    subprocess.run(["cc", "-std=gnu99", "-Wall", "-Wno-unused-function", "-Wno-pointer-to-int-cast",
                    "-Wno-int-to-pointer-cast", "-Wno-pointer-arith", str(src), "-o", str(exe)], check=True)
    result = subprocess.run([str(exe)])
    if result.returncode:
        sys.exit(f"FAIL: {path}")
print("PASS: ps2ips receives return every byte, retry a full SIF queue, wait for DMA, clear retries/EOF, and check bounds")
