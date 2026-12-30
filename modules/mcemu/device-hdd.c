/*
   Copyright 2006-2008, Romz
   Copyright 2010, Polo
   Licenced under Academic Free License version 3.0
   Review OpenUsbLd README & LICENSE files for further details.
   */

#include "mcemu.h"

/* Return ata sector corresponding to page number in vmc file, or 0 if out of range / unmapped */
static u32 Mcpage_to_Apasector(int mc_num, u32 mc_page)
{
    register int i;
    register u32 lbound, ubound;

    if (mc_page >= vmcSpec[mc_num].cspec.CardSize)
        return 0;

    ubound = 0;

    for (i = 0; i < 10; i++) {
        lbound = ubound;
        ubound += vmcSpec[mc_num].blocks[i].count;

        if ((mc_page >= (lbound << 4)) && (mc_page < (ubound << 4))) {
            u16 subpart = vmcSpec[mc_num].blocks[i].subpart;
            if (subpart >= 5)
                return 0;
            return vmcSpec[mc_num].parts[subpart].start + (vmcSpec[mc_num].blocks[i].number << 4) + (mc_page - (lbound << 4));
        }
    }

    return 0;
}

int DeviceWritePage(int mc_num, void *buf, u32 page_num)
{
    u32 lba;

    lba = Mcpage_to_Apasector(mc_num, page_num);
    if (lba == 0) {
        DPRINTF("write page 0x%lx out of range\n", page_num);
        return 0;
    }
    DPRINTF("writing page 0x%lx at lba 0x%lx\n", page_num, lba);

    return (sceAtaDmaTransfer(0, buf, lba, 1, ATA_DIR_WRITE) == 0 ? 1 : 0);
}

int DeviceReadPage(int mc_num, void *buf, u32 page_num)
{
    u32 lba;

    lba = Mcpage_to_Apasector(mc_num, page_num);
    if (lba == 0) {
        DPRINTF("read page 0x%lx out of range\n", page_num);
        return 0;
    }
    DPRINTF("reading page 0x%lx at lba 0x%lx\n", page_num, lba);

    return (sceAtaDmaTransfer(0, buf, lba, 1, ATA_DIR_READ) == 0 ? 1 : 0);
}

void DeviceShutdown(void)
{
}
