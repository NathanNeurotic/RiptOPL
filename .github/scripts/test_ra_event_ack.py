"""Host-test the EE's non-blocking reverse SIF ACK and VBlank reentrancy guard."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "ee_core/src/ra.c").read_text(encoding="utf-8")


def function(signature):
    start = source.index(signature)
    depth = 0
    for index in range(source.index("{", start), len(source)):
        depth += {"{": 1, "}": -1}.get(source[index], 0)
        if depth == 0:
            return source[start:index + 1]
    raise AssertionError(signature)


program = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "modules/network/common/ra_snap.h"

typedef uint32_t u32; typedef struct { void *src, *dest; int size, attr; } SifDmaTransfer_t;
#define UNCACHED_SEG(p) (p)

static unsigned int ra_event_ack_iop = 0x00123400;
static struct ra_event_ack ra_event_ack_buf __attribute__((aligned(64)));
static volatile unsigned int ra_event_ack_pending_seq;
static volatile unsigned int ra_event_ack_pending_session;
static unsigned int ra_event_ack_sent_seq;
static unsigned int ra_event_ack_sent_session, ra_event_ack_sent_frame;
static unsigned int ra_event_ack_session, ra_event_ack_session_counter;
static unsigned int ra_frames;
#define RA_EVENT_ACK_RETRY_FRAMES 30u
static int ra_event_ack_dma_id;
static volatile unsigned int ra_vblank_active;

static struct ra_event_ack iop_ack;
static int dma_busy, dma_calls, dma_fail_next;
static int inner_calls, nest_once;

static int isceSifDmaStat(int id) { (void)id; return dma_busy ? 0 : -1; }
static int isceSifSetDma(SifDmaTransfer_t *dmat, int count) {
    assert(count == 1 && dmat->size == RA_EVENT_ACK_BYTES);
    if (dma_fail_next) { dma_fail_next=0; return 0; }
    memcpy(&iop_ack, dmat->src, dmat->size);
    dma_calls++;
    dma_busy=1;
    return dma_calls;
}
static void RA_OnVblankInner(void);
static void RA_OnVblank(void);

''' + function("unsigned int RA_EventSessionToken(void)") + "\n" + \
      function("int RA_EventSessionValid(unsigned int session)") + "\n" + \
      function("void RA_AcknowledgeEvent(") + "\n" + \
      function("void RA_ResetEventAck(void)") + "\n" + \
      function("static void ra_event_ack_service(void)") + "\n" + \
      function("void RA_OnVblank(void)") + r'''

static void RA_OnVblankInner(void) {
    inner_calls++;
    if (nest_once) {
        nest_once=0;
        RA_OnVblank();
    }
}

static void reset(void) {
    memset(&ra_event_ack_buf,0,sizeof(ra_event_ack_buf));
    memset(&iop_ack,0,sizeof(iop_ack));
    ra_event_ack_pending_seq=ra_event_ack_pending_session=0;
    ra_event_ack_sent_seq=ra_event_ack_sent_session=ra_event_ack_sent_frame=0;ra_frames=0;
    ra_event_ack_dma_id=0;
    ra_event_ack_iop=0x00123400;
    ra_event_ack_session=0;
    ra_vblank_active=0;
    dma_busy=dma_calls=dma_fail_next=0;
    inner_calls=nest_once=0;
    RA_ResetEventAck();
}

int main(void) {
    assert(((uintptr_t)&ra_event_ack_buf & 63u)==0);

    reset();
    unsigned int session=RA_EventSessionToken();
    assert(session!=0 && RA_EventSessionValid(session));
    RA_AcknowledgeEvent(7,session);
    ra_event_ack_service();
    assert(dma_calls==1 && dma_busy && ra_event_ack_dma_id==1);
    assert(iop_ack.magic==RA_EVENT_ACK_MAGIC && iop_ack.session==session);
    assert(iop_ack.seq==7 && iop_ack.commit==7);
    ra_event_ack_service();
    assert(dma_calls==1); /* never overwrite an in-flight source buffer */

    RA_AcknowledgeEvent(8,session);
    ra_event_ack_service();
    assert(dma_calls==1); /* newer ACK waits for the prior DMA */
    dma_busy=0;
    ra_event_ack_service();
    assert(dma_calls==2 && iop_ack.seq==8 && iop_ack.commit==8);

    dma_busy=0;
    ra_frames=RA_EVENT_ACK_RETRY_FRAMES;
    ra_event_ack_service();
    assert(dma_calls==3 && iop_ack.seq==8 && iop_ack.commit==8); /* retry same pair */

    dma_busy=0;
    RA_AcknowledgeEvent(9,session);
    dma_fail_next=1;
    ra_event_ack_service();
    assert(dma_calls==3 && ra_event_ack_sent_seq==8);
    ra_event_ack_service();
    assert(dma_calls==4 && iop_ack.seq==9 && iop_ack.commit==9);
    puts("PASS: ACK DMA is aligned, asynchronous, ordered, and retried after submission failure");

    /* A late completion from an old IOP session cannot release a new event:
       the session is carried in the ACK record and compared by raudp. */
    dma_busy=1;
    struct ra_event_ack before=ra_event_ack_buf;
    unsigned int old_session=RA_EventSessionToken();
    RA_ResetEventAck();
    unsigned int new_session=RA_EventSessionToken();
    assert(new_session!=old_session && !RA_EventSessionValid(old_session) && RA_EventSessionValid(new_session));
    assert(ra_event_ack_pending_seq==0 && ra_event_ack_pending_session==0);
    assert(ra_event_ack_dma_id==4);
    assert(!memcmp(&before,&ra_event_ack_buf,sizeof(before)));
    dma_busy=0;
    ra_event_ack_service();
    assert(ra_event_ack_dma_id==0 && dma_calls==4);
    RA_AcknowledgeEvent(1,new_session);
    ra_event_ack_service();
    assert(dma_calls==5 && iop_ack.session==new_session && iop_ack.seq==1);
    puts("PASS: reset preserves an active source buffer and a new session restarts sequence numbering");

    reset();
    ra_event_ack_iop=0;
    RA_AcknowledgeEvent(10,RA_EventSessionToken());
    ra_event_ack_service();
    assert(dma_calls==0);
    RA_ResetEventAck();
    assert(ra_event_ack_buf.magic==0 && ra_event_ack_buf.seq==0 && ra_event_ack_buf.commit==0);
    puts("PASS: absent transport fails closed and reset clears an idle ACK record");

    reset();
    nest_once=1;
    RA_OnVblank();
    assert(inner_calls==1 && ra_vblank_active==0);
    RA_OnVblank();
    assert(inner_calls==2 && ra_vblank_active==0);
    puts("PASS: nested VBlank entry is rejected and the guard is released after each tick");
    return 0;
}
'''

with tempfile.TemporaryDirectory(prefix="ra-event-ack-") as temp:
    src = Path(temp) / "event-ack.c"
    exe = Path(temp) / "event-ack"
    src.write_text(program, encoding="utf-8")
    subprocess.run([
        "gcc", "-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-Wno-int-to-pointer-cast",
        "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
        "-I", str(root), str(src), "-o", str(exe)
    ], check=True)
    subprocess.run([str(exe)], check=True, timeout=30)
