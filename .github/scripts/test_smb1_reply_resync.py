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
    thread reconnected goes out with the new FID. Any other refusal (a bad sector), and a write the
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
static long long delay_us[64]; /* by request number: when its reply comes, or NEVER */
static int requests, seg_size = 1460, keepalive_first, sockets, closes, live_socket = -1;
static int read_requests, write_requests, negotiate_requests;
/* Multi-file backing state and per-connection open handle tracking.
   kinds: 0=image part 0, 1=image part 1, 2=VMC 0, 3=VMC 1 */
#define KIND_PART0 0
#define KIND_PART1 1
#define KIND_VMC0  2
#define KIND_VMC1  3
#define NUM_KINDS  4
static struct { u16 fid; int kind; } open_files[8];
static u16 next_fid = 0x4100, forced_wire_fid[NUM_KINDS], last_fid;
static u16 last_fids[32];
static int n_last_fids, saw_invalid_wire_fid;
static int nopen, check_fids, refuse_reads, write_count_zero, peer_close_next, peer_close_after_writes, peer_closed, send_fails, silent_negotiate, refuse_connect, connects;
static int fail_open_kind = -1;
static u32 read_status;
static u8 file[1 << 20];
static u8 part_data[2][65536];
static u8 vmc_data[2][131072];
static u8 vmc0_snapshot[131072];
static int vmc0_snapped;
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

static int path_to_kind(const char *path)
{
    if (strstr(path, "GAME.01") != NULL)
        return KIND_PART1;
    if (strstr(path, "card1.bin") != NULL)
        return KIND_VMC1;
    if (strstr(path, "card") != NULL)
        return KIND_VMC0;
    return KIND_PART0;
}

static u8 *kind_buffer(int kind, int *size_out)
{
    if (kind == KIND_PART0) {
        if (cdvdman_settings.common.NumParts > 1) {
            *size_out = (int)sizeof(part_data[0]);
            return part_data[0];
        }
        *size_out = (int)sizeof(file);
        return file;
    }
    if (kind == KIND_PART1) {
        *size_out = (int)sizeof(part_data[1]);
        return part_data[1];
    }
    *size_out = (int)sizeof(vmc_data[kind - KIND_VMC0]);
    return vmc_data[kind - KIND_VMC0];
}

static void answer(void)
{
    static u8 reply[1 << 17];
    SMBHeader_t *rh = (SMBHeader_t *)&request[4];
    long long delay = delay_us[requests < 64 ? requests : 63];
    int len = 0, i, found_kind = -1;
    u32 status = 0;
    requests++;
    memset(reply, 0, sizeof(reply));
    if (peer_close_next) { /* the server ends the session: this request gets no reply */
        memcpy(vmc0_snapshot, vmc_data[0], sizeof(vmc_data[0]));
        vmc0_snapped = 1;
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
        if (last_fid == 0xFFFF)
            saw_invalid_wire_fid = 1;
        if (n_last_fids < 32)
            last_fids[n_last_fids++] = last_fid;
        for (i = 0; i < nopen; i++) {
            if (open_files[i].fid == last_fid) {
                found_kind = open_files[i].kind;
                break;
            }
        }
        if (check_fids && found_kind < 0)
            status = 0xC0000008; /* STATUS_INVALID_HANDLE */
        else if (rh->Cmd == SMB_COM_READ_ANDX && refuse_reads > 0) {
            refuse_reads--;
            status = read_status;
        }
    }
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
        OpenAndXRequest_t *oq = (OpenAndXRequest_t *)rh;
        const char *fname = (const char *)&oq->ByteField[1]; /* unicode pad byte precedes ASCII/UTF-8 test name or check */
        int kind;
        (void)fname;
        /* Extract ASCII/null-terminated path anywhere in ByteField (caps has no UNICODE here). */
        kind = path_to_kind((const char *)oq->ByteField);
        if (kind == fail_open_kind) {
            SMBHeader_t *r = (SMBHeader_t *)&reply[4];
            r->Magic = SMB_MAGIC;
            r->Cmd = rh->Cmd;
            r->Eclass = 0x0001;
            r->Ecode = 0x0020; /* sharing/open error */
            len = sizeof(SMBHeader_t) + 3;
        } else {
            OpenAndXResponse_t *r = (OpenAndXResponse_t *)&reply[4];
            u16 assigned = forced_wire_fid[kind] ? forced_wire_fid[kind] : next_fid++;
            r->smbH.Magic = SMB_MAGIC;
            r->smbH.Cmd = rh->Cmd;
            r->smbWordcount = 15;
            r->smbAndxCmd = SMB_COM_NONE;
            r->FID = assigned;
            assert(nopen < 8);
            open_files[nopen].fid = assigned;
            open_files[nopen].kind = kind;
            nopen++;
            len = sizeof(OpenAndXResponse_t);
        }
    } else if (rh->Cmd == SMB_COM_CLOSE) {
        CloseRequest_t *cq = (CloseRequest_t *)rh;
        CloseResponse_t *r = (CloseResponse_t *)&reply[4];
        if (cq->FID == 0xFFFF)
            saw_invalid_wire_fid = 1;
        for (i = 0; i < nopen; i++) {
            if (open_files[i].fid == cq->FID) {
                open_files[i] = open_files[--nopen];
                break;
            }
        }
        r->smbH.Magic = SMB_MAGIC;
        r->smbH.Cmd = rh->Cmd;
        r->smbWordcount = 0;
        len = sizeof(CloseResponse_t);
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
        int bsz = 0;
        const u8 *src = kind_buffer(found_kind >= 0 ? found_kind : KIND_PART0, &bsz);
        assert((int)q->OffsetLow + n <= bsz);
        r->smbH.Magic = SMB_MAGIC;
        r->smbH.Cmd = SMB_COM_READ_ANDX;
        r->smbWordcount = 12;
        r->DataOffset = sizeof(ReadAndXResponse_t);
        r->DataLengthLow = (u16)n;
        r->DataLengthHigh = (u16)(n >> 16);
        memcpy(&reply[4 + sizeof(ReadAndXResponse_t)], &src[q->OffsetLow], n);
        len = sizeof(ReadAndXResponse_t) + n;
    } else if (rh->Cmd == SMB_COM_WRITE_ANDX) {
        WriteAndXRequest_t *q = (WriteAndXRequest_t *)&request[4];
        WriteAndXResponse_t *r = (WriteAndXResponse_t *)&reply[4];
        int n = q->DataLengthLow | (q->DataLengthHigh << 16);
        int bsz = 0;
        u8 *dst = kind_buffer(found_kind >= 0 ? found_kind : KIND_PART0, &bsz);
        assert((int)q->OffsetLow + n <= bsz);
        memcpy(&dst[q->OffsetLow], &request[4 + q->DataOffset], n);
        if (peer_close_after_writes > 0 && --peer_close_after_writes == 0)
            peer_close_next = 1;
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
}
static int fake_socket(int d, int t, int p) { (void)d; (void)t; (void)p; new_connection(); live_socket = 10 + ++sockets; return live_socket; }
static int fake_setsockopt(int s, int l, int o, const void *v, socklen_t n) { (void)s; (void)v; (void)n; return (l == SOL_SOCKET && o == SO_RCVTIMEO) ? -1 : 0; } /* no SO_RCVTIMEO: receives poll */
static int fake_connect(int s, struct sockaddr *a, socklen_t n) { (void)a; (void)n; assert(s == live_socket); connects++; return refuse_connect ? -1 : 0; }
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
/* device-smb.c's: opens 1 or 2 image parts after a reconnect. */
int DeviceSmbOpenImage(int (*open_file)(char *filename, u8 *FID, int Write), char *path, u8 *fids)
{
    int i, r, n = cdvdman_settings.common.NumParts;
    if (n <= 1) {
        strcpy(path, "\\DVD\\GAME.ISO");
        r = open_file(path, fids, 0);
        return r > 0 ? 1 : r;
    }
    for (i = 0; i < n; i++) {
        sprintf(path, "\\GAME.%02x", i);
        r = open_file(path, fids + 2 * i, 0);
        if (r <= 0)
            return r;
    }
    return n;
}
static u32 caps;

static u16 server_wire_fid(int kind)
{
    int i;
    for (i = 0; i < nopen; i++) {
        if (open_files[i].kind == kind)
            return open_files[i].fid;
    }
    return 0xFFFF;
}

static void reset(void)
{
    int i, p;
    smb_Disconnect();
    now_us = 0;
    requests = read_requests = write_requests = negotiate_requests = sockets = closes = connects = 0;
    n_last_fids = saw_invalid_wire_fid = 0;
    keepalive_first = 0;
    check_fids = refuse_reads = write_count_zero = peer_close_next = peer_close_after_writes = peer_closed = send_fails = silent_negotiate = refuse_connect = 0;
    vmc0_snapped = 0;
    fail_open_kind = -1;
    read_status = 0;
    seg_size = 1460;
    for (i = 0; i < NUM_KINDS; i++)
        forced_wire_fid[i] = 0;
    for (i = 0; i < 64; i++)
        delay_us[i] = 0;
    for (i = 0; i < (int)sizeof(file); i++)
        file[i] = (u8)(i * 7 + (i >> 11));
    for (p = 0; p < 2; p++) {
        for (i = 0; i < (int)sizeof(part_data[p]); i++)
            part_data[p][i] = (u8)(0x10 + p * 0x50 + (i * 11) + (i >> 8));
        for (i = 0; i < (int)sizeof(vmc_data[p]); i++)
            vmc_data[p][i] = (u8)(0x80 + p * 0x33 + (i * 3));
    }
}

static int connected(void)
{
    reset();
    if (smb_NegotiateProtocol("192.168.1.100", 445, "", "", &caps, hash) != 1)
        return 0;
    requests = 0;
    closes = 0;
    return 1;
}

/* A game's session as DeviceFSInit and mcemu leave it: logged on, the share connected, the image (one
   part) open, and a VMC open for writing in mcemu's static data. */
static char vmc_name[] = "\\VMC\\card0.bin";
static char vmc_name1[] = "\\VMC\\card1.bin";
static u16 vmc_fid;
static u16 vmc_fids[2];

static int mounted(void)
{
    if (!connected())
        return 0;
    check_fids = 1;
    cdvdman_settings.common.NumParts = 1;
    vmc_fid = 0xFFFF;
    return smb_SessionSetupAndX(caps) > 0 && smb_TreeConnectAndX("\\\\192.168.1.100\\PS2SMB") > 0 &&
           smb_OpenAndX("\\DVD\\GAME.ISO", (u8 *)&cdvdman_settings.FIDs[0], 0) > 0 && smb_OpenAndX(vmc_name, (u8 *)&vmc_fid, 1) > 0;
}

/* Two image parts and two VMCs, all open in the same session. */
static int mounted_multi(void)
{
    if (!connected())
        return 0;
    check_fids = 1;
    cdvdman_settings.common.NumParts = 2;
    vmc_fids[0] = 0xFFFF;
    vmc_fids[1] = 0xFFFF;
    return smb_SessionSetupAndX(caps) > 0 && smb_TreeConnectAndX("\\\\192.168.1.100\\PS2SMB") > 0 &&
           smb_OpenAndX("\\GAME.00", (u8 *)&cdvdman_settings.FIDs[0], 0) > 0 &&
           smb_OpenAndX("\\GAME.01", (u8 *)&cdvdman_settings.FIDs[1], 0) > 0 &&
           smb_OpenAndX(vmc_name, (u8 *)&vmc_fids[0], 1) > 0 &&
           smb_OpenAndX(vmc_name1, (u8 *)&vmc_fids[1], 1) > 0;
}

/* Trigger a real reconnect on another thread (used via on_wait while a caller waits on smb_io_sema). */
static void other_thread_reconnect_swap(void)
{
    static u8 tmp[2048];
    u16 w_p0 = server_wire_fid(KIND_PART0);
    u16 w_p1 = server_wire_fid(KIND_PART1);
    u16 w_v0 = server_wire_fid(KIND_VMC0);
    u16 w_v1 = server_wire_fid(KIND_VMC1);
    /* Recycle and swap every wire FID across files on the next reconnect. */
    forced_wire_fid[KIND_PART0] = w_v0;
    forced_wire_fid[KIND_PART1] = w_v1;
    forced_wire_fid[KIND_VMC0] = w_p1;
    forced_wire_fid[KIND_VMC1] = w_p0;
    peer_close_next = 1;
    (void)smb_ReadCD(0, 1, tmp, 1);
}

static int failures;
#define CHECK(cond, what) do { if (!(cond)) { printf("FAIL: %s (line %d)\n", what, __LINE__); failures++; } } while (0)

int main(void)
{
    static u8 buf[8192], page[512], vmc1_orig[8192], part0_orig[65536];
    unsigned long long t0;
    int r, i;

    /* A read whose reply comes 12 s late: sent again on the same session, and the late reply
       is not taken for the next reply. */
    CHECK(mounted(), "mount for late read");
    for (i = 0; i < 64; i++)
        delay_us[i] = 0;
    delay_us[requests] = 12000000;
    r = smb_ReadFile(cdvdman_settings.FIDs[0], 4096, 0, buf, 2048);
    CHECK(r == 2048, "late read reply: the read succeeds");
    CHECK(memcmp(buf, &file[4096], 2048) == 0, "late read reply: the data is the server's");
    CHECK(read_requests == 2 && closes == 0, "late read reply: one retry, session kept");
    r = smb_ReadFile(cdvdman_settings.FIDs[0], 0, 0, buf, 2048);
    CHECK(r == 2048 && memcmp(buf, &file[0], 2048) == 0, "the next read gets its own reply");
    CHECK(read_requests == 3 && closes == 0, "the next read: one request");

    /* A VMC page write whose reply comes late: written again, the page is on the server, and the
       next page write succeeds at once. */
    CHECK(mounted(), "mount for late write");
    delay_us[requests] = 15000000;
    memset(page, 0x5A, sizeof(page));
    r = smb_WriteFile(vmc_fid, 1024, 0, page, sizeof(page));
    CHECK(r == (int)sizeof(page), "late write reply: the write succeeds");
    CHECK(memcmp(&vmc_data[0][1024], page, sizeof(page)) == 0, "late write reply: the page is stored");
    CHECK(write_requests == 2 && closes == 0, "late write reply: one retry, session kept");
    t0 = now_us;
    memset(page, 0x3C, sizeof(page));
    r = smb_WriteFile(vmc_fid, 1536, 0, page, sizeof(page));
    CHECK(r == (int)sizeof(page) && memcmp(&vmc_data[0][1536], page, sizeof(page)) == 0, "the next write");
    CHECK(now_us - t0 < 1000000, "the next write does not wait");

    /* A late reply after a keep-alive, in 100-byte segments, whose drain times out once part-way. */
    CHECK(mounted(), "mount for pieced reply");
    keepalive_first = 1;
    seg_size = 100;
    delay_us[requests] = 25000000; /* past the first reply deadline and the first drain deadline */
    r = smb_ReadFile(cdvdman_settings.FIDs[0], 0, 0, buf, 4096);
    CHECK(r == 4096 && memcmp(buf, &file[0], 4096) == 0, "pieced late reply: the read succeeds");
    CHECK(closes == 0, "pieced late reply: session kept");
    keepalive_first = 0;
    seg_size = 1460;
    r = smb_ReadFile(cdvdman_settings.FIDs[0], 65536, 0, buf, 2048);
    CHECK(r == 2048 && memcmp(buf, &file[65536], 2048) == 0, "after the pieced reply: in step");

    /* Negotiation: no reply on the first socket, then a reply on a fresh one. */
    reset();
    delay_us[0] = NEVER;
    r = smb_NegotiateProtocol("192.168.1.100", 445, "", "", &caps, hash);
    CHECK(r == 1, "negotiate: succeeds on the second attempt");
    CHECK(sockets == 2 && negotiate_requests == 2, "negotiate: a fresh socket for the retry");
    CHECK(now_us >= 10000000ULL && now_us < 13000000ULL, "negotiate: retried after one deadline");

    /* Negotiation that never gets a reply gives up after four attempts (about 43 s). */
    reset();
    for (i = 0; i < 64; i++)
        delay_us[i] = NEVER;
    r = smb_NegotiateProtocol("192.168.1.100", 445, "", "", &caps, hash);
    CHECK(r < 0, "negotiate: fails when the server never answers");
    CHECK(sockets == 4 && negotiate_requests == 4, "negotiate: four attempts");
    CHECK(now_us >= 40000000ULL && now_us <= 45000000ULL, "negotiate: about 43 s in all");
    CHECK(live_socket < 0, "negotiate: no socket left open");

    /* #607 / PR #613: reconnect while waiting on smb_io_sema, WITH wire FID swap across 2 parts + 2 VMCs. */
    CHECK(mounted_multi(), "mount multi for WaitSema swap");
    {
        u16 cap_part0 = cdvdman_settings.FIDs[0];
        u16 cap_vmc0 = vmc_fids[0];
        memcpy(vmc1_orig, vmc_data[1], sizeof(vmc1_orig));
        on_wait = other_thread_reconnect_swap;
        r = smb_ReadFile(cap_part0, 4096, 0, buf, 2048);
        CHECK(r == 2048 && memcmp(buf, &part_data[0][4096], 2048) == 0, "reconnect while waiting + FID swap: reads part 0, not VMC");
        CHECK(last_fid == server_wire_fid(KIND_PART0), "reconnect while waiting + FID swap: used part 0's new wire FID");
        /* Also test a VMC write waiting across a real reconnect that swaps wire FIDs. */
        on_wait = other_thread_reconnect_swap;
        memset(page, 0xA5, sizeof(page));
        r = smb_WriteFile(cap_vmc0, 512, 0, page, sizeof(page));
        CHECK(r == (int)sizeof(page) && memcmp(&vmc_data[0][512], page, sizeof(page)) == 0, "VMC write waiting + FID swap: writes VMC 0");
        CHECK(memcmp(vmc_data[1], vmc1_orig, sizeof(vmc1_orig)) == 0, "VMC write waiting + FID swap: VMC 1 untouched");
    }

    /* PR #613 merge blocker 1: caller captures handle/FID BEFORE another thread reconnects and swaps
       wire FIDs, BEFORE entering smb_ReadFile / smb_WriteFile. */
    CHECK(mounted_multi(), "mount multi for pre-entry FID swap");
    {
        u16 cap_part0 = cdvdman_settings.FIDs[0];
        u16 cap_part1 = cdvdman_settings.FIDs[1];
        u16 cap_vmc0 = vmc_fids[0];
        u16 cap_vmc1 = vmc_fids[1];
        u16 old_w_p0 = server_wire_fid(KIND_PART0);
        u16 old_w_p1 = server_wire_fid(KIND_PART1);
        u16 old_w_v0 = server_wire_fid(KIND_VMC0);
        u16 old_w_v1 = server_wire_fid(KIND_VMC1);

        memcpy(part0_orig, part_data[0], sizeof(part0_orig));
        memcpy(vmc1_orig, vmc_data[1], sizeof(vmc1_orig));

        /* Another thread drops/reconnects BEFORE our callers enter smb_ReadFile / smb_WriteFile,
           and the server recycles every old wire FID onto a DIFFERENT file. */
        forced_wire_fid[KIND_PART0] = old_w_v0;
        forced_wire_fid[KIND_PART1] = old_w_v1;
        forced_wire_fid[KIND_VMC0] = old_w_p0;
        forced_wire_fid[KIND_VMC1] = old_w_p1;
        peer_close_next = 1;
        r = smb_ReadCD(2, 1, buf, 0);
        CHECK(r == 2048 && memcmp(buf, &part_data[0][4096], 2048) == 0, "pre-entry reconnect: CD part 0 helper reads part 0");

        /* Now callers with PRE-CAPTURED cap_part0, cap_part1, cap_vmc0, cap_vmc1 enter wrappers. */
        r = smb_ReadFile(cap_part0, 2048, 0, buf, 2048);
        CHECK(r == 2048 && memcmp(buf, &part_data[0][2048], 2048) == 0, "pre-entry capture + swap: part 0 reads part 0");
        r = smb_ReadFile(cap_part1, 2048, 0, buf, 2048);
        CHECK(r == 2048 && memcmp(buf, &part_data[1][2048], 2048) == 0, "pre-entry capture + swap: part 1 reads part 1");

        memset(page, 0x5C, sizeof(page));
        r = smb_WriteFile(cap_vmc0, 1024, 0, page, sizeof(page));
        CHECK(r == (int)sizeof(page) && memcmp(&vmc_data[0][1024], page, sizeof(page)) == 0, "pre-entry capture + swap: VMC 0 writes VMC 0");
        CHECK(memcmp(vmc_data[1], vmc1_orig, sizeof(vmc1_orig)) == 0, "pre-entry capture + swap: VMC 1 not corrupted");
        CHECK(memcmp(part_data[0], part0_orig, sizeof(part0_orig)) == 0, "pre-entry capture + swap: part 0 not corrupted");

        memset(page, 0x6D, sizeof(page));
        r = smb_WriteFile(cap_vmc1, 2048, 0, page, sizeof(page));
        CHECK(r == (int)sizeof(page) && memcmp(&vmc_data[1][2048], page, sizeof(page)) == 0, "pre-entry capture + swap: VMC 1 writes VMC 1");
        CHECK(!sema_held, "pre-entry capture + swap: semaphore released");
    }

    /* PR #613 merge blocker 2: failed VMC reopen during reconnect leaves VMC 0 unavailable (0xFFFF),
       while image parts and VMC 1 reopen cleanly. Invalid handles must NEVER be sent on the wire,
       must release smb_io_sema, must NOT drop the healthy session, and VMC 0 must recover later. */
    CHECK(mounted_multi(), "mount multi for failed VMC reopen");
    {
        u16 cap_vmc0 = vmc_fids[0];
        u16 cap_vmc1 = vmc_fids[1];
        int req_before, closes_before, connects_before;

        for (i = 0; i < NUM_KINDS; i++)
            forced_wire_fid[i] = 0;
        fail_open_kind = KIND_VMC0;
        peer_close_next = 1;
        /* Image read triggers reconnect; VMC 0 reopen fails, image + VMC 1 reopen. */
        r = smb_ReadCD(0, 1, buf, 0);
        CHECK(r == 2048 && memcmp(buf, &part_data[0][0], 2048) == 0, "failed VMC reopen: image read still succeeds");
        CHECK(vmc_fids[0] == 0xFFFF, "failed VMC reopen: mcemu vmc_fid[0] marked 0xFFFF for retry");
        CHECK(vmc_fids[1] != 0xFFFF, "failed VMC reopen: VMC 1 stays usable");

        req_before = requests;
        closes_before = closes;
        connects_before = connects;

        /* Queued VMC 0 read/write via pre-captured handle AND via 0xFFFF must fail locally with no wire traffic. */
        r = smb_ReadFile(cap_vmc0, 0, 0, buf, 512);
        CHECK(r < 0 && !sema_held, "failed VMC reopen: queued VMC 0 read fails and releases semaphore");
        r = smb_WriteFile(cap_vmc0, 0, 0, page, sizeof(page));
        CHECK(r < 0 && !sema_held, "failed VMC reopen: queued VMC 0 write fails and releases semaphore");
        r = smb_ReadFile(0xFFFF, 0, 0, buf, 512);
        CHECK(r < 0 && !sema_held, "invalid 0xFFFF read fails and releases semaphore");
        r = smb_WriteFile(0xFFFF, 0, 0, page, sizeof(page));
        CHECK(r < 0 && !sema_held, "invalid 0xFFFF write fails and releases semaphore");

        CHECK(requests == req_before && !saw_invalid_wire_fid, "failed VMC reopen: zero wire requests and never 0xFFFF on wire");
        CHECK(closes == closes_before && live_socket >= 0, "failed VMC reopen: healthy restored session preserved");

        /* Image parts and VMC 1 continue working on the SAME session without reconnecting. */
        memset(page, 0x91, sizeof(page));
        r = smb_WriteFile(cap_vmc1, 512, 0, page, sizeof(page));
        CHECK(r == (int)sizeof(page) && memcmp(&vmc_data[1][512], page, sizeof(page)) == 0, "failed VMC reopen: VMC 1 writes on restored session");
        r = smb_ReadCD(1, 1, buf, 1);
        CHECK(r == 2048 && memcmp(buf, &part_data[1][2048], 2048) == 0, "failed VMC reopen: part 1 reads on restored session");
        CHECK(connects == connects_before, "failed VMC reopen: no extra reconnect needed");

        /* Subsequent VMC 0 recovery once server allows opening VMC 0 again (as mcemu DeviceOpenCard does). */
        fail_open_kind = -1;
        CHECK(vmc_fids[0] == 0xFFFF && smb_OpenAndX(vmc_name, (u8 *)&vmc_fids[0], 1) > 0, "VMC 0 recovery: DeviceOpenCard reopens VMC 0");
        memset(page, 0xE2, sizeof(page));
        r = smb_WriteFile(vmc_fids[0], 1536, 0, page, sizeof(page));
        CHECK(r == (int)sizeof(page) && memcmp(&vmc_data[0][1536], page, sizeof(page)) == 0, "VMC 0 recovery: write succeeds");
        r = smb_ReadFile(vmc_fids[0], 1536, 0, buf, sizeof(page));
        CHECK(r == (int)sizeof(page) && memcmp(buf, page, sizeof(page)) == 0, "VMC 0 recovery: readback matches");

        /* And a later reconnect after recovery still preserves VMC 0 identity and works. */
        peer_close_next = 1;
        memset(page, 0xF3, sizeof(page));
        r = smb_WriteFile(vmc_fids[0], 2048, 0, page, sizeof(page));
        CHECK(r == (int)sizeof(page) && memcmp(&vmc_data[0][2048], page, sizeof(page)) == 0, "VMC 0 recovery: subsequent reconnect preserves VMC 0");
    }

    /* Multi-chunk VMC write interrupted mid-transfer (chunk 1 of 65535 bytes persists, chunk 2 drops
       session and swaps FIDs): identity is preserved across chunks and retries. */
    CHECK(mounted_multi(), "mount multi for mid-transfer multi-chunk retry");
    {
        static u8 big[70000], big_back[70000], orig_part1[2048], orig_vmc1[1024];
        u16 cap_vmc0 = vmc_fids[0];
        u16 old_vmc0_wire = server_wire_fid(KIND_VMC0);
        memcpy(orig_part1, part_data[1], sizeof(orig_part1));
        memcpy(orig_vmc1, vmc_data[1], sizeof(orig_vmc1));
        for (i = 0; i < (int)sizeof(big); i++)
            big[i] = (u8)(i * 19 + 3);
        forced_wire_fid[KIND_VMC0] = server_wire_fid(KIND_PART1);
        forced_wire_fid[KIND_PART1] = old_vmc0_wire;
        peer_close_after_writes = 1;
        n_last_fids = 0;
        r = smb_WriteFile(cap_vmc0, 0, 0, big, sizeof(big));
        CHECK(r == (int)sizeof(big) && write_requests == 2, "multi-chunk retry + swap: wrote both chunks across disconnect");
        CHECK(vmc0_snapped && memcmp(vmc0_snapshot, big, 65535) == 0 && memcmp(&vmc0_snapshot[65535], &big[65535], sizeof(big) - 65535) != 0,
              "multi-chunk retry + swap: chunk 1 persisted before disconnect, chunk 2 waited for recovery");
        CHECK(n_last_fids == 2 && last_fids[0] == old_vmc0_wire && last_fids[1] == server_wire_fid(KIND_VMC0) && last_fids[1] != old_vmc0_wire,
              "multi-chunk retry + swap: chunk 2 used swapped wire FID of VMC 0");
        CHECK(memcmp(vmc_data[0], big, sizeof(big)) == 0, "multi-chunk retry + swap: VMC 0 intact");
        CHECK(memcmp(part_data[1], orig_part1, sizeof(orig_part1)) == 0 && memcmp(vmc_data[1], orig_vmc1, sizeof(orig_vmc1)) == 0,
              "multi-chunk retry + swap: part 1 and VMC 1 uncorrupted");
        r = smb_ReadFile(cap_vmc0, 0, 0, big_back, sizeof(big_back));
        CHECK(r == (int)sizeof(big_back) && memcmp(big_back, big, sizeof(big)) == 0, "multi-chunk retry + swap: VMC 0 readback matches");
    }

    /* A read the server refuses on a working session (a bad sector) fails, with no reconnect: a new
       session would be refused the same way. The session stays, and the next read works. */
    CHECK(mounted(), "mount for refused read");
    read_status = 0xC0000185; /* STATUS_IO_DEVICE_ERROR */
    refuse_reads = 1;
    i = connects;
    r = smb_ReadFile(cdvdman_settings.FIDs[0], 0, 0, buf, 2048);
    CHECK(r < 0 && connects == i && read_requests == 1 && live_socket >= 0, "refused read: fails, sent once, no reconnect");
    r = smb_ReadFile(cdvdman_settings.FIDs[0], 0, 0, buf, 2048);
    CHECK(r == 2048 && memcmp(buf, &file[0], 2048) == 0 && connects == i, "after the refused read: the next read works");

    /* A refusal that says the share connection is gone (the server closed it under the session): the
       session is ended, opened again, and the read repeated. */
    CHECK(mounted(), "mount for share gone");
    read_status = 0xC00000C9; /* STATUS_NETWORK_NAME_DELETED */
    refuse_reads = 1;
    i = connects;
    r = smb_ReadFile(cdvdman_settings.FIDs[0], 2048, 0, buf, 2048);
    CHECK(r == 2048 && memcmp(buf, &file[2048], 2048) == 0 && connects == i + 1, "share gone: the read works after one reconnect");

    /* The same from a server that sends DOS errors (old NAS firmware, Samba with NT statuses off). */
    CHECK(mounted(), "mount for share gone, DOS error");
    read_status = 0x00400001; /* ERRDOS/64 */
    refuse_reads = 1;
    i = connects;
    r = smb_ReadFile(cdvdman_settings.FIDs[0], 4096, 0, buf, 2048);
    CHECK(r == 2048 && memcmp(buf, &file[4096], 2048) == 0 && connects == i + 1, "share gone (ERRDOS/64): the read works after one reconnect");

    /* A VMC page write the server takes but stores nothing of (Count 0: a full disk) is no lost session. */
    CHECK(mounted(), "mount for Count 0");
    write_count_zero = 1;
    i = connects;
    r = smb_WriteFile(vmc_fid, 0, 0, page, sizeof(page));
    CHECK(r == 0 && write_requests == 1 && connects == i, "write Count 0: reported, one request, no reconnect");
    write_count_zero = 0;

    /* A request that cannot be sent closes the session, which part of it may have left out of step,
       even where nothing reconnects (mcemu opening a VMC); the next read reconnects and works. */
    CHECK(mounted(), "mount for failed send");
    send_fails = 1;
    r = smb_OpenAndX(vmc_name, (u8 *)&vmc_fid, 1);
    CHECK(r <= 0 && live_socket < 0, "failed send: the session is closed");
    i = connects;
    r = smb_ReadFile(cdvdman_settings.FIDs[0], 8192, 0, buf, 2048);
    CHECK(r == 2048 && memcmp(buf, &file[8192], 2048) == 0 && connects == i + 1, "failed send: the next read reconnects and works");

    /* The server closes the session during a VMC page write: the write reconnects, the image and the
       VMC are opened again, and the page goes out with the VMC's new wire FID. */
    CHECK(mounted(), "mount for session closed during VMC write");
    {
        u16 old_wire_vmc = server_wire_fid(KIND_VMC0);
        peer_close_next = 1;
        memset(page, 0x77, sizeof(page));
        r = smb_WriteFile(vmc_fid, 1024, 0, page, sizeof(page));
        CHECK(r == (int)sizeof(page) && memcmp(&vmc_data[0][1024], page, sizeof(page)) == 0, "session closed: the page is written");
        CHECK(last_fid == server_wire_fid(KIND_VMC0) && last_fid != old_wire_vmc, "session closed: page sent with VMC's new wire FID");
        r = smb_ReadFile(cdvdman_settings.FIDs[0], 0, 0, buf, 2048);
        CHECK(r == 2048 && memcmp(buf, &file[0], 2048) == 0, "session closed: the image reads on the new session");
    }

    /* A server that never answers: each request fails in bounded time, and after three silent
       drains the session is closed, so later requests fail at once during holdoff. */
    CHECK(mounted(), "mount for silent server");
    silent_negotiate = 1;
    for (i = requests; i < 64; i++)
        delay_us[i] = NEVER;
    t0 = now_us;
    r = smb_ReadFile(cdvdman_settings.FIDs[0], 0, 0, buf, 2048);
    CHECK(r < 0, "silent server: the read fails");
    CHECK(now_us - t0 == 30000000ULL, "silent server: after its three 10 s deadlines");
    CHECK(closes == 0, "silent server: the session is kept while the reply may still come");
    t0 = now_us;
    r = smb_WriteFile(vmc_fid, 0, 0, page, sizeof(page));
    CHECK(r <= 0 && now_us - t0 >= 20000000ULL && now_us - t0 < 21000000ULL, "silent server: third drain closes then one reconnect try");
    CHECK(closes >= 1 && live_socket < 0, "silent server: the session is closed after three silent drains");
    CHECK(write_requests == 0, "silent server: nothing is sent while out of step");
    t0 = now_us;
    r = smb_WriteFile(vmc_fid, 0, 0, page, sizeof(page));
    CHECK(r <= 0 && now_us - t0 == 0, "after it, a write fails at once");

    /* The server refuses the connection at once (its service is restarting): one reconnect try, which
       costs no time, and requests fail at once for 1 s only. Then it is tried again, and works. */
    CHECK(mounted(), "mount for refused connection");
    peer_close_next = 1;
    refuse_connect = 1;
    i = connects;
    t0 = now_us;
    r = smb_ReadFile(cdvdman_settings.FIDs[0], 0, 0, buf, 2048);
    CHECK(r < 0 && connects == i + 1 && now_us == t0, "refused connection: the read fails at once after one try");
    r = smb_ReadFile(cdvdman_settings.FIDs[0], 0, 0, buf, 2048);
    CHECK(r < 0 && connects == i + 1 && now_us == t0, "refused connection: the next read fails at once, without connecting");
    now_us += 900000ULL;
    r = smb_ReadFile(cdvdman_settings.FIDs[0], 0, 0, buf, 2048);
    CHECK(r < 0 && connects == i + 1, "refused connection: 0.9 s later, still no reconnect");
    refuse_connect = 0;
    now_us += 200000ULL;
    r = smb_ReadFile(cdvdman_settings.FIDs[0], 0, 0, buf, 2048);
    CHECK(r == 2048 && memcmp(buf, &file[0], 2048) == 0 && connects == i + 2, "server back: 1.1 s on, the read reconnects and works");

    /* The server stays away (it takes the connection and never answers): one reconnect, which waits out
       its reply deadline, then requests fail at once without connecting for 20 s. Then a reconnect is
       tried again, and works once the server answers. This case is last: the hold-off outlives it. */
    CHECK(mounted(), "mount for server away");
    peer_close_next = 1;
    silent_negotiate = 1;
    i = connects;
    t0 = now_us;
    r = smb_ReadFile(cdvdman_settings.FIDs[0], 0, 0, buf, 2048);
    CHECK(r < 0 && connects == i + 1, "server away: the read fails after one reconnect");
    CHECK(now_us - t0 >= 10000000ULL && now_us - t0 < 11000000ULL, "server away: the reconnect waits one reply deadline");
    t0 = now_us;
    r = smb_ReadFile(cdvdman_settings.FIDs[0], 0, 0, buf, 2048);
    CHECK(r < 0 && connects == i + 1 && now_us == t0, "server away: the next read fails at once, without connecting");
    r = smb_WriteFile(vmc_fid, 0, 0, page, sizeof(page));
    CHECK(r < 0 && connects == i + 1 && now_us == t0, "server away: a VMC page fails at once, without connecting");
    now_us += 19000000ULL;
    r = smb_ReadFile(cdvdman_settings.FIDs[0], 0, 0, buf, 2048);
    CHECK(r < 0 && connects == i + 1, "server away: 19 s later, still no reconnect");
    silent_negotiate = 0;
    now_us += 1500000ULL;
    r = smb_ReadFile(cdvdman_settings.FIDs[0], 0, 0, buf, 2048);
    CHECK(r == 2048 && memcmp(buf, &file[0], 2048) == 0 && connects == i + 2, "server back: 20 s on, the read reconnects and works");
    CHECK(!sema_held, "the I/O semaphore is released");
    CHECK(!saw_invalid_wire_fid, "0xFFFF never hit the wire");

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
