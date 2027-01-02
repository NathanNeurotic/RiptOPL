"""Exercise the real TCP receive credit path in both SMSTCPIP locking configurations.

The shipped core-locked stack dispatches API messages synchronously, so a
TCP receive must restore exactly the received window credit without using a
shared API-message slot. Keep the mailbox build's previous allocation and
error behavior. Neither timeout, EOF nor UDP receives grant TCP credit.

Before it waits, a TCP receive confirms what has come in so far: some servers
send the rest of their answer only after that, and the stack would hold the
confirmation back for up to 160 ms. One that finds no memory goes out at a later
tick of the stack's timer.
"""
from pathlib import Path
import os
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
API = (ROOT / "modules/network/SMSTCPIP/api_lib.c").read_text(encoding="utf-8")
CORE = (ROOT / "modules/network/SMSTCPIP/tcpip.c").read_text(encoding="utf-8")
TCP = (ROOT / "modules/network/SMSTCPIP/tcp.c").read_text(encoding="utf-8")
OUT = (ROOT / "modules/network/SMSTCPIP/tcp_out.c").read_text(encoding="utf-8")


def extract(source, marker):
    start = source.index(marker)
    brace = source.index("{", start)
    depth = 0
    for pos in range(brace, len(source)):
        if source[pos] == "{":
            depth += 1
        elif source[pos] == "}":
            depth -= 1
            if depth == 0:
                return source[start:pos + 1]
    raise ValueError(marker)


dispatch = extract(CORE, "void tcpip_apimsg(struct api_msg *apimsg)")
assert "LOCK_TCPIP_CORE();" in dispatch and "api_msg_input(apimsg);" in dispatch
assert dispatch.index("LOCK_TCPIP_CORE();") < dispatch.index("api_msg_input(apimsg);") < dispatch.index("UNLOCK_TCPIP_CORE();")

header = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint16_t u16_t;
typedef uint32_t u32_t;
#define ERR_OK 0
#define ERR_CONN -1
#define ERR_MEM -2
#define ERR_BUF -3
#define SYS_MBOX_NULL 0
#define SYS_ARCH_TIMEOUT 0xffffffffu
#define NETCONN_TCP 1
#define NETCONN_UDP 2
#define NETCONN_EVT_RCVMINUS 3
#define LISTEN 4
#define MEMP_NETBUF 1
#define MEMP_API_MSG 2
#define API_MSG_RECV 5
#define SYS_ARCH_DEC(v, n) ((v) -= (n))
#define TF_ACK_DELAY 1
#define TF_ACK_NOW 2
#define LOCK_TCPIP_CORE() (assert(!locked), locked = 1)
#define UNLOCK_TCPIP_CORE() (assert(locked), locked = 0)
#define tcp_ack_now(p) ((p)->flags |= TF_ACK_NOW, tcp_output(p))

/* What the real "send an empty confirmation" part of tcp_output() needs. */
#define LWIP_DEBUGF(level, message) ((void)0)
#define htons(x) (x)
#define htonl(x) (x)
#define ntohl(x) (x)
#define TCPH_FLAGS_SET(header, flags) ((void)(header))
#define TCPH_HDRLEN_SET(header, words) ((void)(header))
#define inet_chksum_pseudo(...) 0
#define pbuf_alloc(...) (no_memory ? NULL : &ack)
#define pbuf_free(p) ((void)(p))
#define ip_output(...) (assert(locked), ++confirmed)

struct pbuf { u16_t tot_len; void *payload; };
struct tcp_hdr { u32_t seqno, ackno; u16_t src, dest, wnd, urgp, chksum; };
struct tcp_seg { struct tcp_hdr *tcphdr; u32_t len; };
struct tcp_pcb { struct tcp_pcb *next; int state, flags; u32_t lastack, snd_nxt, rcv_nxt; u16_t local_port, remote_port, rcv_wnd; };
struct netbuf { struct pbuf *p, *ptr; u16_t fromport; void *fromaddr; };
struct netconn {
    int recvmbox, err, type, recv_timeout, recv_timedout;
    union { struct tcp_pcb *tcp; } pcb;
    int recv_avail;
    void (*callback)(struct netconn *, int, u16_t);
};
struct api_msg {
    int type;
    struct { struct netconn *conn; union { u16_t len; } msg; } msg;
};

static struct pbuf packet;
static struct tcp_pcb pcb, *tcp_active_pcbs = &pcb;
static struct netconn conn;
static struct netbuf udpbuf;
static void *queued;
static int timeout, exhaust_api, netbuf_allocs, netbuf_frees, api_allocs, api_frees;
static int credit_calls, credit_total, events, event_bytes, mailbox_frees;
static int locked, confirmed, confirmed_before_wait, no_memory;
static struct tcp_hdr ack_header;
static struct pbuf ack = {20, &ack_header};

static void *memp_malloc(int type)
{
    if (type == MEMP_NETBUF) {
        ++netbuf_allocs;
        return calloc(1, sizeof(struct netbuf));
    }
    assert(type == MEMP_API_MSG);
    ++api_allocs;
    return exhaust_api ? NULL : calloc(1, sizeof(struct api_msg));
}
static void memp_free(int type, void *ptr)
{
    if (type == MEMP_NETBUF)
        ++netbuf_frees;
    else {
        assert(type == MEMP_API_MSG);
        ++api_frees;
    }
    free(ptr);
}
static unsigned sys_arch_mbox_fetch(int mbox, void **out, int ms)
{
    assert(mbox == 7 && ms == 100 && !locked);
    confirmed_before_wait = confirmed;
    if (timeout)
        return SYS_ARCH_TIMEOUT;
    *out = queued;
    return 0;
}
static void sys_mbox_fetch(int mbox, void **out)
{
    assert(mbox == 7 && !locked);
    confirmed_before_wait = confirmed;
    *out = queued;
}
static void sys_mbox_free(int mbox)
{
    assert(mbox == 7);
    ++mailbox_frees;
}
static void notify(struct netconn *c, int event, u16_t len)
{
    assert(c == &conn && event == NETCONN_EVT_RCVMINUS);
    ++events;
    event_bytes += len;
}
static void api_msg_post(struct api_msg *msg)
{
    assert(msg->type == API_MSG_RECV && msg->msg.conn == &conn);
    ++credit_calls;
    credit_total += msg->msg.msg.len;
}
'''

checks = r'''
static void begin(int type)
{
    memset(&conn, 0, sizeof(conn));
    conn.type = type;
    conn.recvmbox = 7;
    conn.pcb.tcp = &pcb;
    conn.callback = notify;
    conn.recv_timeout = 100;
    packet.tot_len = 1460;
    conn.recv_avail = 1460;
    queued = &packet;
    timeout = exhaust_api = 0;
    pcb.flags = 0;
}
/* One receive with `waiting` bytes already here and the last packet confirmed or not: how many confirmations went
   out before it waited? */
static int confirmations(int waiting, int flags, int recv_timeout)
{
    begin(NETCONN_TCP);
    conn.recv_avail = waiting;
    conn.recv_timeout = recv_timeout;
    pcb.flags = flags;
    confirmed = 0;
    memp_free(MEMP_NETBUF, netconn_recv(&conn));
    assert(confirmed == confirmed_before_wait);
    return confirmed;
}
int main(void)
{
    int i;
    begin(NETCONN_TCP);
    for (i = 0; i < 16; ++i) {
        conn.recv_avail = packet.tot_len;
        struct netbuf *b = netconn_recv(&conn);
        assert(b && b->p == &packet && b->ptr == &packet);
        assert(conn.recv_avail == 0 && conn.err == ERR_OK);
        memp_free(MEMP_NETBUF, b);
    }
    assert(credit_calls == 16 && credit_total == 16 * 1460);
    assert(events == 16 && event_bytes == credit_total);
#if LWIP_TCPIP_CORE_LOCKING
    assert(api_allocs == 0 && api_frees == 0);
#else
    assert(api_allocs == 16 && api_frees == 16);
#endif

    /* Even an exhausted API pool cannot prevent credit in the shipped build. */
    exhaust_api = 1;
    conn.recv_avail = packet.tot_len;
    struct netbuf *b = netconn_recv(&conn);
    assert(b && conn.recv_avail == 0);
#if LWIP_TCPIP_CORE_LOCKING
    assert(conn.err == ERR_OK && credit_calls == 17 && api_allocs == 0);
#else
    assert(conn.err == ERR_MEM && credit_calls == 16 && api_allocs == 17);
#endif
    memp_free(MEMP_NETBUF, b);
    int previous = credit_calls;
    int previous_allocs = api_allocs;

    begin(NETCONN_TCP);
    timeout = 1;
    assert(netconn_recv(&conn) == NULL && conn.recv_timedout == 1);
    assert(conn.recv_avail == packet.tot_len && conn.err == ERR_OK);

    begin(NETCONN_TCP);
    queued = NULL;
    assert(netconn_recv(&conn) == NULL && conn.recvmbox == SYS_MBOX_NULL);
    assert(mailbox_frees == 1);

    begin(NETCONN_UDP);
    udpbuf.p = &packet;
    queued = &udpbuf;
    assert(netconn_recv(&conn) == &udpbuf && conn.recv_avail == 0);
    assert(credit_calls == previous && api_allocs == previous_allocs);

    for (i = 0; i <= 100; i += 100) { /* without and with a time limit */
        assert(confirmations(0, TF_ACK_DELAY, i) == LWIP_TCPIP_CORE_LOCKING); /* about to wait, one is held back */
        assert(pcb.flags == (LWIP_TCPIP_CORE_LOCKING ? 0 : TF_ACK_DELAY));
        assert(confirmations(0, 0, i) == 0);            /* everything is confirmed already */
        assert(confirmations(1460, TF_ACK_DELAY, i) == 0); /* no wait: the stack's own rhythm */
        no_memory = 1;
        assert(confirmations(0, TF_ACK_DELAY, i) == 0);
        LOCK_TCPIP_CORE();
        tcp_fasttmr(); /* the next tick: still no memory */
        assert(confirmed == 0);
        no_memory = 0;
        tcp_fasttmr(); /* late, but not lost */
        assert(confirmed == 1 && pcb.flags == 0);
        UNLOCK_TCPIP_CORE();
    }
    assert(!locked && netbuf_allocs == netbuf_frees);
    puts("SMSTCPIP TCP receive credit: PASS");
    return 0;
}
'''

function = """int tcp_output(struct tcp_pcb *pcb)
{
    struct pbuf *p;
    struct tcp_hdr *tcphdr;
    struct tcp_seg *seg = NULL;
    u32_t wnd = 0;

    """ + extract(OUT, "if (pcb->flags & TF_ACK_NOW &&") + """
    return ERR_OK;
}
""" + extract(TCP, "void tcp_fasttmr(void)") + "\n" + extract(API, "struct netbuf *\nnetconn_recv(struct netconn *conn)")
with tempfile.TemporaryDirectory(prefix="riptopl-recv-credit-") as temp:
    source = Path(temp) / "test.c"
    binary = Path(temp) / "test"
    source.write_text(header + function + checks, encoding="utf-8")
    for locking in (0, 1):
        subprocess.run(
            [os.environ.get("CC", "cc"), "-std=c99", "-O1", "-Wall", "-Wextra", "-Werror",
             "-DLWIP_TCPIP_CORE_LOCKING=%d" % locking, str(source), "-o", str(binary)],
            check=True,
        )
        subprocess.run([str(binary)], check=True, timeout=15)
