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
extern unsigned int ra_snap_iop;   /* snapshot buffer in IOP RAM, 0 if none */
extern unsigned int ra_snap_slots; /* snapshots it holds, see ra_snap.h */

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

/* A word at any address, aligned or not. */
struct ra_word
{
    u32 v;
} __attribute__((packed, may_alias));
#define RA_WORD(p) (((volatile struct ra_word *)(p))->v)

/* Direct values plus eight bytes per chain: what a snapshot carries. */
static int ra_snap_bytes = 0;

/* The 16 KB scratchpad. RetroAchievements numbers it right above the RAM; the console has it at
   0x70000000, on the kernel's own wired TLB entry. Direct entries only (xeRAbora 2.1.0, upstream
   e37aae73): a chain may start there, one that ends there reports address 0. */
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

        for (k = 0; k < (int)parent; k++)
            off += (int)RA_WATCH_SIZE(ra_watch[k]);

        RA_NODE_BASE(i) = ((u32)off << 4) | RA_WATCH_SIZE(ra_watch[parent]);
    }
}

/* bits(parent) * scale + offset: the address a node reads, or one term of an operation. The parent is a
   value staged this frame or an earlier node's. One that led nowhere counts as 0, as in rcheevos. */
static u32 ra_term(const u8 *vals, int i)
{
    const u32 w = RA_NODE_W(i), width = RA_NODE_WIDTH(w), size = RA_NODE_BASE(i) & 0xF;
    const u8 *at = &vals[RA_NODE_BASE(i) >> 4];
    u32 base = 0;

    if (RA_NODE_FROM_NODE(w)) {
        if (RA_NODE_PARENT(w) < (u32)i)
            base = RA_NODE_VAL(RA_NODE_PARENT(w));
    } else if (size == 4) {
        base = RA_WORD(at);
    } else if (size != 0) { /* 0: no such entry */
        base = at[0];
        if (size == 2)
            base |= (u32)at[1] << 8;
    }

    base >>= RA_NODE_SHIFT(w);
    if (width != 0 && width < 32)
        base &= (1u << width) - 1;

    return base * RA_NODE_MUL(i) + RA_NODE_OFF(i);
}

/* An operation node's value, without a sign, as rcheevos has it. */
static u32 ra_operate(const u8 *vals, int i)
{
    const u32 a = ra_term(vals, i);
    const u32 b = RA_NODE_IS_CONST(RA_NODE_W(i + 1)) ? RA_NODE_OFF(i + 1) : ra_term(vals, i + 1);

    switch (RA_NODE_OP(RA_NODE_W(i))) {
        case RA_OP_ADD:
            return a + b;
        case RA_OP_MUL:
            return a * b;
        case RA_OP_DIV:
            return b != 0 ? a / b : 0;
        case RA_OP_MOD:
            return b != 0 ? a % b : 0;
        case RA_OP_AND:
            return a & b;
        default:
            return a ^ b;
    }
}

/* One snapshot per frame; raudp decides how much of a long one goes out.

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
    s->slots = ra_snap_slots;

    for (i = 0; i < (int)sizeof(s->game_id); i++)
        s->game_id[i] = config->GameID[i];

    t0 = ra_ticks();

    /* Values are read in list order and packed back to back, little
       endian. Reads go through UNCACHED_SEG, which returns RAM: a value
       the game wrote moments ago may still sit dirty in the EE data
       cache, so a reading can lag by the time it takes that line to be
       written back, usually well under a frame in a running game.
       Cached reads would see it at once but would pull up to a thousand
       cache lines per frame through the game's 8 KB data cache.
       RA exact memory read writes the cache back first, as xeRAbora
       2.5.0's loader does; with patches RA_OnVblank already has. */
    if (config->raFlush && !ra_patch_count)
        iFlushCache(WRITEBACK_DCACHE);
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
            RA_WORD(&vals[off]) = *(const volatile u32 *)at;
            off += 4;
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
       and reads there, a word at once or byte by byte, so an odd address
       cannot raise an address error inside an interrupt handler. An
       operation's two nodes read nothing: the first one's value is the
       result, the second's pair stays empty.

       The pair carries the address as well as the value, so the client
       answers rcheevos by lookup instead of walking the chain a second
       time: a pointer that moved between the two sides costs one read,
       not a wrong value. Address 0 means the chain led outside memory.

       The list was checked when it was loaded, but it arrives over the
       network and this runs inside the game, so every index and size is
       checked again here. */
    off = ra_watch_bytes;
    for (i = 0; i < ra_node_count && off + RA_NODE_PAIR_BYTES <= ra_snap_bytes && RA_PROBE != 6; i++) {
        const u32 w = RA_NODE_W(i), size = RA_NODE_SIZE(w);
        u32 addr = 0, v = 0, j;

        if (RA_NODE_IS_OP(w)) {
            v = ra_operate(vals, i);
        } else if (!RA_NODE_IS_TERM2(w)) {
            addr = ra_term(vals, i) & 0x1FFFFFFF;
            if ((size != 1 && size != 2 && size != 4) || addr < RA_RAM_LOW || addr + size > RA_RAM_HIGH)
                addr = 0;
            else if (size == 4 && (addr & 3) == 0)
                v = *(volatile u32 *)UNCACHED_SEG(addr);
            else
                for (j = 0; j < size; j++)
                    v |= (u32)(*(volatile u8 *)UNCACHED_SEG(addr + j)) << (8 * j);
        }

        RA_NODE_VAL(i) = v;
        RA_WORD(&vals[off]) = addr;
        RA_WORD(&vals[off + 4]) = v;
        off += RA_NODE_PAIR_BYTES;
    }

    s->read_cycles = ra_ticks() - t0;
    s->frame_cycles = ra_frame_ticks;
    s->seq_end = ra_snap_seq;
    /* A long list that costs the game more than an eighth of a frame is read every second one. */
    if (RA_SNAP_SEND_EVERY(ra_snap_bytes) > 1 && s->read_cycles > ra_frame_ticks / 8)
        ra_snap_every = 2;

    /* Trailer after the values: the DMA copies front to back, so this is
       the last word to land on the IOP. raudp compares it with the
       header's seq to detect a snapshot overwritten mid-copy. */
    *(volatile u32 *)UNCACHED_SEG(&ra_snap_buf[RA_SNAP_TRAILER_OFF(ra_snap_bytes)]) = ra_snap_seq;

    dmat.src = (void *)ra_snap_buf;
    dmat.dest = (void *)(ra_snap_iop + ra_snap_seq % ra_snap_slots * RA_SNAP_TOTAL_FOR(ra_snap_bytes));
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

void RA_OnVblank(void)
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

    if (ra_frames <= RA_START_DELAY)
        return;

    /* The probe ladder stops here: levels 1-3 have no raudp to send to
       anyway, level 4 has one and must stay quiet. */
    if ((RA_PROBE == 0 || RA_PROBE >= 5) && ra_frames % ra_snap_every == 0)
        ra_snap_send();
}

#endif /* RETROACHIEVEMENTS */
