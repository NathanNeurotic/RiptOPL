/*
  RetroAchievements support inside the running game: a snapshot of the
  watched memory addresses is taken at a bounded frame cadence and pushed to the IOP
  over SIF DMA, where the raudp module sends it to the PC client.

  ee_core owns no thread once the game is running. Its only periodic code
  is the VBLANK_END interrupt handler in padhook.c (in-game reset), so
  RA_OnVblank() is called from there. Apart from RA_SetupWatchList(),
  which runs during init, everything here runs in interrupt context: no
  blocking, no waiting on DMA.

  Licenced under Academic Free License version 3.0, like the rest of ee_core.
*/

#ifdef RETROACHIEVEMENTS
#include "ee_core.h"
#include "coreconfig.h"
#include "ra.h"
#include "ra_overlay.h"
#include <sifdma.h>
#include <stdint.h>
#include "../../modules/network/common/ra_snap.h"
#include "../../modules/network/common/ra_watch.h"
#include "../../modules/network/common/ra_patch.h"

/* Interrupt-safe SIF DMA entry points. libkernel.a exports them, but
   sifdma.h does not declare them. */
extern int isceSifSetDma(SifDmaTransfer_t *dmat, int count);
extern int isceSifDmaStat(int trid);

/* Filled in by iopmgr.c while loading the IOP modules. */
extern unsigned int ra_snap_iop; /* snapshot buffer in IOP RAM, 0 if none */
extern unsigned int ra_event_ack_iop; /* reverse-DMA ACK record in IOP RAM, 0 if none */

static struct ra_event_ack ra_event_ack_buf __attribute__((aligned(64)));
static volatile unsigned int ra_event_ack_pending_seq;
static volatile unsigned int ra_event_ack_pending_session;
static unsigned int ra_event_ack_sent_seq;
static unsigned int ra_event_ack_sent_session;
static unsigned int ra_event_ack_sent_frame;
static unsigned int ra_event_ack_session;
static unsigned int ra_event_ack_session_counter;
static int ra_event_ack_dma_id;
#define RA_EVENT_ACK_RETRY_FRAMES 30u
static volatile unsigned int ra_vblank_active;

_Static_assert(sizeof(struct ra_event_ack) == RA_EVENT_ACK_BYTES, "RA event ACK buffer size");

/* Frames to wait after the game starts before touching its memory: the
   game must load its own ELF first. About 10 seconds at 60 frames/s. */
#define RA_START_DELAY 600

/* The snapshot is assembled here and DMA'd from here. SIF DMA requires
   64-byte alignment; all writes go through UNCACHED_SEG so the data
   reaches RAM instead of staying in the EE cache. It points into
   config->raWorkArea (module storage), NULL while nothing is watched. */
static u8 *ra_snap_buf = NULL;
static int ra_snap_dma_id = 0;
static unsigned int ra_snap_seq = 0;
static unsigned int ra_snap_skip = 0;
static unsigned int ra_snap_fail = 0;
static unsigned int ra_frames = 0;
static unsigned int ra_snap_every = 1;
static const struct ra_patch *ra_patches;
static unsigned int ra_patch_count;
static u32 ra_patch_writes;
static int ra_patch_first_done;

/* COP0 Count, for the cost of the reads. The clock is not assumed: the
   PC gets the ticks per frame alongside. */
static u32 ra_last_vblank_ticks = 0;
static u32 ra_frame_ticks = 0;

static inline u32 ra_ticks(void)
{
    u32 t;

    asm volatile("mfc0 %0, $9"
                 : "=r"(t));
    return t;
}

/* Own copy of the watch list. config->raWatchList points into loader
   memory, which the game overwrites, so the list is copied during init
   the same way SetupCheats() copies the cheat list.

   Pointer chains live in the same array, behind the entries, and so do
   the two words each chain needs while a frame is built. The array holds
   the actual entry count plus four words per node, so chains do not compete
   with entries for the old fixed 1024-word allocation.

   The array is not in ee_core's .bss: it sits behind the snapshot buffer
   in config->raWorkArea. ee_core's stack is the part of ram84 left above
   .bss (ee_core/linkfile), so every byte added to .bss comes off the
   stack; with these two buffers in .bss only ~1.9 KB were left, and the
   first IOP reset overran it (the "X-Men Origins stops starting when
   ee_core grows" symptom seen on 12.09.2026 was the same squeeze).

   [0 .. count)                entries, one word each
   [count .. +2N)              nodes: packed word, then offset
   [count+2N .. +3N)           what each chain read this frame
   [count+3N .. +4N)           where each chain reads its base, precomputed
   [count+4N .. +5N)           each node's scale */
static u32 *ra_watch = NULL;
static int ra_watch_count = 0;
static int ra_watch_bytes = 0;
static int ra_node_at = 0; /* first node word in ra_watch */
static int ra_node_count = 0;

#define RA_NODE_W(i)    ra_watch[ra_node_at + (i)*2]
#define RA_NODE_OFF(i)  ra_watch[ra_node_at + (i)*2 + 1]
#define RA_NODE_VAL(i)  ra_watch[ra_node_at + ra_node_count * 2 + (i)]
#define RA_NODE_BASE(i) ra_watch[ra_node_at + ra_node_count * 3 + (i)]
#define RA_NODE_MUL(i)  ra_watch[ra_node_at + ra_node_count * 4 + (i)]

/* Direct values plus eight bytes per chain: what a snapshot carries. */
static int ra_snap_bytes = 0;

/* The 16 KB scratchpad. RetroAchievements numbers it right above the RAM; the console has it at
   0x70000000, on the kernel's own wired TLB entry. Direct entries only (xeRAbora 2.1.0, upstream
   e37aae73): a chain that starts or ends there still reports address 0. */
#define RA_SPR_LOW  0x02000000
#define RA_SPR_HIGH 0x02004000
#define RA_SPR_BASE 0x70000000

/* Readable window for a watch address. UNCACHED_SEG puts it in the 0x20000000 mirror, which the
   kernel's default TLB maps only from 0x20080000 up to the end of the 32 MB of RAM (ps2sdk
   ee/kernel/src/tlbfunc.c). An address outside that -- a watch list can carry 0x00000000 -- takes a
   TLB miss inside the vsync interrupt and hangs the game. Such entries are sent as zero, so the
   snapshot keeps its shape and the client still gets a value for every entry. */
#define RA_RAM_LOW  0x00080000
#define RA_RAM_HIGH 0x02000000

int RA_SnapBytes(void)
{
    return ra_snap_bytes; /* RA_SetupWatchList sets it only for an accepted list */
}

int RA_PatchesActive(void)
{
    return ra_patch_count != 0;
}

void RA_SetupWatchList(void)
{
    USE_LOCAL_EECORE_CONFIG;
    int i;

    ra_watch_count = 0;
    ra_watch_bytes = 0;
    ra_snap_bytes = 0;
    ra_node_count = 0;
    ra_node_at = 0;
    ra_snap_every = 1;
    ra_snap_buf = NULL;
    ra_watch = NULL;
    // The launcher validated the plan and placed it in protected module storage.
    ra_patches = config->raPatches;
    ra_patch_count = config->raPatchCount;
    ra_patch_writes = 0;
    ra_patch_first_done = 0;

    const unsigned int watchCapacity = ra_patch_count ? config->raPatchOffset : config->raWorkBytes;

    if (config->raWatchList == NULL || config->raWatchCount <= 0)
        return;
    if (config->raWorkArea == NULL || ((uintptr_t)config->raWorkArea & 63) != 0)
        return;
    if (config->raWatchCount > RA_WATCH_MAX)
        return;
    if (config->raSnapBytes <= 0 || config->raSnapBytes > RA_SNAP_MAX_BYTES)
        return;
    if (!raWatchEntriesValid(config->raWatchList, config->raWatchCount, config->raSnapBytes) ||
        watchCapacity < (unsigned int)RA_EE_WORK_BYTES(config->raWatchCount, 0))
        return;

    ra_snap_buf = (u8 *)config->raWorkArea;
    ra_watch = (u32 *)(ra_snap_buf + RA_SNAP_TOTAL);

    for (i = 0; i < config->raWatchCount; i++)
        ra_watch[i] = config->raWatchList[i];

    ra_watch_count = config->raWatchCount;
    ra_watch_bytes = config->raSnapBytes;
    ra_snap_bytes = ra_watch_bytes;
    ra_snap_every = RA_SNAP_SEND_EVERY(ra_snap_bytes);

    /* Chains, if they fit behind the entries: five words each. A list
       that leaves no room keeps its direct reads and loses the chains,
       which costs achievements, not telemetry. */
    if (config->raNodeList == NULL || config->raNodeCount <= 0)
        return;
    if (config->raNodeCount > RA_NODE_MAX)
        return;
    if (watchCapacity < (unsigned int)RA_EE_WORK_BYTES(ra_watch_count, config->raNodeCount))
        return;
    if (ra_watch_bytes + config->raNodeCount * RA_NODE_PAIR_BYTES > RA_SNAP_MAX_BYTES)
        return;

    ra_node_at = ra_watch_count;
    ra_node_count = config->raNodeCount;
    ra_snap_bytes = ra_watch_bytes + ra_node_count * RA_NODE_PAIR_BYTES;
    ra_snap_every = RA_SNAP_SEND_EVERY(ra_snap_bytes);

    for (i = 0; i < ra_node_count; i++) {
        const struct ra_node *n = &((const struct ra_node *)config->raNodeList)[i];

        RA_NODE_W(i) = n->w;
        RA_NODE_OFF(i) = n->offset;
        RA_NODE_MUL(i) = n->scale;
    }

    /* Where each chain reads its base: the offset of the parent's value
       in the staged snapshot, and its width. Walking the entries once
       per chain is a few thousand steps at launch and nothing per frame. */
    for (i = 0; i < ra_node_count; i++) {
        u32 parent = RA_NODE_PARENT(RA_NODE_W(i));
        int off = 0, k;

        RA_NODE_BASE(i) = 0;
        RA_NODE_VAL(i) = 0;
        if (RA_NODE_FROM_NODE(RA_NODE_W(i)) || parent >= (u32)ra_watch_count)
            continue;
        if (RA_WATCH_ADDR(ra_watch[parent]) < RA_RAM_LOW ||
            RA_WATCH_ADDR(ra_watch[parent]) + RA_WATCH_SIZE(ra_watch[parent]) > RA_RAM_HIGH)
            continue;

        for (k = 0; k < (int)parent; k++)
            off += (int)RA_WATCH_SIZE(ra_watch[k]);

        RA_NODE_BASE(i) = ((u32)off << 4) | RA_WATCH_SIZE(ra_watch[parent]);
    }
}

/* One snapshot per frame.

   If the previous DMA is still in flight the frame is skipped, not
   waited for. The SIF channel is shared with the game (audio, disc,
   pad), and waiting inside an interrupt handler stalls it. */
static void ra_snap_send(void)
{
    USE_LOCAL_EECORE_CONFIG;
    struct ra_snap *s = (struct ra_snap *)UNCACHED_SEG(ra_snap_buf);
    u8 *vals = (u8 *)UNCACHED_SEG(&ra_snap_buf[RA_SNAP_HDR]);
    SifDmaTransfer_t dmat;
    int i, off = 0;
    u32 t0;

    if (ra_snap_iop == 0 || ra_watch_count == 0)
        return;

    if (ra_snap_dma_id != 0 && isceSifDmaStat(ra_snap_dma_id) >= 0) {
        ra_snap_skip++;
        return;
    }

    ra_snap_seq++;

    s->magic = RA_SNAP_MAGIC;
    s->seq = ra_snap_seq;
    s->frames = ra_frames;
    s->dma_skip = ra_snap_skip;
    s->dma_fail = ra_snap_fail;
    s->count = (unsigned int)ra_watch_count;
    /* The client matches count against its own list and reads bytes to
       tell whether this console resolves chains. */
    s->bytes = (unsigned int)ra_snap_bytes;
    // xeRAbora: zero without patches, otherwise the write count plus one.
    s->pad[0] = ra_patch_count ? ra_patch_writes + 1 : 0;

    for (i = 0; i < (int)sizeof(s->game_id); i++)
        s->game_id[i] = config->GameID[i];

    t0 = ra_ticks();

    /* Values are read in list order and packed back to back, little
       endian. Reads go through UNCACHED_SEG, which returns RAM: a value
       the game wrote moments ago may still sit dirty in the EE data
       cache, so a reading can lag by the time it takes that line to be
       written back, usually well under a frame in a running game.
       Cached reads would see it at once but would pull up to a thousand
       cache lines per frame through the game's 8 KB data cache. */
    /* RA_PROBE 6: the transfer without the reads, to tell the cost of
       the reads from the cost of the DMA. */
    for (i = 0; i < ra_watch_count && off < ra_watch_bytes && RA_PROBE != 6; i++) {
        u32 e = ra_watch[i];
        u32 addr = RA_WATCH_ADDR(e);
        u32 size = RA_WATCH_SIZE(e);

        if ((size != 1 && size != 2 && size != 4) || size > (u32)(ra_watch_bytes - off))
            break;

        /* Where the entry is read: RAM through its uncached mirror, the scratchpad at its own
           address (it is not RAM and has no mirror). Both keep the entry's alignment. */
        const volatile u8 *at = (const volatile u8 *)UNCACHED_SEG(addr);

        if (addr >= RA_SPR_LOW && addr < RA_SPR_HIGH && size <= RA_SPR_HIGH - addr)
            at = (const volatile u8 *)(RA_SPR_BASE - RA_SPR_LOW + addr);
        else if (addr < RA_RAM_LOW || addr >= RA_RAM_HIGH || size > RA_RAM_HIGH - addr)
            at = NULL;

        if (at == NULL) {
            u32 n = (size == 4 || size == 2) ? size : 1; // exactly what the read below would pack

            while (n-- > 0)
                vals[off++] = 0;
        } else if (size == 4 && (addr & 3) == 0) {
            u32 v = *(const volatile u32 *)at;

            vals[off++] = (u8)v;
            vals[off++] = (u8)(v >> 8);
            vals[off++] = (u8)(v >> 16);
            vals[off++] = (u8)(v >> 24);
        } else if (size == 2 && (addr & 1) == 0) {
            u16 v = *(const volatile u16 *)at;

            vals[off++] = (u8)v;
            vals[off++] = (u8)(v >> 8);
        } else {
            u32 j;
            for (j = 0; j < size; j++)
                vals[off++] = at[j];
        }
    }

    /* Pointer chains. Each one takes its base from what was just staged
       -- the same value the client will see -- adds the static offset
       and reads there, byte at a time so an odd address cannot raise an
       address error inside an interrupt handler.

       The pair carries the address as well as the value, so the client
       answers rcheevos by lookup instead of walking the chain a second
       time: a pointer that moved between the two sides costs one read,
       not a wrong value. Address 0 means the chain led outside memory.

       The list was checked when it was loaded, but it arrives over the
       network and this runs inside the game, so every index and size is
       checked again here. */
    off = ra_watch_bytes;
    for (i = 0; i < ra_node_count && off + RA_NODE_PAIR_BYTES <= ra_snap_bytes && RA_PROBE != 6; i++) {
        u32 w = RA_NODE_W(i);
        u32 parent = RA_NODE_PARENT(w);
        u32 size = RA_NODE_SIZE(w);
        u32 base, addr, v = 0;
        int j;

        if (size != 1 && size != 2 && size != 4) {
            size = 0;
            base = 0;
        } else if (RA_NODE_FROM_NODE(w)) {
            // Earlier pairs carry resolution state separately from their value:
            // a successful read of zero is a valid index, address zero is not.
            base = 0;
            if (parent >= (u32)i) {
                size = 0;
            } else {
                const u8 *pair = &vals[ra_watch_bytes + parent * RA_NODE_PAIR_BYTES];
                if ((pair[0] | pair[1] | pair[2] | pair[3]) == 0)
                    size = 0;
                else
                    base = RA_NODE_VAL(parent);
            }
        } else if (RA_NODE_BASE(i) == 0) {
            base = 0; /* the parent was out of range at setup */
            size = 0;
        } else {
            u32 psize = RA_NODE_BASE(i) & 0xF;
            const u8 *at = &vals[RA_NODE_BASE(i) >> 4];

            base = at[0];
            if (psize >= 2)
                base |= (u32)at[1] << 8;
            if (psize == 4)
                base |= ((u32)at[2] << 16) | ((u32)at[3] << 24);
        }

        /* Zero is a valid RAN2 table index, but in legacy RANL chains base == 0 is a null pointer. */
        if ((w & RA_NODE_LEGACY) && base == 0)
            size = 0;
        base >>= RA_NODE_SHIFT(w);
        if (RA_NODE_WIDTH(w) != 0 && RA_NODE_WIDTH(w) < 32)
            base &= (1u << RA_NODE_WIDTH(w)) - 1;
        addr = (base * RA_NODE_MUL(i) + RA_NODE_OFF(i)) & 0x1FFFFFFF;

        if (size == 0 || addr < RA_RAM_LOW || addr + size > RA_RAM_HIGH) {
            addr = 0;
        } else {
            for (j = 0; j < (int)size; j++)
                v |= (u32)(*(volatile u8 *)UNCACHED_SEG(addr + j)) << (8 * j);
        }

        RA_NODE_VAL(i) = v;

        vals[off++] = (u8)addr;
        vals[off++] = (u8)(addr >> 8);
        vals[off++] = (u8)(addr >> 16);
        vals[off++] = (u8)(addr >> 24);
        vals[off++] = (u8)v;
        vals[off++] = (u8)(v >> 8);
        vals[off++] = (u8)(v >> 16);
        vals[off++] = (u8)(v >> 24);
    }

    s->read_cycles = ra_ticks() - t0;
    s->frame_cycles = ra_frame_ticks;
    s->seq_end = ra_snap_seq;

    /* Trailer after the values: the DMA copies front to back, so this is
       the last word to land on the IOP. raudp compares it with the
       header's seq to detect a snapshot overwritten mid-copy. */
    *(volatile u32 *)UNCACHED_SEG(&ra_snap_buf[RA_SNAP_TRAILER_OFF(ra_snap_bytes)]) = ra_snap_seq;

    dmat.src = (void *)ra_snap_buf;
    dmat.dest = (void *)ra_snap_iop;
    dmat.size = RA_SNAP_DMA_SIZE(ra_snap_bytes);
    dmat.attr = 0;

    /* RA_PROBE 5: the reads without the transfer. */
    if (RA_PROBE == 5)
        return;

    ra_snap_dma_id = isceSifSetDma(&dmat, 1);
    if (ra_snap_dma_id == 0)
        ra_snap_fail++;
}


/* xeRAbora 2.4's RAX1 interpreter, adapted from hacan359's OPL agent.
   The complete plan was validated at setup, outside interrupt context. */
static int ra_patch_holds(unsigned int kind, u32 current, u32 value)
{
    switch (kind) {
        case 0:
            return current == value;
        case 1:
            return current != value;
        case 2:
            return current < value;
        case 3:
            return current > value;
        case 4:
            return (current & value) == 0;
        default:
            return (current & value) != 0;
    }
}

static int ra_patch_walk(void)
{
    unsigned int i, skip = 0;
    int changed = 0;
    for (i = 0; i < ra_patch_count; i++) {
        const struct ra_patch patch = ra_patches[i];
        const unsigned int op = RA_PATCH_OP(patch.word);
        const unsigned int width = raPatchWidth(patch);
        const u32 value = patch.value & (0xffffffffu >> (32 - width * 8));
        volatile u8 *memory = (volatile u8 *)UNCACHED_SEG(RA_PATCH_ADDR(patch.word));
        unsigned int j;
        u32 current = 0;

        if ((patch.word & RA_PATCH_EXT) && skip) {
            skip--;
            continue;
        }
        if (op != RA_PATCH_COND && (patch.word & RA_PATCH_ONCE) && ra_patch_first_done)
            continue;
        for (j = 0; j < width; j++)
            current |= (u32)memory[j] << (j * 8);
        if (op == RA_PATCH_COND) {
            if (!ra_patch_holds(RA_PATCH_COND_KIND(patch.value), current, value)) {
                skip = patch.value >> 24;
                if (!skip)
                    skip = 1;
            }
        } else if (current != value) {
            changed = 1;
            for (j = 0; j < width; j++)
                memory[j] = (u8)(value >> (j * 8));
            if (ra_patch_writes < 9998)
                ra_patch_writes++;
        }
    }
    return changed;
}

/* The event consumer calls this only after a complete, validated record.
   The session cookie makes a late DMA from a previous IOP reset harmless. */
unsigned int RA_EventSessionToken(void)
{
    return ra_event_ack_session;
}

int RA_EventSessionValid(unsigned int session)
{
    return session != 0 && session == ra_event_ack_session;
}

void RA_AcknowledgeEvent(unsigned int seq, unsigned int session)
{
    if (seq == 0 || !RA_EventSessionValid(session))
        return;
    ra_event_ack_pending_seq = seq;
    ra_event_ack_pending_session = session;
}

/* Reset the logical ACK state when iopmgr installs a new event mailbox.
   An already-running DMA keeps its source buffer untouched until completion. */
void RA_ResetEventAck(void)
{
    /* The EE owns the session token and passes it to the freshly loaded IOP
       module. A late event DMA from the previous module can never be accepted. */
    if (++ra_event_ack_session_counter == 0)
        ra_event_ack_session_counter = 1;
    ra_event_ack_session = 0x52410000u ^ ra_event_ack_session_counter;
    if (ra_event_ack_session == 0)
        ra_event_ack_session = ra_event_ack_session_counter;

    ra_event_ack_pending_seq = 0;
    ra_event_ack_pending_session = 0;
    ra_event_ack_sent_seq = 0;
    ra_event_ack_sent_session = 0;
    ra_event_ack_sent_frame = 0;
    if (ra_event_ack_dma_id == 0 || isceSifDmaStat(ra_event_ack_dma_id) < 0) {
        volatile u32 *words = (volatile u32 *)UNCACHED_SEG(&ra_event_ack_buf);
        int i;
        ra_event_ack_dma_id = 0;
        for (i = 0; i < RA_EVENT_ACK_BYTES / 4; i++)
            words[i] = 0;
    }
}

/* Called from VBLANK_END. Never waits for SIF: a failed or busy transfer is
   retried on a later frame, while gameplay and the IOP worker keep running. */
static void ra_event_ack_service(void)
{
    SifDmaTransfer_t dmat;
    volatile struct ra_event_ack *ack;
    int dma;

    /* Reap a previous transfer even after reset cleared the pending ACK or
       iopmgr temporarily removed the destination during an IOP reboot. */
    if (ra_event_ack_dma_id > 0) {
        if (isceSifDmaStat(ra_event_ack_dma_id) >= 0)
            return;
        ra_event_ack_dma_id = 0;
    }
    if (ra_event_ack_iop == 0 || ra_event_ack_pending_seq == 0 ||
        ra_event_ack_pending_session == 0)
        return;
    if (ra_event_ack_sent_seq == ra_event_ack_pending_seq &&
        ra_event_ack_sent_session == ra_event_ack_pending_session &&
        (unsigned int)(ra_frames - ra_event_ack_sent_frame) < RA_EVENT_ACK_RETRY_FRAMES)
        return;

    ack = (volatile struct ra_event_ack *)UNCACHED_SEG(&ra_event_ack_buf);
    ack->magic = RA_EVENT_ACK_MAGIC;
    ack->session = ra_event_ack_pending_session;
    ack->seq = ra_event_ack_pending_seq;
    ack->commit = ra_event_ack_pending_seq;

    dmat.src = (void *)ack;
    dmat.dest = (void *)ra_event_ack_iop;
    dmat.size = RA_EVENT_ACK_BYTES;
    dmat.attr = 0;
    dma = isceSifSetDma(&dmat, 1);
    if (dma > 0) {
        ra_event_ack_dma_id = dma;
        ra_event_ack_sent_seq = ra_event_ack_pending_seq;
        ra_event_ack_sent_session = ra_event_ack_pending_session;
        ra_event_ack_sent_frame = ra_frames;
    }
}

static void RA_OnVblankInner(void)
{
    if (ra_patch_count) {
        /* One pass through uncached memory: write the game's dirty lines back
           first, then drop stale instructions only when something changed. */
        iFlushCache(WRITEBACK_DCACHE);
        if (ra_patch_walk())
            iFlushCache(INVALIDATE_ICACHE);
        ra_patch_first_done = 1;
    }
    /* No watch area means the game is not tracked: raudp is never loaded for it
       (RA_SnapBytes() stays 0), so no event can arrive. Keep such games out of the
       per-frame polling and GS overlay path. A tracked game keeps counting while
       ra_snap_iop is 0 during its own IOP resets, so a running notice still
       finishes; ra_snap_send() checks the sender itself. */
    if (ra_snap_buf == NULL)
        return;

    u32 now = ra_ticks();

    ra_frame_ticks = now - ra_last_vblank_ticks;
    ra_last_vblank_ticks = now;
    ra_frames++;

    /* The unlock notice has its own schedule and does not wait for the
       watch list, so it runs before the start delay returns. */
    RA_OverlayOnVblank(ra_frames);
    ra_event_ack_service();

    if (ra_frames <= RA_START_DELAY)
        return;

    /* The probe ladder stops here: levels 1-3 have no raudp to send to
       anyway, level 4 has one and must stay quiet. */
    if ((RA_PROBE == 0 || RA_PROBE >= 5) && ra_frames % ra_snap_every == 0)
        ra_snap_send();
}

/* VBLANK_END is expected to be non-nested, but keep the telemetry and event
   consumer single-entry even if a game or future hook changes that assumption. */
void RA_OnVblank(void)
{
    if (ra_vblank_active)
        return;
    ra_vblank_active = 1;
    RA_OnVblankInner();
    ra_vblank_active = 0;
}

#endif /* RETROACHIEVEMENTS */
