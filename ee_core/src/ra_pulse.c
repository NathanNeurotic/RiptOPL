/*
  RetroAchievements event mailbox and opt-in experimental pulse fallback.
  The default path validates and acknowledges RAU1 without changing GS state;
  RAR1 still follows the existing IGR reset path. The gold pulse is used only
  when the user explicitly enables experimental cards and the card cannot be
  drawn. Licensed under Academic Free License version 3.0, like ee_core.
*/

#ifdef RETROACHIEVEMENTS
#include "ee_core.h"
#include "coreconfig.h"
#include "ra_overlay.h"
#include "ra.h"
#include "padhook.h"
#include "../../modules/network/common/ra_snap.h"

/* GS privileged registers, mapped by the TLB entry in tlb.c. Write-only,
   so nothing here reads one back. */
#define GS_PMODE (*(volatile u64 *)0x12000000)

#define GS_SET_PMODE(en1, en2, mmod, amod, slbg, alp) \
    ((u64)(en1) | ((u64)(en2) << 1) | ((u64)1 << 2) | ((u64)(mmod) << 5) | ((u64)(amod) << 6) | ((u64)(slbg) << 7) | ((u64)(alp) << 8))

/* Circuit 1 blended against BGCOLOR (SLBG 1) with the weight given,
   circuit 2 off. ALP 0xFF is the plain game. */
#define RA_OVL_PMODE(alp) GS_SET_PMODE(1, 0, 1, 0, 1, (alp))

/* 0xBBGGRR, the way the rest of ee_core writes BGCOLOR. */
#define RA_OVL_GOLD  0x20A0FF
#define RA_OVL_BLACK 0x000000

/* The pulse: 12 frames down to the game at half weight, 48 frames back.
   About a second at 60 Hz. */
#define RA_OVL_DOWN  12
#define RA_OVL_UP    48
#define RA_OVL_FLOOR 0x80

/* Where raudp's events land. A 64-byte line of its own, read through
   UNCACHED_SEG so the DMA'd data is seen and not a stale cache line. */
static struct ra_event ra_pulse_event __attribute__((aligned(64)));

static unsigned int ra_ovl_seen = 0;  /* last event seq acted on */
static unsigned int ra_ovl_seen_session = 0;
static unsigned int ra_ovl_start = 0; /* frame the running flash began */
static int ra_ovl_running = 0;

void *RA_PulseEventBuffer(void)
{
    struct ra_event *e = (struct ra_event *)UNCACHED_SEG(&ra_pulse_event);

    e->magic = 0;
    e->seq = 0;
    e->kind = 0;
    e->arg = 0;
    e->commit = 0;
    ra_ovl_seen = 0;
    ra_ovl_seen_session = 0;
    ra_ovl_start = 0;
    ra_ovl_running = 0;

    return &ra_pulse_event;
}

/* The card's fallback (ra_overlay.c): play the pulse from this frame. */
void RA_PulseStart(unsigned int frames)
{
    ra_ovl_start = frames;
    ra_ovl_running = 1;
}

/* The GS paints BGCOLOR in the border too, so the colour follows the blend
   curve: full at the deepest point, black at either end. k is 0..256. */
static unsigned int ra_ovl_scale(unsigned int colour, int k)
{
    unsigned int r = (colour & 0xFF) * k >> 8;
    unsigned int g = ((colour >> 8) & 0xFF) * k >> 8;
    unsigned int b = ((colour >> 16) & 0xFF) * k >> 8;

    return r | (g << 8) | (b << 16);
}

/* Consume one complete event record. The ordinary path passes allowPulse=0:
   unlocks are acknowledged without touching PMODE or BGCOLOR. */
static int ra_event_consume(unsigned int frames, int allowPulse)
{
    const volatile struct ra_event *e = (const volatile struct ra_event *)UNCACHED_SEG(&ra_pulse_event);
    unsigned int generation = e->seq;

    if (e->magic == RA_EVENT_MAGIC && generation != 0 && e->commit == generation) {
        struct ra_event notice = *e;
        /* SIF DMA can replace the event while it is being copied. Act only
           on a complete, session-tagged snapshot; a torn one waits a frame. */
        if (notice.magic == RA_EVENT_MAGIC && notice.seq == generation &&
            notice.commit == generation && RA_EventSessionValid(notice.reserved[0]) &&
            e->seq == generation && e->commit == generation) {
            if (notice.seq == ra_ovl_seen && notice.reserved[0] == ra_ovl_seen_session) {
                /* Retry the same ACK until IOP advances its one-record mailbox. */
                RA_AcknowledgeEvent(notice.seq, notice.reserved[0]);
            } else {
                ra_ovl_seen = notice.seq;
                ra_ovl_seen_session = notice.reserved[0];
                RA_AcknowledgeEvent(notice.seq, notice.reserved[0]);
                if ((notice.kind & RA_EVENT_KIND_MASK) == RA_EVENT_RESET) {
                    ra_ovl_running = 0;
                    IGR_RequestReset();
                    return 1;
                }
                if (allowPulse && (notice.kind & RA_EVENT_KIND_MASK) == RA_EVENT_UNLOCK) {
                    ra_ovl_start = frames;
                    ra_ovl_running = 1;
                }
            }
        }
    }
    return 0;
}

/* The default no-card path calls this: consume and ACK events, never draw. */
void RA_EventOnVblank(unsigned int frames)
{
    (void)ra_event_consume(frames, 0);
}

/* This renderer is reached only from the explicit experimental-card path,
   when the card's target display cannot safely accept an IMAGE transfer. */
void RA_PulseOnVblank(unsigned int frames)
{
    unsigned int phase;
    int alp, k;

    if (ra_event_consume(frames, 1))
        return;
    if (!ra_ovl_running)
        return;

    phase = frames - ra_ovl_start;

    if (phase < RA_OVL_DOWN) {
        alp = 0xFF - (0xFF - RA_OVL_FLOOR) * (int)(phase + 1) / RA_OVL_DOWN;
    } else if (phase < RA_OVL_DOWN + RA_OVL_UP) {
        alp = RA_OVL_FLOOR + (0xFF - RA_OVL_FLOOR) * (int)(phase - RA_OVL_DOWN + 1) / RA_OVL_UP;
    } else {
        /* The opt-in fallback pulse restores the plain game blend. */
        GS_PMODE = RA_OVL_PMODE(0xFF);
        BGCOLND(RA_OVL_BLACK);
        ra_ovl_running = 0;
        return;
    }

    k = (0xFF - alp) * 256 / (0xFF - RA_OVL_FLOOR);
    BGCOLND(ra_ovl_scale(RA_OVL_GOLD, k));
    GS_PMODE = RA_OVL_PMODE(alp);
}

#endif /* RETROACHIEVEMENTS */
