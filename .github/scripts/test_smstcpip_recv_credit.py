"""Exercise the real TCP receive credit path in both SMSTCPIP locking configurations.

The shipped core-locked stack dispatches API messages synchronously, so a
TCP receive must restore exactly the received window credit without using a
shared API-message slot. Keep the mailbox build's previous allocation and
error behavior. Neither timeout, EOF nor UDP receives grant TCP credit.

Before it waits, a TCP receive confirms what has come in so far: some servers
send the rest of their answer only after that, and the stack would hold the
confirmation back for up to 160 ms.
"""
from pathlib import Path
import os
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
API = (ROOT / "modules/network/SMSTCPIP/api_lib.c").read_text(encoding="utf-8")
CORE = (ROOT / "modules/network/SMSTCPIP/tcpip.c").read_text(encoding="utf-8")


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
#define ERR_OK 0
#define ERR_CONN -1
#define ERR_MEM -2
#define ERR_BUF -3
#define SYS_MBOX_NULL 0
#define SYS_ARCH_TIMEOUT 0xffffffffu
#define NETCONN_TCP 1
#define NETCONN_UDP 2
#define NETCONN_EVT_RCVMINUS 3
#define CLOSED 0
#define LISTEN 4
#define ESTABLISHED 5
#define TIME_WAIT 10
#define MEMP_NETBUF 1
#define MEMP_API_MSG 2
#define API_MSG_RECV 5
#define SYS_ARCH_DEC(v, n) ((v) -= (n))
#define TF_ACK_DELAY 1
#define TF_ACK_NOW 2
#define LOCK_TCPIP_CORE() (assert(!locked), locked = 1)
#define UNLOCK_TCPIP_CORE() (assert(locked), locked = 0)

struct pbuf { u16_t tot_len; };
struct tcp_pcb { int state, flags; };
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
static struct tcp_pcb pcb;
static struct netconn conn;
static struct netbuf udpbuf;
static void *queued;
static int timeout, exhaust_api, netbuf_allocs, netbuf_frees, api_allocs, api_frees;
static int credit_calls, credit_total, events, event_bytes, mailbox_frees;
static int locked, confirmed, fail_output, expect_before_wait;
int tcp_output(struct tcp_pcb *p)
{
    assert(locked && p == &pcb && (p->flags & TF_ACK_NOW));
    /* Match real tcp_output(): flags are cleared before pbuf_alloc(). */
    p->flags &= ~(TF_ACK_DELAY | TF_ACK_NOW);
    if (fail_output)
        return ERR_BUF;
    ++confirmed;
    return ERR_OK;
}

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
    assert(confirmed == expect_before_wait);
    if (timeout)
        return SYS_ARCH_TIMEOUT;
    *out = queued;
    return 0;
}
static void sys_mbox_fetch(int mbox, void **out)
{
    assert(mbox == 7 && !locked);
    assert(confirmed == expect_before_wait);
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
    timeout = exhaust_api = fail_output = 0;
    confirmed = expect_before_wait = 0;
    pcb.state = ESTABLISHED;
    pcb.flags = 0;
}
/* One receive with `waiting` bytes already here and the last packet confirmed or not: how many confirmations? */
static int confirmations(int waiting, int flags, int rcv_timeout, int state, int fail_out, int expect_wait)
{
    begin(NETCONN_TCP);
    conn.recv_avail = waiting;
    conn.recv_timeout = rcv_timeout;
    pcb.state = state;
    pcb.flags = flags;
    fail_output = fail_out;
    expect_before_wait = expect_wait;
    confirmed = 0;
    memp_free(MEMP_NETBUF, netconn_recv(&conn));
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

    for (i = 0; i < 2; ++i) {
        int rcv_to = i ? 0 : 100; /* cover both timed and untimed mailbox fetches */
        assert(confirmations(0, TF_ACK_DELAY, rcv_to, ESTABLISHED, 0, LWIP_TCPIP_CORE_LOCKING) == LWIP_TCPIP_CORE_LOCKING);
        assert(pcb.flags == (LWIP_TCPIP_CORE_LOCKING ? 0 : TF_ACK_DELAY));
        assert(confirmations(0, 0, rcv_to, ESTABLISHED, 0, 0) == 0);
        assert(confirmations(1460, TF_ACK_DELAY, rcv_to, ESTABLISHED, 0, 0) == 0);
        assert(pcb.flags == TF_ACK_DELAY);
        assert(confirmations(0, TF_ACK_DELAY, rcv_to, ESTABLISHED, 1, 0) == 0);
        assert(pcb.flags == TF_ACK_DELAY); /* retained for tcp_fasttmr retry on ERR_BUF */
        assert(confirmations(0, TF_ACK_DELAY, rcv_to, CLOSED, 0, 0) == 0);
        assert(confirmations(0, TF_ACK_DELAY, rcv_to, TIME_WAIT, 0, 0) == 0);
    }
    assert(!locked && netbuf_allocs == netbuf_frees);
    puts("SMSTCPIP TCP receive credit: PASS");
    return 0;
}
'''

function = extract(API, "struct netbuf *\nnetconn_recv(struct netconn *conn)")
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
