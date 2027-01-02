/*
 * USB tethering (RNDIS host) core for the PS2 IOP.
 * Adapted from nixietab/PS2RNDIS (https://github.com/nixietab/PS2RNDIS).
 *
 * Execution contexts:
 *   usbd callbacks  probe, attach, detach, transfer completions (never block)
 *   device_thread   RNDIS setup, then receive
 *   tx_thread       transmit (NetMan mode only; in-game modes use direct TX)
 *
 * usbd drops pending transfers on unplug WITHOUT calling their callbacks, so no
 * wait or allocation may depend on a completion arriving. Each attach or detach
 * changes `session`; work belonging to an old session is abandoned.
 *
 * IOP event flags: ClearEventFlag(ef, bits) does ef &= bits, so pass ~bit to
 * clear a bit.
 */
#include "irx_imports.h"
#include "rndis_core.h"

#ifdef DEBUG
#define RNDIS_LOG(...) printf("usbrndis: " __VA_ARGS__)
#else
#define RNDIS_LOG(...) \
    do {               \
    } while (0)
#endif

#define MSG_PACKET    0x00000001
#define MSG_INIT      0x00000002
#define MSG_HALT      0x00000003
#define MSG_QUERY     0x00000004
#define MSG_SET       0x00000005
#define MSG_RESET     0x00000006
#define MSG_INDICATE  0x00000007
#define MSG_KEEPALIVE 0x00000008
#define MSG_DONE      0x80000000

#define OID_PACKET_FILTER 0x0001010E
#define OID_PERMANENT_MAC 0x01010101
#define OID_CURRENT_MAC   0x01010102
#define PACKET_FILTER     0x0F /* directed | multicast | all-multicast | broadcast */

#define HDR_LEN 44 /* REMOTE_NDIS_PACKET_MSG header */

/* Slim IOP RAM footprint: 2 x 2048 B RX ring + 2 x 1600 B TX ring.
 * HDR_LEN (44) + RNDIS_FRAME_MAX (1514) = 1558 B fits comfortably inside 2048 B,
 * and REMOTE_NDIS_INITIALIZE_MSG advertises MAX_XFER to the device. */
#define RNDIS_RX_SIZE  2048
#define RNDIS_CTRL_SZ  1025 /* RNDIS requires the reply buffer to be at least this big */
#define RNDIS_RXQ      2    /* bulk IN transfers queued at once (power of two, max 4) */
#define RNDIS_TXQ      2    /* bulk OUT transfers queued at once */
#define RNDIS_MAX_XFER RNDIS_RX_SIZE
#define TAG_MASK       0x3fffffff

#define EV_DONE         1
#define EV_KICK         2
#define EV_XMIT         4
#define EV_TIMEOUT      8
#define MS_TICKS        36864
#define CTRL_TIMEOUT_MS 3000
#define RESP_TRIES      100 /* x 20 ms */

#define USB_ENDPOINT_HALT 0

/* One control-transfer channel per thread; seq identifies the in-flight transfer. */
struct chan
{
    int ev;
    const int id;
    volatile int seq, result, count, busy, busy_session;
};

struct device
{
    int id, config, ifnum, maxpkt_out, maxpkt_intr, in_addr, out_addr;
    int ctrl, in, out, intr;
};

static struct device dev = {.id = -1};
static volatile int session;
static volatile int link_up;
static u8 mac[6];
static u32 request_id;
static struct chan ctl = {.ev = -1, .id = 0};
static struct chan txctl = {.ev = -1, .id = 1};
static struct chan *const chans[] = {&ctl, &txctl};
static int rx_ev = -1, tx_ev = -1;
static int wake_ev = -1;
static int dev_thid = -1;
static int ldd_registered = 0;
#ifdef RNDIS_USE_TX_THREAD
static int xmit_ev = -1;
static int tx_thid = -1;
#else
static int tx_sema = -1;
#endif

static u8 ctrl_buf[1088] __attribute__((aligned(64)));
static volatile int notify_pending;
static u8 rxq_buf[RNDIS_RXQ][RNDIS_RX_SIZE] __attribute__((aligned(64)));
static volatile int rxq_res[RNDIS_RXQ], rxq_len[RNDIS_RXQ], rxq_done[RNDIS_RXQ];
/* Header + frame + pad byte, rounded to keep 64-byte alignment per slot. */
static u8 txq_buf[RNDIS_TXQ][(HDR_LEN + RNDIS_FRAME_MAX + 2 + 63) & ~63] __attribute__((aligned(64)));
static volatile int txq_res[RNDIS_TXQ], txq_done[RNDIS_TXQ];
static int tx_head, tx_pending, tx_session = -1;
static u8 intr_buf[64] __attribute__((aligned(64)));

/* Byte accesses: packed RNDIS fields may be unaligned. */
static u32 get32(const u8 *p)
{
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static void put32(u8 *p, u32 v)
{
    p[0] = (u8)v;
    p[1] = (u8)(v >> 8);
    p[2] = (u8)(v >> 16);
    p[3] = (u8)(v >> 24);
}

static void set_event(int ev, u32 bits)
{
    if (QueryIntrContext())
        iSetEventFlag(ev, bits);
    else
        SetEventFlag(ev, bits);
}

static void done(int result, int count, void *arg)
{
    u32 tag = (u32)arg;
    struct chan *c = chans[tag & 3];

    if ((tag >> 2) != ((u32)c->seq & TAG_MASK))
        return; /* completion of an abandoned transfer */
    c->result = result;
    c->count = count;
    c->busy = 0;
    set_event(c->ev, EV_DONE);
}

static unsigned int timeout_cb(void *arg)
{
    set_event(((struct chan *)arg)->ev, EV_TIMEOUT);
    return 0;
}

static int wait_chan(struct chan *c, int s, int timeout_ms)
{
    iop_sys_clock_t clk;
    u32 bits;
    int ret;

    ClearEventFlag(c->ev, ~(EV_TIMEOUT | EV_KICK));
    if (s != session)
        return -1;
    clk.hi = 0;
    clk.lo = (u32)timeout_ms * MS_TICKS;
    SetAlarm(&clk, timeout_cb, c);
    for (;;) {
        WaitEventFlag(c->ev, EV_DONE | EV_KICK | EV_TIMEOUT, WEF_OR, &bits);
        if (bits & EV_DONE) {
            ClearEventFlag(c->ev, ~EV_DONE);
            ret = c->result == USB_RC_OK ? c->count : -1;
            break;
        }
        if (s != session || (bits & EV_TIMEOUT)) {
            ret = -1;
            break;
        }
        ClearEventFlag(c->ev, ~EV_KICK);
    }
    CancelAlarm(timeout_cb, c);
    return ret;
}

static int ctrl_drain(struct chan *c, int s, int timeout_ms)
{
    if (c->busy && c->busy_session == s)
        wait_chan(c, s, timeout_ms);
    if ((c->busy && c->busy_session == s) || s != session)
        return -1;
    return 0;
}

static int control(struct chan *c, int s, int reqtype, int request, int value, int index,
                   void *data, int len, int timeout_ms)
{
    UsbDeviceRequest r;
    u32 tag;
    int rc;

    if (ctrl_drain(c, s, timeout_ms) < 0)
        return -1;

    r.requesttype = (u8)reqtype;
    r.request = (u8)request;
    r.value = (u16)value;
    r.index = (u16)index;
    r.length = (u16)len;

    ClearEventFlag(c->ev, ~(EV_DONE | EV_TIMEOUT | EV_KICK));
    if (s != session)
        return -1;
    tag = (((u32)++c->seq & TAG_MASK) << 2) | (u32)c->id;
    c->busy = 1;
    c->busy_session = s;
    if ((rc = sceUsbdTransferPipe(dev.ctrl, data, len, &r, done, (void *)tag)) != USB_RC_OK) {
        c->busy = 0;
        return -1;
    }
    return wait_chan(c, s, timeout_ms);
}

static void clear_halt(struct chan *c, int s, int ep_addr)
{
    control(c, s, USB_DIR_OUT | USB_RECIP_ENDPOINT, USB_REQ_CLEAR_FEATURE, USB_ENDPOINT_HALT,
            ep_addr, NULL, 0, CTRL_TIMEOUT_MS);
}

/* SEND_ENCAPSULATED_COMMAND (request 0x00) */
static int send_command(int s, const void *msg, int len)
{
    return control(&ctl, s, USB_DIR_OUT | USB_TYPE_CLASS | USB_RECIP_INTERFACE, 0x00, 0, dev.ifnum,
                   (void *)msg, len, CTRL_TIMEOUT_MS);
}

/* Static buffer: a timed-out transfer cannot be cancelled, so usbd may still read it. */
static void keepalive_reply(int s, u32 rid)
{
    static u8 reply[16] __attribute__((aligned(4)));

    if (ctrl_drain(&ctl, s, CTRL_TIMEOUT_MS) < 0)
        return;
    memset(reply, 0, sizeof(reply));
    put32(reply, MSG_KEEPALIVE | MSG_DONE);
    put32(reply + 4, sizeof(reply));
    put32(reply + 8, rid);
    send_command(s, reply, sizeof(reply));
}

/* Fetch a device-initiated control message and answer keepalives. */
static void service_control(int s)
{
    int n;

    if (ctl.busy && ctl.busy_session == s)
        n = wait_chan(&ctl, s, 1000);
    else
        n = control(&ctl, s, USB_DIR_IN | USB_TYPE_CLASS | USB_RECIP_INTERFACE, 0x01, 0,
                    dev.ifnum, ctrl_buf, RNDIS_CTRL_SZ, 1000);

    if (n >= 12 && get32(ctrl_buf) == MSG_KEEPALIVE)
        keepalive_reply(s, get32(ctrl_buf + 8));
}

static int rndis_command(int s)
{
    u32 type = get32(ctrl_buf), id = ++request_id;
    int len = (int)get32(ctrl_buf + 4), n, tries;

    put32(ctrl_buf + 8, id);
    if (send_command(s, ctrl_buf, len) < 0)
        return -1;

    for (tries = 0; tries < RESP_TRIES && s == session; tries++) {
        u32 rtype, rid;

        DelayThread(tries ? 20000 : 10000);
        if (ctl.busy && ctl.busy_session == s) {
            n = wait_chan(&ctl, s, 1000);
        } else {
            memset(ctrl_buf, 0, 32);
            n = control(&ctl, s, USB_DIR_IN | USB_TYPE_CLASS | USB_RECIP_INTERFACE, 0x01, 0, dev.ifnum,
                        ctrl_buf, RNDIS_CTRL_SZ, 1000);
        }
        if (n < 12)
            continue;
        rtype = get32(ctrl_buf);
        rid = get32(ctrl_buf + 8);

        if (rtype == (type | MSG_DONE) && (type == MSG_RESET || rid == id)) {
            u32 status = get32(ctrl_buf + (type == MSG_RESET ? 8 : 12));
            return status == 0 ? n : -1;
        }

        if (rtype == MSG_KEEPALIVE)
            keepalive_reply(s, rid);
    }
    RNDIS_LOG("no reply to msg %d\n", (int)type);
    return -1;
}

static void rndis_halt(int s)
{
    static u8 msg[12] __attribute__((aligned(4)));

    if (ctrl_drain(&ctl, s, CTRL_TIMEOUT_MS) < 0)
        return;
    memset(msg, 0, sizeof(msg));
    put32(msg, MSG_HALT);
    put32(msg + 4, sizeof(msg));
    put32(msg + 8, ++request_id);
    send_command(s, msg, sizeof(msg));
}

static int rndis_reset(int s)
{
    if (ctrl_drain(&ctl, s, CTRL_TIMEOUT_MS) < 0)
        return -1;
    memset(ctrl_buf, 0, 12);
    put32(ctrl_buf, MSG_RESET);
    put32(ctrl_buf + 4, 12);
    return rndis_command(s);
}

static int rndis_init(int s)
{
    if (ctrl_drain(&ctl, s, CTRL_TIMEOUT_MS) < 0)
        return -1;
    memset(ctrl_buf, 0, 24);
    put32(ctrl_buf, MSG_INIT);
    put32(ctrl_buf + 4, 24);
    put32(ctrl_buf + 12, 1); /* major version 1 (minor 0 at +16) */
    put32(ctrl_buf + 20, RNDIS_MAX_XFER);
    return rndis_command(s) >= 40 ? 0 : -1;
}

static int rndis_query_mac(int s)
{
    static const u32 oids[] = {OID_PERMANENT_MAC, OID_CURRENT_MAC};
    u32 len, off;
    int n, i;

    for (i = 0; i < (int)(sizeof(oids) / sizeof(oids[0])); i++) {
        if (ctrl_drain(&ctl, s, CTRL_TIMEOUT_MS) < 0)
            return -1;
        /* Linux sends a 48-byte input buffer for MAC queries (ActiveSync quirk). */
        memset(ctrl_buf, 0, 76);
        put32(ctrl_buf, MSG_QUERY);
        put32(ctrl_buf + 4, 76);
        put32(ctrl_buf + 12, oids[i]);
        put32(ctrl_buf + 16, 48);
        put32(ctrl_buf + 20, 20);
        n = rndis_command(s);
        if (n < 24)
            continue;
        len = get32(ctrl_buf + 16);
        off = get32(ctrl_buf + 20); /* counted from request ID at byte 8 */
        if (len < 6 || n < 14 || off > (u32)n - 14)
            continue;
        memcpy(mac, ctrl_buf + 8 + off, 6);
        return 0;
    }
    return -1;
}

static int rndis_set_filter(int s)
{
    if (ctrl_drain(&ctl, s, CTRL_TIMEOUT_MS) < 0)
        return -1;
    memset(ctrl_buf, 0, 32);
    put32(ctrl_buf, MSG_SET);
    put32(ctrl_buf + 4, 32);
    put32(ctrl_buf + 12, OID_PACKET_FILTER);
    put32(ctrl_buf + 16, 4);
    put32(ctrl_buf + 20, 20);
    put32(ctrl_buf + 28, PACKET_FILTER);
    return rndis_command(s) >= 16 ? 0 : -1;
}

static int bring_up(int s, int set_config)
{
    if (set_config) {
        control(&ctl, s, USB_DIR_OUT | USB_RECIP_DEVICE, USB_REQ_SET_CONFIGURATION, dev.config,
                0, NULL, 0, CTRL_TIMEOUT_MS);
        DelayThread(100000);
    } else {
        rndis_reset(s);
        DelayThread(100000);
    }
    if (rndis_init(s) < 0)
        return -1;
    if (rndis_query_mac(s) < 0)
        return -1;
    if (rndis_set_filter(s) < 0)
        return -1;
    return 0;
}

static void intr_done(int result, int count, void *arg)
{
    int s = (int)arg;
    (void)count;
    if (s != session || dev.intr < 0 || result != USB_RC_OK)
        return;
    notify_pending = 1;
    set_event(rx_ev, EV_DONE);
    if (s == session && dev.intr >= 0)
        sceUsbdTransferPipe(dev.intr, intr_buf, dev.maxpkt_intr, NULL, intr_done, arg);
}

static void receive(const u8 *p, int left)
{
    while (left >= HDR_LEN) {
        u32 msg = get32(p + 4), off = get32(p + 8), len = get32(p + 12);

        if (get32(p) != MSG_PACKET || msg < HDR_LEN || msg > (u32)left)
            return;
        if (off <= msg - 8 && len <= msg - 8 - off && len >= RNDIS_FRAME_MIN && len <= RNDIS_FRAME_MAX)
            rndis_backend_rx_frame(p + 8 + off, (int)len);
        p += msg;
        left -= (int)msg;
    }
}

static void tx_done(int result, int count, void *arg)
{
    u32 tag = (u32)arg;
    int i = (int)(tag & 3);

    (void)count;
    if ((tag >> 2) != ((u32)session & TAG_MASK))
        return;
    txq_res[i] = result;
    txq_done[i] = 1;
    set_event(tx_ev, EV_DONE);
}

static void tx_reap(int s, int keep)
{
    int failed = 0, stalled = 0;
    u32 bits;

    while (s == session && tx_pending > 0) {
        int i = tx_head;

        if (!txq_done[i]) {
            if (tx_pending <= keep && !failed)
                break;
            WaitEventFlag(tx_ev, EV_DONE | EV_KICK, WEF_OR | WEF_CLEAR, &bits);
            continue;
        }
        if (txq_res[i] != USB_RC_OK) {
            failed = 1;
            if (txq_res[i] == USB_RC_STALL)
                stalled = 1;
        }
        tx_head = (i + 1) % RNDIS_TXQ;
        tx_pending--;
    }
    if (stalled && s == session)
        clear_halt(&txctl, s, dev.out_addr);
}

static int send_frame_parts(int s, const void *hdr, int hdr_len, const void *data, int data_len)
{
    int len = hdr_len + data_len;
    int total = HDR_LEN + len;
    int wire = total;
    int i, rc;
    u8 *buf;

    if (len <= 0 || len > RNDIS_FRAME_MAX)
        return -1;

    if (s != tx_session) {
        tx_session = s;
        tx_head = tx_pending = 0;
    }
    tx_reap(s, RNDIS_TXQ - 1);
    if (s != session || !link_up)
        return -1;

    i = (tx_head + tx_pending) % RNDIS_TXQ;
    buf = txq_buf[i];
    memset(buf, 0, HDR_LEN);
    put32(buf, MSG_PACKET);
    put32(buf + 4, (u32)total);
    put32(buf + 8, HDR_LEN - 8);
    put32(buf + 12, (u32)len);
    if (hdr_len > 0)
        memcpy(buf + HDR_LEN, hdr, hdr_len);
    if (data_len > 0)
        memcpy(buf + HDR_LEN + hdr_len, data, data_len);
    if (dev.maxpkt_out > 0 && (wire % dev.maxpkt_out) == 0)
        buf[wire++] = 0;

    txq_done[i] = 0;
    rc = sceUsbdTransferPipe(dev.out, buf, wire, NULL, tx_done,
                             (void *)((((u32)s & TAG_MASK) << 2) | (u32)i));
    if (rc != USB_RC_OK)
        return -1;
    tx_pending++;
    return 0;
}

#ifdef RNDIS_USE_TX_THREAD
static void drain_tx(void)
{
    void *frame;
    int len;

    while ((len = rndis_backend_tx_next(&frame)) > 0) {
        int s = session;

        if (link_up && len <= RNDIS_FRAME_MAX)
            send_frame_parts(s, frame, len, NULL, 0);
        rndis_backend_tx_deq();
    }
}

static void tx_thread(void *arg)
{
    u32 bits;

    (void)arg;
    for (;;) {
        WaitEventFlag(xmit_ev, EV_XMIT, WEF_OR, &bits);
        ClearEventFlag(xmit_ev, ~EV_XMIT);
        drain_tx();
    }
}

void rndis_core_kick_tx(void)
{
    set_event(xmit_ev, EV_XMIT);
}
#else
int rndis_core_send_frame(const void *hdr, int hdr_len, const void *data, int data_len)
{
    int rc;

    if (tx_sema < 0 || !link_up)
        return -1;
    WaitSema(tx_sema);
    rc = send_frame_parts(session, hdr, hdr_len, data, data_len);
    SignalSema(tx_sema);
    return rc;
}
#endif

static void rx_done(int result, int count, void *arg)
{
    u32 tag = (u32)arg;
    int i = (int)(tag & 3);

    if ((tag >> 2) != ((u32)session & TAG_MASK))
        return;
    rxq_res[i] = result;
    rxq_len[i] = count;
    rxq_done[i] = 1;
    set_event(rx_ev, EV_DONE);
}

static int rx_submit(int s, int i)
{
    rxq_done[i] = 0;
    return sceUsbdTransferPipe(dev.in, rxq_buf[i], RNDIS_RX_SIZE, NULL, rx_done,
                               (void *)((((u32)s & TAG_MASK) << 2) | (u32)i));
}

static void rx_loop(int s)
{
    int errors = 0;
    u32 bits;

    while (s == session && errors < 16) {
        int head = 0, pending = 0, queued, failed = 0, stalled = 0;

        while (pending < RNDIS_RXQ && rx_submit(s, pending) == USB_RC_OK)
            pending++;
        queued = pending;
        if (!pending)
            failed = 1;

        while (pending && s == session) {
            if (notify_pending) {
                notify_pending = 0;
                service_control(s);
                continue;
            }
            if (!rxq_done[head]) {
                WaitEventFlag(rx_ev, EV_DONE | EV_KICK, WEF_OR | WEF_CLEAR, &bits);
                continue;
            }
            rxq_done[head] = 0;
            if (rxq_res[head] == USB_RC_OK) {
                errors = 0;
                receive(rxq_buf[head], rxq_len[head]);
            } else {
                failed = 1;
                if (rxq_res[head] == USB_RC_STALL)
                    stalled = 1;
            }
            if (failed || rx_submit(s, head) != USB_RC_OK) {
                failed = 1;
                pending--;
            }
            head = (head + 1) % queued;
        }
        if (failed && s == session) {
            errors++;
            if (stalled)
                clear_halt(&ctl, s, dev.in_addr);
            DelayThread(10000);
        }
    }
}

static void run_session(int s)
{
    int attempt, ok;

    if (dev.intr >= 0)
        sceUsbdTransferPipe(dev.intr, intr_buf, dev.maxpkt_intr, NULL, intr_done, (void *)(u32)s);

    while (s == session) {
        /* Allow the phone's USB gadget to finish reconfiguring after tether enable. */
        DelayThread(500000);
        ok = 0;
        for (attempt = 0; attempt < 3; attempt++) {
            if (bring_up(s, attempt == 0) == 0) {
                ok = 1;
                break;
            }
            if (s != session)
                return;
            DelayThread(1000000);
        }
        if (!ok) {
            rndis_halt(s);
            DelayThread(2000000);
            continue;
        }

        link_up = 1;
        rndis_backend_link_changed(1);

        notify_pending = 0;
        rx_loop(s);

        link_up = 0;
        rndis_backend_link_changed(0);
        DelayThread(1000000);
    }
}

static void device_thread(void *arg)
{
    int last = 0;
    u32 bits;

    (void)arg;
    for (;;) {
        int s = session;

        if (s != last && dev.id >= 0) {
            last = s;
            run_session(s);
        } else {
            last = s;
            WaitEventFlag(wake_ev, EV_KICK, WEF_OR | WEF_CLEAR, &bits);
        }
    }
}

struct found
{
    int config, ifnum;
    UsbEndpointDescriptor *in, *out, *intr;
};

static int find_rndis(int devId, struct found *f)
{
    UsbConfigDescriptor *cfg = NULL;

    memset(f, 0, sizeof(*f));
    f->ifnum = -1;
    while ((cfg = (UsbConfigDescriptor *)sceUsbdScanStaticDescriptor(devId, cfg, USB_DT_CONFIG)) != NULL) {
        u8 *base = (u8 *)cfg;
        u32 total = (u32)base[2] | ((u32)base[3] << 8);
        u8 *end = base + total;
        u8 *p = base;
        int section = 0;

        if (total < sizeof(UsbConfigDescriptor))
            continue;
        f->ifnum = -1;
        f->in = f->out = f->intr = NULL;
        while (p + 2 <= end && p[0] >= 2 && p + p[0] <= end) {
            if (p[1] == USB_DT_INTERFACE && p[0] >= 9) {
                if ((p[5] == 0xe0 && p[6] == 1 && p[7] == 3) ||
                    (p[5] == 0xef && p[6] == 4 && p[7] == 1) ||
                    (p[5] == 0x02 && p[6] == 2 && p[7] == 0xff)) {
                    f->ifnum = p[2];
                    f->config = cfg->bConfigurationValue;
                    section = 1;
                } else if (f->ifnum >= 0 && p[5] == USB_CLASS_DATA && p[3] == 0 && p[2] == f->ifnum + 1) {
                    section = 2;
                } else {
                    section = 0;
                }
            } else if (p[1] == USB_DT_ENDPOINT && p[0] >= 7) {
                UsbEndpointDescriptor *ep = (UsbEndpointDescriptor *)p;
                int type = ep->bmAttributes & USB_ENDPOINT_XFERTYPE_MASK;

                if (section == 1 && type == USB_ENDPOINT_XFER_INT)
                    f->intr = ep;
                else if (section == 2 && type == USB_ENDPOINT_XFER_BULK) {
                    if (ep->bEndpointAddress & USB_DIR_IN)
                        f->in = ep;
                    else
                        f->out = ep;
                }
            }
            p += p[0];
        }
        if (f->in != NULL && f->out != NULL)
            return 1;
    }
    return 0;
}

static struct found g_found;

static int probe(int devId)
{
    struct found f;
    int match = dev.id < 0 && find_rndis(devId, &f);

    if (match)
        g_found = f;
    return match;
}

static void kick(void)
{
    session++;
    set_event(wake_ev, EV_KICK);
    set_event(ctl.ev, EV_KICK);
    set_event(txctl.ev, EV_KICK);
    set_event(rx_ev, EV_KICK);
    set_event(tx_ev, EV_KICK);
}

static int attach(int devId)
{
    struct found f = g_found;

    if (dev.id >= 0)
        return -1;
    if (f.in == NULL || f.out == NULL) {
        if (!find_rndis(devId, &f))
            return -1;
        g_found = f;
    }
    dev.config = f.config;
    dev.ifnum = f.ifnum;
    dev.in_addr = f.in->bEndpointAddress;
    dev.out_addr = f.out->bEndpointAddress;
    dev.maxpkt_out = (f.out->wMaxPacketSizeLB | (f.out->wMaxPacketSizeHB << 8)) & 0x7ff;
    dev.maxpkt_intr = 8;
    if (f.intr != NULL) {
        int m = (f.intr->wMaxPacketSizeLB | (f.intr->wMaxPacketSizeHB << 8)) & 0x7ff;
        if (m > 0 && m <= (int)sizeof(intr_buf))
            dev.maxpkt_intr = m;
    }
    dev.ctrl = sceUsbdOpenPipe(devId, NULL);
    dev.in = sceUsbdOpenPipe(devId, f.in);
    dev.out = sceUsbdOpenPipeAligned(devId, f.out);
    dev.intr = f.intr != NULL ? sceUsbdOpenPipe(devId, f.intr) : -1;
    if (dev.ctrl < 0 || dev.in < 0 || dev.out < 0 || dev.maxpkt_out == 0)
        return -1;
    dev.id = devId;
    kick();
    return 0;
}

static int detach(int devId)
{
    if (devId == dev.id) {
        dev.id = -1;
        link_up = 0;
        memset(&g_found, 0, sizeof(g_found));
        kick();
    }
    return 0;
}

static sceUsbdLddOps ops = {NULL, NULL, "usbrndis", probe, attach, detach};

static int start_thread(void (*entry)(void *))
{
    iop_thread_t t;
    int id;

    memset(&t, 0, sizeof(t));
    t.attr = TH_C;
    t.thread = entry;
    t.stacksize = 0x800;
    t.priority = 42;
    id = CreateThread(&t);
    if (id < 0)
        return -1;
    if (StartThread(id, NULL) < 0) {
        DeleteThread(id);
        return -1;
    }
    return id;
}

static int new_event(void)
{
    iop_event_t ev;

    memset(&ev, 0, sizeof(ev));
    ev.attr = 2; /* EA_MULTI */
    return CreateEventFlag(&ev);
}

static void delete_events(void)
{
    int *const ev[] = {
        &ctl.ev,
        &txctl.ev,
        &rx_ev,
        &tx_ev,
        &wake_ev,
#ifdef RNDIS_USE_TX_THREAD
        &xmit_ev,
#endif
    };
    int i;

    for (i = 0; i < (int)(sizeof(ev) / sizeof(ev[0])); i++) {
        if (*ev[i] >= 0) {
            DeleteEventFlag(*ev[i]);
            *ev[i] = -1;
        }
    }
}

void rndis_core_stop(void)
{
    if (ldd_registered) {
        sceUsbdUnregisterLdd(&ops);
        ldd_registered = 0;
    }
    session++;
    link_up = 0;
    if (dev_thid >= 0) {
        TerminateThread(dev_thid);
        DeleteThread(dev_thid);
        dev_thid = -1;
    }
#ifdef RNDIS_USE_TX_THREAD
    if (tx_thid >= 0) {
        TerminateThread(tx_thid);
        DeleteThread(tx_thid);
        tx_thid = -1;
    }
#else
    if (tx_sema >= 0) {
        DeleteSema(tx_sema);
        tx_sema = -1;
    }
#endif
    delete_events();
}

int rndis_core_link_up(void)
{
    return link_up;
}

void rndis_core_get_mac(u8 out[6])
{
    memcpy(out, mac, 6);
}

int rndis_core_wait_link(int timeout_ms)
{
    int elapsed = 0;

    while (!link_up && elapsed < timeout_ms) {
        DelayThread(50000);
        elapsed += 50;
    }
    return link_up;
}

int rndis_core_start(void)
{
    ctl.ev = new_event();
    txctl.ev = new_event();
    rx_ev = new_event();
    tx_ev = new_event();
    wake_ev = new_event();
#ifdef RNDIS_USE_TX_THREAD
    xmit_ev = new_event();
    if (xmit_ev < 0) {
        rndis_core_stop();
        return -1;
    }
#else
    {
        iop_sema_t sema;
        memset(&sema, 0, sizeof(sema));
        sema.initial = 1;
        sema.max = 1;
        tx_sema = CreateSema(&sema);
        if (tx_sema < 0) {
            rndis_core_stop();
            return -1;
        }
    }
#endif
    if (ctl.ev < 0 || txctl.ev < 0 || rx_ev < 0 || tx_ev < 0 || wake_ev < 0) {
        rndis_core_stop();
        return -1;
    }
    dev_thid = start_thread(device_thread);
    if (dev_thid < 0) {
        RNDIS_LOG("device thread failed\n");
        rndis_core_stop();
        return -1;
    }
#ifdef RNDIS_USE_TX_THREAD
    tx_thid = start_thread(tx_thread);
    if (tx_thid < 0) {
        RNDIS_LOG("tx thread failed\n");
        rndis_core_stop();
        return -1;
    }
#endif
    if (sceUsbdRegisterLdd(&ops) != 0) {
        RNDIS_LOG("sceUsbdRegisterLdd failed\n");
        rndis_core_stop();
        return -1;
    }
    ldd_registered = 1;
    return 0;
}
