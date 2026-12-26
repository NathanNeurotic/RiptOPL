/*
   Copyright 2006-2008, Romz
   Copyright 2010, Polo
   Licenced under Academic Free License version 3.0
   Review OpenUsbLd README & LICENSE files for further details.
   */

#include "mcemu.h"

int DeviceWritePage(int mc_num, void *buf, u32 page_num)
{
    DPRINTF("writing page 0x%lx\n", page_num);

    return bdm_writeSector(mc_num, page_num, 1, buf) ? 1 : 0;
}

int DeviceWritePages(int mc_num, void *buf, u32 page_num, u32 count)
{
    DPRINTF("writing %lu pages from 0x%lx\n", count, page_num);

    return bdm_writeSector(mc_num, page_num, count, buf) ? 1 : 0;
}

int DeviceReadPage(int mc_num, void *buf, u32 page_num)
{
    DPRINTF("reading page 0x%lx\n", page_num);

    return bdm_readSector(mc_num, page_num, 1, buf) ? 1 : 0;
}

void DeviceShutdown(void)
{
}
