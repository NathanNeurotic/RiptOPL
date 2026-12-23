#ifndef MCEMU_BDM_MAP_H
#define MCEMU_BDM_MAP_H

#include <usbhdfsd-common.h>

// Where a BDM memory card file is on its drive, in file order. Shared by the launcher, which fills it
// (bdmCheckNativeVmcLayout in src/sources/bdmlaunch.cpp), and mcemu, which follows it (device-bdm.c).
// The table is resident in the game's IOP memory, 768 bytes for each slot.
#define VMC_MAX_FRAGS 64

typedef struct
{
    u32 count; // pieces in use; 0 = no map
    bd_fragment_t frags[VMC_MAX_FRAGS];
} bdm_vmc_map_t;

#endif
