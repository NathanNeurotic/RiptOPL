#!/usr/bin/env python3
"""A slow SMB1 server costs one late reply, not the session.

The in-game SMB1 reader (modules/iopcore/cdvdman/smb.c) gives each reply 10 seconds. A reply that
misses that deadline used to close the session, so every later read and VMC write failed until the
next launch, and a lost packet during negotiation put the launch on the red screen. Now a missed
deadline keeps the session: the next request first takes the rest of the late reply off the socket
(smb_Resync), and a request whose reply timed out is sent again, up to three times. Negotiation opens
a fresh socket for each of up to four attempts.

This compiles the whole of smb.c on the host against a scripted server that answers NEGOTIATE,
READ_ANDX and WRITE_ANDX over a fake SMSTCPIP socket (its recvfrom() header/payload split included),
with a virtual clock, and checks:
  - a read and a VMC page write whose first reply comes after the deadline still succeed, on the same
    session, and the late reply is not taken for the next one;
  - a late reply that arrives in pieces, after a keep-alive, and times out again part-way through, is
    still taken off whole;
  - a server that never answers fails each request within a bounded time (a read after its three
    10 s deadlines) and the session is closed after three drains in a row that get nothing;
  - negotiation that gets no reply on its first attempt succeeds on a fresh socket, and gives up
    after four attempts;
  - a session lost in the middle of a game (#607) is opened again: after the server closed it, or after
    a request could not be sent, or after a refusal that says the session or the file is gone, the
    request is repeated with the files' new FIDs. A request that waited for the semaphore while another
    thread reconnected goes out with its file's new FID, also when the server numbers the new
    connection's files the other way round (the image gets the VMC's old number and the VMC the
    image's): the page lands in the VMC and the read comes from the image. A VMC the reconnect could
    not open again is sent nothing until it opens. Any other refusal (a bad sector), and a write the
    server takes with a Count of 0, leave the session alone. With the server away, one reconnect is
    tried, then none for 20 seconds while requests fail at once.
No console network or PS2 toolchain is needed; hardware validation is a separate step.
"""
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SMB_C = ROOT / 'modules/iopcore/cdvdman/smb.c'
CC = os.environ.get('CC') or shutil.which('cc') or shutil.which('gcc')

HEADERS = {
    'tamtypes.h': r'''
#pragma once
#include <stdint.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;
''',
    'usbhdfsd-common.h': '#pragma once\ntypedef struct { unsigned long long sector; unsigned int count; } bd_fragment_t;\n',
    'sysclib.h': '#pragma once\n#include <string.h>\n#include <stdio.h>\n',
    'intrman.h': '#pragma once\n',
    'sifman.h': '#pragma once\n',
    'smsutils.h': '#pragma once\n',
    'smstcpip.h': r'''
#pragma once
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
''',
    'thbase.h': r'''
#pragma once
#include <tamtypes.h>
typedef struct { u32 lo, hi; } iop_sys_clock_t;
void GetSystemTime(iop_sys_clock_t *clock);
int DelayThread(int usec);
''',
    'thsemap.h': r'''
#pragma once
typedef struct { int attr, option, initial, max; } iop_sema_t;
int CreateSema(iop_sema_t *sema);
int DeleteSema(int sema);
int WaitSema(int sema);
int SignalSema(int sema);
''',
}

HARNESS = r'''
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tamtypes.h>
#include <thbase.h>
#include <thsemap.h>
#include <smstcpip.h>
#include "oplsmb.h"
#include "smb.h"
#include "cdvd_config.h"

struct cdvdman_settings_smb cdvdman_settings;

int smb_Disconnect(void);
int OpenTCPSession(struct in_addr dst_IP, u16 dst_port);
extern int smb_io_sema;

/* Virtual clock: DelayThread() is the only thing that moves it. */
static unsigned long long now_us;
void GetSystemTime(iop_sys_clock_t *clock)
{
    unsigned long long ticks = now_us * 36864ULL / 1000ULL;
    clock->lo = (u32)ticks;
    clock->hi = (u32)(ticks >> 32);
}
int DelayThread(int usec)
{
    now_us += (unsigned long long)usec;
    return 0;
}
static int sema_held;
int CreateSema(iop_sema_t *sema) { (void)sema; return 1; }
int DeleteSema(int sema) { (void)sema; return 0; }
static void (*on_wait)(void); /* runs once, as another thread would while this one waits */
int WaitSema(int sema)
{
    void (*f)(void) = on_wait;
    (void)sema;
    assert(!sema_held);
    on_wait = NULL;
    if (f)
        f();
    sema_held = 1;
    return 0;
}
int SignalSema(int sema) { (void)sema; assert(sema_held); sema_held = 0; return 0; }

/* The server. Each request it answers is queued as a reply that becomes readable at a set time,
   cut into TCP segments of seg_size bytes, optionally after an NBSS keep-alive. */
#define NEVER (-1LL)
static long long delay_us[16]; /* by request number: when its reply comes, or NEVER */
static int requests, seg_size = 1460, keepalive_first, sockets, closes, live_socket = -1;
static int read_requests, write_requests, negotiate_requests;
/* The session (#607): the FIDs open on this connection (checked when check_fids is set), a READ status
   to refuse that many READs with, a WRITE that stores nothing, a request the server takes and then closes the
   connection, a send that fails, a server that accepts a connection and never answers NEGOTIATE, a VMC open
   refused as a server still holding the old session's handle refuses it, and the numbers the next opens get
   (fid_plan: a server that numbers each connection's files afresh). The VMC is a file of its own: a READ or
   WRITE with its FID on this connection goes there, any other to the image. */
static u16 open_fids[4], next_fid = 0x4100, last_fid, vmc_server_fid = 0xFFFF, fid_plan[2];
static int nopen, check_fids, refuse_reads, write_count_zero, peer_close_next, peer_closed, send_fails, silent_negotiate, connects;
static int refuse_vmc_open, nplan;
static u32 read_status;
static u8 file[1 << 20], vmc_file[1 << 16];
static u8 wire[1 << 18];
static int wire_len, wire_pos;
static struct { int end; unsigned long long at; } segs[256];
static int nsegs, seg_pos;
static u8 request[1 << 17];
static int request_len;

static void queue(const u8 *bytes, int len, unsigned long long at)
{
    int off = 0;
    while (off < len) {
        int n = len - off < seg_size ? len - off : seg_size;
        memcpy(&wire[wire_len], bytes + off, n);
        wire_len += n;
        off += n;
        segs[nsegs].end = wire_len;
        segs[nsegs].at = at;
        nsegs++;
    }
}

static void put_nbss(u8 *out, u8 type, int len)
{
    out[0] = type;
    out[1] = (u8)(len >> 16);
    out[2] = (u8)(len >> 8);
    out[3] = (u8)len;
}

static void answer(void)
{
    static u8 reply[1 << 17];
    SMBHeader_t *rh = (SMBHeader_t *)&request[4];
    long long delay = delay_us[requests < 16 ? requests : 15];
    int len = 0, i, known = 0;
    u32 status = 0;
    requests++;
    memset(reply, 0, sizeof(reply));
    if (peer_close_next) { /* the server ends the session: this request gets no reply */
        peer_close_next = 0;
        peer_closed = 1;
        return;
    }
    if (rh->Cmd == SMB_COM_READ_ANDX || rh->Cmd == SMB_COM_WRITE_ANDX) {
        if (rh->Cmd == SMB_COM_READ_ANDX)
            read_requests++;
        else
            write_requests++;
        last_fid = rh->Cmd == SMB_COM_READ_ANDX ? ((ReadAndXRequest_t *)rh)->FID : ((WriteAndXRequest_t *)rh)->FID;
        for (i = 0; i < nopen; i++)
            known |= open_fids[i] == last_fid;
        if (check_fids && !known)
            status = 0xC0000008; /* STATUS_INVALID_HANDLE */
        else if (rh->Cmd == SMB_COM_READ_ANDX && refuse_reads > 0) {
            refuse_reads--;
            status = read_status;
        }
    }
    if (rh->Cmd == SMB_COM_OPEN_ANDX && refuse_vmc_open && ((OpenAndXRequest_t *)rh)->AccessMask == 2)
        status = 0xC0000043; /* STATUS_SHARING_VIOLATION */
    if (status) {
        SMBHeader_t *r = (SMBHeader_t *)&reply[4];
        r->Magic = SMB_MAGIC;
        r->Cmd = rh->Cmd;
        r->Eclass = (short)(status & 0xFFFF);
        r->Ecode = (short)(status >> 16);
        len = sizeof(SMBHeader_t) + 3; /* WordCount 0, ByteCount 0 */
    } else if (rh->Cmd == SMB_COM_SESSION_SETUP_ANDX) {
        SessionSetupAndXResponse_t *r = (SessionSetupAndXResponse_t *)&reply[4];
        r->smbH.Magic = SMB_MAGIC;
        r->smbH.Cmd = rh->Cmd;
        r->smbH.UID = 0x0800;
        r->smbWordcount = 3;
        r->smbAndxCmd = SMB_COM_NONE;
        len = sizeof(SessionSetupAndXResponse_t);
    } else if (rh->Cmd == SMB_COM_TREE_CONNECT_ANDX) {
        TreeConnectAndXResponse_t *r = (TreeConnectAndXResponse_t *)&reply[4];
        r->smbH.Magic = SMB_MAGIC;
        r->smbH.Cmd = rh->Cmd;
        r->smbH.TID = 0x0900;
        r->smbWordcount = 3;
        r->smbAndxCmd = SMB_COM_NONE;
        len = sizeof(TreeConnectAndXResponse_t);
    } else if (rh->Cmd == SMB_COM_OPEN_ANDX) {
        OpenAndXResponse_t *r = (OpenAndXResponse_t *)&reply[4];
        r->smbH.Magic = SMB_MAGIC;
        r->smbH.Cmd = rh->Cmd;
        r->smbWordcount = 15;
        r->smbAndxCmd = SMB_COM_NONE;
        r->FID = nplan > 0 ? fid_plan[2 - nplan--] : next_fid++; /* a new number for every open, unless planned */
        if (((OpenAndXRequest_t *)rh)->AccessMask == 2)
            vmc_server_fid = r->FID;
        assert(nopen < 4);
        open_fids[nopen++] = r->FID;
        len = sizeof(OpenAndXResponse_t);
    } else if (rh->Cmd == SMB_COM_NEGOTIATE) {
        NegotiateProtocolResponse_t *r = (NegotiateProtocolResponse_t *)&reply[4];
        negotiate_requests++;
        if (silent_negotiate)
            return;
        r->smbH.Magic = SMB_MAGIC;
        r->smbH.Cmd = SMB_COM_NEGOTIATE;
        r->smbWordcount = 17;
        r->SecurityMode = 0; /* share level, no password */
        r->MaxMpxCount = 2;
        r->KeyLength = 8;
        r->ByteCount = 8 + 3;
        memcpy(&r->ByteField[8], "WG", 3);
        len = sizeof(NegotiateProtocolResponse_t) + 8 + 3;
    } else if (rh->Cmd == SMB_COM_READ_ANDX) {
        ReadAndXRequest_t *q = (ReadAndXRequest_t *)&request[4];
        ReadAndXResponse_t *r = (ReadAndXResponse_t *)&reply[4];
        int n = q->MaxCountLow | (q->MaxCountHigh << 16);
        r->smbH.Magic = SMB_MAGIC;
        r->smbH.Cmd = SMB_COM_READ_ANDX;
        r->smbWordcount = 12;
        r->DataOffset = sizeof(ReadAndXResponse_t);
        r->DataLengthLow = (u16)n;
        r->DataLengthHigh = (u16)(n >> 16);
        memcpy(&reply[4 + sizeof(ReadAndXResponse_t)], q->FID == vmc_server_fid ? &vmc_file[q->OffsetLow] : &file[q->OffsetLow], n);
        len = sizeof(ReadAndXResponse_t) + n;
    } else if (rh->Cmd == SMB_COM_WRITE_ANDX) {
        WriteAndXRequest_t *q = (WriteAndXRequest_t *)&request[4];
        WriteAndXResponse_t *r = (WriteAndXResponse_t *)&reply[4];
        int n = q->DataLengthLow | (q->DataLengthHigh << 16);
        memcpy(q->FID == vmc_server_fid ? &vmc_file[q->OffsetLow] : &file[q->OffsetLow], &request[4 + q->DataOffset], n);
        r->smbH.Magic = SMB_MAGIC;
        r->smbH.Cmd = SMB_COM_WRITE_ANDX;
        r->smbWordcount = 6;
        r->Count = write_count_zero ? 0 : (u16)n;
        len = sizeof(WriteAndXResponse_t);
    } else {
        printf("FAIL: unexpected command 0x%02x\n", rh->Cmd);
        exit(1);
    }
    if (delay == NEVER)
        return;
    if (keepalive_first) {
        u8 ka[4];
        put_nbss(ka, 0x85, 0);
        queue(ka, 4, now_us + (unsigned long long)delay);
    }
    put_nbss(reply, 0, len);
    queue(reply, len + 4, now_us + (unsigned long long)delay);
}

static int fake_send(int s, void *data, int size, unsigned int flags)
{
    (void)flags;
    assert(s == live_socket);
    if (send_fails) {
        send_fails--;
        return -1;
    }
    memcpy(&request[request_len], data, size);
    request_len += size;
    if (request_len >= 4) {
        int want = 4 + ((request[1] << 16) | (request[2] << 8) | request[3]);
        assert(request_len <= want);
        if (request_len == want) {
            answer();
            request_len = 0;
        }
    }
    return size;
}

/* SMSTCPIP lwip_recvfrom() (modules/network/SMSTCPIP/sockets.c) over the queued segments. */
static int fake_recvfrom(int s, void *header, int index, void *payload, int plen, unsigned int flags, struct sockaddr *from, socklen_t *fromlen)
{
    int avail, copylen = 0;
    (void)from; (void)fromlen;
    assert(flags == 0x40 && s == live_socket);
    if (peer_closed && seg_pos >= nsegs)
        return 0; /* the server closed the connection */
    if (seg_pos >= nsegs || segs[seg_pos].at > now_us)
        return -1; /* EWOULDBLOCK */
    avail = segs[seg_pos].end - wire_pos;
    if (index) {
        if (avail >= 63) {
            memcpy(header, &wire[wire_pos], 63);
            index = ((u8 *)header)[index] + 4;
        }
        if (avail < 63 || index > avail) {
            memcpy(header, &wire[wire_pos], avail);
            copylen = avail;
            avail = 0;
        } else {
            copylen = index;
            avail -= index;
        }
    }
    if (avail) {
        if (plen > avail)
            plen = avail;
        memcpy(payload, &wire[wire_pos + index], plen);
        copylen += plen;
    }
    wire_pos += copylen;
    if (wire_pos == segs[seg_pos].end)
        seg_pos++;
    return copylen;
}

static void new_connection(void)
{
    wire_len = wire_pos = nsegs = seg_pos = request_len = 0;
    nopen = peer_closed = 0; /* a new connection: the server holds no open file for it */
    vmc_server_fid = 0xFFFF;
}
static int fake_socket(int d, int t, int p) { (void)d; (void)t; (void)p; new_connection(); live_socket = 10 + ++sockets; return live_socket; }
static int fake_setsockopt(int s, int l, int o, const void *v, socklen_t n) { (void)s; (void)v; (void)n; return (l == SOL_SOCKET && o == SO_RCVTIMEO) ? -1 : 0; } /* no SO_RCVTIMEO: receives poll */
static int fake_connect(int s, struct sockaddr *a, socklen_t n) { (void)a; (void)n; assert(s == live_socket); connects++; return 0; }
static int fake_close(int s) { assert(s == live_socket); live_socket = -1; closes++; return 0; }
static u32 fake_inet_addr(const char *cp) { (void)cp; return 0x0164a8c0; }

int (*plwip_close)(int s) = fake_close;
int (*plwip_connect)(int s, struct sockaddr *name, socklen_t namelen) = fake_connect;
int (*plwip_recv)(int s, void *mem, int len, unsigned int flags);
int (*plwip_recvfrom)(int s, void *mem, int hlen, void *payload, int plen, unsigned int flags, struct sockaddr *from, socklen_t *fromlen) = fake_recvfrom;
int (*plwip_send)(int s, void *dataptr, int size, unsigned int flags) = fake_send;
int (*plwip_socket)(int domain, int type, int protocol) = fake_socket;
int (*plwip_setsockopt)(int s, int level, int optname, const void *optval, socklen_t optlen) = fake_setsockopt;
u32 (*pinet_addr)(const char *cp) = fake_inet_addr;

static void hash(server_specs_t *ss) { (void)ss; }
/* device-smb.c's: it opens the game image again after a reconnect (one part here). */
int DeviceSmbOpenImage(int (*open_file)(char *filename, u8 *FID, int Write), char *path, u8 *fids)
{
    int r;
    strcpy(path, "\\DVD\\GAME.ISO");
    r = open_file(path, fids, 0);
    return r > 0 ? 1 : r;
}
static u32 caps;

static u8 image_byte(int i) { return (u8)(i * 7 + (i >> 11)); }

static void reset(void)
{
    int i;
    smb_Disconnect();
    now_us = 0;
    requests = read_requests = write_requests = negotiate_requests = sockets = closes = connects = 0;
    keepalive_first = 0;
    check_fids = refuse_reads = write_count_zero = peer_close_next = send_fails = silent_negotiate = refuse_vmc_open = nplan = 0;
    read_status = 0;
    seg_size = 1460;
    for (i = 0; i < 16; i++)
        delay_us[i] = 0;
    for (i = 0; i < (int)sizeof(file); i++)
        file[i] = image_byte(i);
    for (i = 0; i < (int)sizeof(vmc_file); i++)
        vmc_file[i] = (u8)(i * 13 + 0x55);
}

static int image_intact(int off, int n)
{
    int i;
    for (i = off; i < off + n; i++)
        if (file[i] != image_byte(i))
            return 0;
    return 1;
}

static int negotiated(void)
{
    reset();
    return smb_NegotiateProtocol("192.168.1.100", 445, "", "", &caps, hash) == 1;
}

/* mcemu opens its VMC with smb_OpenAndX, which gives it the card's number to pass in place of a FID. */
static char vmc_name[] = "\\VMC\\card.bin";
static u16 vmc_card;

/* A negotiated connection, the image at FID 0x4000 (any FID is taken: check_fids is off) and the VMC open. */
static int connected(void)
{
    if (!negotiated())
        return 0;
    cdvdman_settings.common.NumParts = 1;
    cdvdman_settings.FIDs[0] = 0x4000;
    if (smb_OpenAndX(vmc_name, (u8 *)&vmc_card, 1) <= 0)
        return 0;
    requests = 0;
    closes = 0;
    return 1;
}

/* A game's session as DeviceFSInit and mcemu leave it: logged on, the share connected, the image (one
   part) open, and the VMC open for writing. */
static int mounted(void)
{
    if (!negotiated())
        return 0;
    check_fids = 1;
    cdvdman_settings.common.NumParts = 1;
    return smb_SessionSetupAndX(caps) > 0 && smb_TreeConnectAndX("\\\\192.168.1.100\\PS2SMB") > 0 &&
           smb_OpenAndX("\\DVD\\GAME.ISO", (u8 *)&cdvdman_settings.FIDs[0], 0) > 0 && smb_OpenAndX(vmc_name, (u8 *)&vmc_card, 1) > 0;
}

/* What another thread's reconnect leaves while a request waits: the image has a new FID on the server,
   and its slot holds it. */
static void renew_image_fid(void)
{
    open_fids[0] = next_fid++;
    cdvdman_settings.FIDs[0] = open_fids[0];
}

/* Another thread's disc read finds the session closed and reconnects, and the server refuses the VMC: it
   still holds the old session's handle. */
static void read_reconnects_without_vmc(void)
{
    static u8 b[2048];
    peer_close_next = 1;
    refuse_vmc_open = 1;
    assert(smb_ReadCD(0, 1, b, 0) == (int)sizeof(b));
}

/* The server numbers the new connection's files the other way round: the image, opened first, gets the
   VMC's old number, and the VMC the image's. */
static void swap_numbers(void)
{
    fid_plan[0] = vmc_server_fid;
    fid_plan[1] = cdvdman_settings.FIDs[0];
    nplan = 2;
}

/* Another thread's disc read, or VMC page, finds the session closed and reconnects with them swapped. */
static void read_reconnects_swapped(void)
{
    static u8 b[2048];
    swap_numbers();
    peer_close_next = 1;
    assert(smb_ReadCD(0, 1, b, 0) == (int)sizeof(b) && memcmp(b, file, sizeof(b)) == 0);
}
static void page_reconnects_swapped(void)
{
    static u8 p[512];
    memset(p, 0x21, sizeof(p));
    swap_numbers();
    peer_close_next = 1;
    assert(smb_WriteFile(vmc_card, 0, 0, p, sizeof(p)) == (int)sizeof(p) && memcmp(vmc_file, p, sizeof(p)) == 0);
}

static int failures;
#define CHECK(cond, what) do { if (!(cond)) { printf("FAIL: %s (line %d)\n", what, __LINE__); failures++; } } while (0)

int main(void)
{
    static u8 buf[8192], page[512];
    unsigned long long t0;
    int r, i;

    /* A read whose reply comes 12 s late: sent again on the same session, and the late reply
       is not taken for the next reply. */
    CHECK(connected(), "negotiate");
    delay_us[0] = 12000000;
    r = smb_ReadCD(2, 1, buf, 0);
    CHECK(r == 2048, "late read reply: the read succeeds");
    CHECK(memcmp(buf, &file[4096], 2048) == 0, "late read reply: the data is the server's");
    CHECK(read_requests == 2 && closes == 0, "late read reply: one retry, session kept");
    r = smb_ReadCD(0, 1, buf, 0);
    CHECK(r == 2048 && memcmp(buf, &file[0], 2048) == 0, "the next read gets its own reply");
    CHECK(read_requests == 3 && closes == 0, "the next read: one request");

    /* A VMC page write whose reply comes late: written again, the page is on the server, and the
       next page write succeeds at once. */
    CHECK(connected(), "negotiate");
    delay_us[0] = 15000000;
    memset(page, 0x5A, sizeof(page));
    r = smb_WriteFile(vmc_card, 8192, 0, page, sizeof(page));
    CHECK(r == (int)sizeof(page), "late write reply: the write succeeds");
    CHECK(memcmp(&vmc_file[8192], page, sizeof(page)) == 0, "late write reply: the page is stored");
    CHECK(write_requests == 2 && closes == 0, "late write reply: one retry, session kept");
    t0 = now_us;
    memset(page, 0x3C, sizeof(page));
    r = smb_WriteFile(vmc_card, 8704, 0, page, sizeof(page));
    CHECK(r == (int)sizeof(page) && memcmp(&vmc_file[8704], page, sizeof(page)) == 0, "the next write");
    CHECK(now_us - t0 < 1000000, "the next write does not wait");

    /* A late reply after a keep-alive, in 100-byte segments, whose drain times out once part-way. */
    CHECK(connected(), "negotiate");
    keepalive_first = 1;
    seg_size = 100;
    delay_us[0] = 25000000; /* past the first reply deadline and the first drain deadline */
    delay_us[1] = 0;
    r = smb_ReadCD(0, 2, buf, 0);
    CHECK(r == 4096 && memcmp(buf, &file[0], 4096) == 0, "pieced late reply: the read succeeds");
    CHECK(closes == 0, "pieced late reply: session kept");
    keepalive_first = 0;
    seg_size = 1460;
    r = smb_ReadCD(32, 1, buf, 0);
    CHECK(r == 2048 && memcmp(buf, &file[65536], 2048) == 0, "after the pieced reply: in step");

    /* A server that never answers: each request fails in bounded time, and after three silent
       drains the session is closed, so later requests fail at once. */
    CHECK(connected(), "negotiate");
    for (i = 0; i < 16; i++)
        delay_us[i] = NEVER;
    t0 = now_us;
    r = smb_ReadCD(0, 1, buf, 0);
    CHECK(r < 0, "silent server: the read fails");
    CHECK(now_us - t0 == 30000000ULL, "silent server: after its three 10 s deadlines");
    CHECK(closes == 0, "silent server: the session is kept while the reply may still come");
    t0 = now_us;
    r = smb_WriteFile(vmc_card, 0, 0, page, sizeof(page));
    CHECK(r <= 0 && now_us - t0 == 10000000ULL, "silent server: the next request waits one more drain");
    CHECK(closes == 1, "silent server: the session is closed after three silent drains");
    CHECK(write_requests == 0, "silent server: nothing is sent while out of step");
    t0 = now_us;
    r = smb_WriteFile(vmc_card, 0, 0, page, sizeof(page));
    CHECK(r <= 0 && now_us - t0 == 0, "after it, a write fails at once");

    /* Negotiation: no reply on the first socket, then a reply on a fresh one. */
    reset();
    delay_us[0] = NEVER;
    r = smb_NegotiateProtocol("192.168.1.100", 445, "", "", &caps, hash);
    CHECK(r == 1, "negotiate: succeeds on the second attempt");
    CHECK(sockets == 2 && negotiate_requests == 2, "negotiate: a fresh socket for the retry");
    CHECK(now_us >= 10000000ULL && now_us < 13000000ULL, "negotiate: retried after one deadline");

    /* Negotiation that never gets a reply gives up after four attempts (about 43 s). */
    reset();
    for (i = 0; i < 16; i++)
        delay_us[i] = NEVER;
    r = smb_NegotiateProtocol("192.168.1.100", 445, "", "", &caps, hash);
    CHECK(r < 0, "negotiate: fails when the server never answers");
    CHECK(sockets == 4 && negotiate_requests == 4, "negotiate: four attempts");
    CHECK(now_us >= 40000000ULL && now_us <= 45000000ULL, "negotiate: about 43 s in all");
    CHECK(live_socket < 0, "negotiate: no socket left open");

    /* #607: a reconnect while a read waits for the semaphore. The read goes out with the image's
       FID as it is now, not the one its caller took before it waited (a server may give the old
       number to another file). */
    CHECK(mounted(), "mount");
    on_wait = renew_image_fid;
    i = read_requests;
    r = smb_ReadCD(2, 1, buf, 0);
    CHECK(r == 2048 && memcmp(buf, &file[4096], 2048) == 0, "reconnect while waiting: the read succeeds");
    CHECK(last_fid == cdvdman_settings.FIDs[0] && read_requests == i + 1, "reconnect while waiting: sent once, with the new FID");

    /* A read the server refuses on a working session (a bad sector) fails, with no reconnect: a new
       session would be refused the same way. The session stays, and the next read works. */
    CHECK(mounted(), "mount");
    read_status = 0xC0000185; /* STATUS_IO_DEVICE_ERROR */
    refuse_reads = 1;
    i = connects;
    r = smb_ReadCD(0, 1, buf, 0);
    CHECK(r < 0 && connects == i && read_requests == 1 && live_socket >= 0, "refused read: fails, sent once, no reconnect");
    r = smb_ReadCD(0, 1, buf, 0);
    CHECK(r == 2048 && memcmp(buf, &file[0], 2048) == 0 && connects == i, "after the refused read: the next read works");

    /* A refusal that says the share connection is gone (the server closed it under the session): the
       session is ended, opened again, and the read repeated. */
    CHECK(mounted(), "mount");
    read_status = 0xC00000C9; /* STATUS_NETWORK_NAME_DELETED */
    refuse_reads = 1;
    i = connects;
    r = smb_ReadCD(1, 1, buf, 0);
    CHECK(r == 2048 && memcmp(buf, &file[2048], 2048) == 0 && connects == i + 1, "share gone: the read works after one reconnect");

    /* The same from Samba with its NT statuses off (old NAS firmware), which says it with ERRDOS/64. */
    CHECK(mounted(), "mount");
    read_status = 0x00400001; /* ERRDOS/64 */
    refuse_reads = 1;
    i = connects;
    r = smb_ReadCD(1, 1, buf, 0);
    CHECK(r == 2048 && memcmp(buf, &file[2048], 2048) == 0 && connects == i + 1, "share gone, DOS form: the read works after one reconnect");

    /* A VMC page write waits while another thread reconnects and the VMC cannot be opened again. It tries
       the card once more and fails without sending FID 0xFFFF, whose refusal would end the new session;
       the next disc read needs no reconnect. Once the server lets the card go, the next page opens it. */
    CHECK(mounted(), "mount");
    on_wait = read_reconnects_without_vmc;
    i = write_requests;
    r = smb_WriteFile(vmc_card, 0, 0, page, sizeof(page));
    CHECK(r < 0 && write_requests == i && vmc_server_fid == 0xFFFF && live_socket >= 0, "VMC not opened again: the waiting write fails unsent, the session stays");
    i = connects;
    r = smb_ReadCD(0, 1, buf, 0);
    CHECK(r == 2048 && memcmp(buf, &file[0], 2048) == 0 && connects == i, "VMC not opened again: the next read needs no reconnect");
    refuse_vmc_open = 0;
    memset(page, 0x42, sizeof(page));
    r = smb_WriteFile(vmc_card, 512, 0, page, sizeof(page));
    CHECK(r == (int)sizeof(page) && memcmp(&vmc_file[512], page, sizeof(page)) == 0 && last_fid == vmc_server_fid && connects == i,
          "VMC let go: the next page opens the card and is written there");

    /* #607, the gap between a request taking its file and the semaphore: another thread reconnects, and the
       server numbers the new connection's files the other way round, so each file's old number is now the
       other's. A VMC page, a VMC read and a disc read that waited go to their own files. */
    CHECK(mounted(), "mount");
    on_wait = read_reconnects_swapped;
    i = connects;
    memset(page, 0x5C, sizeof(page));
    r = smb_WriteFile(vmc_card, 4096, 0, page, sizeof(page));
    CHECK(r == (int)sizeof(page) && memcmp(&vmc_file[4096], page, sizeof(page)) == 0 && image_intact(0, 8192) && connects == i + 1,
          "swapped FIDs: the waiting VMC page is written to the VMC, not the image");
    CHECK(last_fid == vmc_server_fid && open_fids[0] == fid_plan[0] && vmc_server_fid == fid_plan[1], "swapped FIDs: the page sent with the VMC's new FID");
    CHECK(mounted(), "mount");
    {
        u16 card = vmc_card; /* mcemu takes what it passes before the other thread's reconnect */
        read_reconnects_swapped();
        memset(page, 0x6D, sizeof(page));
        r = smb_WriteFile(card, 2048, 0, page, sizeof(page));
        CHECK(r == (int)sizeof(page) && memcmp(&vmc_file[2048], page, sizeof(page)) == 0 && image_intact(0, 8192),
              "swapped FIDs before the call: the VMC page is written to the VMC, not the image");
    }
    CHECK(mounted(), "mount");
    on_wait = read_reconnects_swapped;
    r = smb_ReadFile(vmc_card, 512, 0, buf, 512);
    CHECK(r == 512 && memcmp(buf, &vmc_file[512], 512) == 0 && last_fid == vmc_server_fid, "swapped FIDs: the waiting VMC read comes from the VMC");
    CHECK(mounted(), "mount");
    on_wait = page_reconnects_swapped;
    i = connects;
    r = smb_ReadCD(2, 1, buf, 0);
    CHECK(r == 2048 && memcmp(buf, &file[4096], 2048) == 0 && last_fid == cdvdman_settings.FIDs[0] && connects == i + 1,
          "swapped FIDs: the waiting disc read comes from the image, not the VMC");

    /* A VMC page write the server takes but stores nothing of (Count 0: a full disk) is no lost session. */
    CHECK(mounted(), "mount");
    write_count_zero = 1;
    i = connects;
    r = smb_WriteFile(vmc_card, 0, 0, page, sizeof(page));
    CHECK(r == 0 && write_requests == 1 && connects == i, "write Count 0: reported, one request, no reconnect");
    write_count_zero = 0;

    /* A request that cannot be sent closes the session, which part of it may have left out of step,
       even where nothing reconnects (mcemu opening a VMC); the next read reconnects and works. */
    CHECK(mounted(), "mount");
    send_fails = 1;
    r = smb_OpenAndX(vmc_name, (u8 *)&vmc_card, 1);
    CHECK(r <= 0 && live_socket < 0, "failed send: the session is closed");
    i = connects;
    r = smb_ReadCD(4, 1, buf, 0);
    CHECK(r == 2048 && memcmp(buf, &file[8192], 2048) == 0 && connects == i + 1, "failed send: the next read reconnects and works");

    /* The server closes the session during a VMC page write: the write reconnects, the image and the
       VMC are opened again, and the page goes out with the VMC's new FID. */
    CHECK(mounted(), "mount");
    {
        u16 old_image = cdvdman_settings.FIDs[0], old_vmc = vmc_server_fid;
        peer_close_next = 1;
        memset(page, 0x77, sizeof(page));
        r = smb_WriteFile(vmc_card, 1024, 0, page, sizeof(page));
        CHECK(r == (int)sizeof(page) && memcmp(&vmc_file[1024], page, sizeof(page)) == 0, "session closed: the page is written");
        CHECK(cdvdman_settings.FIDs[0] != old_image && vmc_server_fid != old_vmc && last_fid == vmc_server_fid, "session closed: new FIDs, the page sent with the VMC's");
        r = smb_ReadCD(0, 1, buf, 0);
        CHECK(r == 2048 && memcmp(buf, &file[0], 2048) == 0, "session closed: the image reads on the new session");
    }

    /* The server stays away (it takes the connection and never answers): one reconnect, which waits out
       its reply deadline, then requests fail at once without connecting for 20 s. Then a reconnect is
       tried again, and works once the server answers. This case is last: the hold-off outlives it. */
    CHECK(mounted(), "mount");
    peer_close_next = 1;
    silent_negotiate = 1;
    i = connects;
    t0 = now_us;
    r = smb_ReadCD(0, 1, buf, 0);
    CHECK(r < 0 && connects == i + 1, "server away: the read fails after one reconnect");
    CHECK(now_us - t0 >= 10000000ULL && now_us - t0 < 11000000ULL, "server away: the reconnect waits one reply deadline");
    t0 = now_us;
    r = smb_ReadCD(0, 1, buf, 0);
    CHECK(r < 0 && connects == i + 1 && now_us == t0, "server away: the next read fails at once, without connecting");
    r = smb_WriteFile(vmc_card, 0, 0, page, sizeof(page));
    CHECK(r < 0 && connects == i + 1 && now_us == t0, "server away: a VMC page fails at once, without connecting");
    now_us += 19000000ULL;
    r = smb_ReadCD(0, 1, buf, 0);
    CHECK(r < 0 && connects == i + 1, "server away: 19 s later, still no reconnect");
    silent_negotiate = 0;
    now_us += 1500000ULL;
    r = smb_ReadCD(0, 1, buf, 0);
    CHECK(r == 2048 && memcmp(buf, &file[0], 2048) == 0 && connects == i + 2, "server back: 20 s on, the read reconnects and works");
    CHECK(!sema_held, "the I/O semaphore is released");

    if (failures)
        return 1;
    puts("SMB1 reply resync: PASS");
    return 0;
}
'''


def main():
    if CC is None:
        sys.exit('no C compiler')
    with tempfile.TemporaryDirectory(prefix='riptopl-smb1-resync-') as tmp:
        tmp = Path(tmp)
        inc = tmp / 'inc'
        inc.mkdir()
        for name, text in HEADERS.items():
            (inc / name).write_text(text, encoding='utf-8')
        harness = tmp / 'harness.c'
        harness.write_text(HARNESS, encoding='utf-8')
        exe = tmp / 'test'
        cmd = [CC, '-std=gnu99', '-O1', '-g', '-Wall', '-Wno-unused-function', '-Wno-unused-variable',
               '-Wno-pointer-sign', '-Wno-address-of-packed-member',
               '-fsanitize=address,undefined', '-fno-omit-frame-pointer',
               '-I', str(inc), '-I', str(ROOT / 'modules/iopcore/cdvdman'), '-I', str(ROOT / 'modules/iopcore/common'),
               str(harness), str(SMB_C), '-o', str(exe)]
        build = subprocess.run(cmd, capture_output=True, text=True)
        if build.returncode:
            sys.exit('SMB1 reply resync: host build failed\n' + build.stderr)
        result = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
    sys.stdout.write(result.stdout)
    if result.returncode:
        sys.stdout.write(result.stderr)
        sys.exit('SMB1 reply resync: FAIL')


if __name__ == '__main__':
    main()
