/*
   Copyright 2006-2008, Romz
   Copyright 2010, Polo
   Licenced under Academic Free License version 3.0
   Review OpenUsbLd README & LICENSE files for further details.
   */

#include "mcemu.h"

/* Moves count pages from page_num, one page per 512-byte sector (the launcher checks that). The card's file
   can be in several pieces, in any order on the drive, so the run is split where a piece ends: one device
   transfer for each stretch of sectors. Whatever the card's own map does not cover belongs to another file
   and is refused. */
static int transferPages(int mc_num, u8 *buf, u32 page_num, u32 count, int write)
{
    const McImageSpec *card;
    u32 i;

    if (mc_num < 0 || mc_num >= MCEMU_PORTS)
        return 0;

    card = &vmcSpec[mc_num];
    if (card->active != 1 || card->map.count > VMC_MAX_FRAGS ||
        page_num >= card->cspec.CardSize || count > card->cspec.CardSize - page_num)
        return 0;

    for (i = 0; i < card->map.count; i++) {
        const bd_fragment_t *frag = &card->map.frags[i];
        u64 lba;
        u32 n;

        if (page_num >= frag->count) {
            page_num -= frag->count;
            continue;
        }

        lba = frag->sector + page_num;
        n = frag->count - page_num;
        if (n > count)
            n = count;
        DPRINTF("%s %lu pages at lba 0x%08x%08x\n", write ? "writing" : "reading", n, ((u32 *)&lba)[1], ((u32 *)&lba)[0]);
        if (!(write ? bdm_writeSector(lba, n, buf) : bdm_readSector(lba, n, buf)))
            return 0;

        count -= n;
        if (count == 0)
            return 1;
        buf += n * 512;
        page_num = 0;
    }

    return 0;
}

int DeviceWritePage(int mc_num, void *buf, u32 page_num)
{
    return transferPages(mc_num, buf, page_num, 1, 1);
}

int DeviceWritePages(int mc_num, void *buf, u32 page_num, u32 count)
{
    return transferPages(mc_num, buf, page_num, count, 1);
}

int DeviceReadPage(int mc_num, void *buf, u32 page_num)
{
    return transferPages(mc_num, buf, page_num, 1, 0);
}

void DeviceShutdown(void)
{
}
