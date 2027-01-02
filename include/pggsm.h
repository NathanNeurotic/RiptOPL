/*
#
# Graphics Synthesizer Mode Selector (a.k.a. GSM) - Force (set and keep) a GS Mode, then load & exec a PS2 ELF
#-------------------------------------------------------------------------------------------------------------
# Copyright 2009, 2010, 2011 doctorxyz & dlanor
# Copyright 2011, 2012 doctorxyz, SP193 & reprep
# Copyright 2013 Bat Rastard
# Copyright 2014, 2015, 2016 doctorxyz
# Licenced under Academic Free License version 2.0
# Review LICENSE file for further details.
#
*/

// Header For Per-Game GSM -Bat-

#ifndef __PGGSM_H
#define __PGGSM_H

#define GSM_VERSION "0.40"
constexpr int GSM_ARGS = 1;
#ifdef GSM_1080P
constexpr int GSM_VMODE_COUNT = 31;
constexpr int GSM_VMODE_1080P_IDX = 29;
constexpr int GSM_VMODE_1080P_43_IDX = 30;
#else
constexpr int GSM_VMODE_COUNT = 29;
#endif
#include "../ee_core/include/coreconfig.h"

constexpr u64 makeSYNCV(u64 VS, u64 VDP, u64 VBPE, u64 VBP, u64 VFPE, u64 VFP)
{
    return (u64)(((u64)(VS) << 53) | ((u64)(VDP) << 42) | ((u64)(VBPE) << 32) |
                 ((u64)(VBP) << 20) | ((u64)(VFPE) << 10) | ((u64)(VFP) << 0));
}
constexpr u64 makeDISPLAY(u64 DH, u64 DW, u64 MAGV, u64 MAGH, u64 DY, u64 DX)
{
    return (u64)(((u64)(DH) << 44) | ((u64)(DW) << 32) | ((u64)(MAGV) << 27) |
                 ((u64)(MAGH) << 23) | ((u64)(DY) << 12) | ((u64)(DX) << 0));
}

typedef struct predef_vmode_struct
{
    u8 interlace;
    u8 mode;
    u8 ffmd;
    u64 display;
    u64 syncv;
} predef_vmode_struct;

void InitGSMConfig(config_set_t *configSet);
int GetGSMEnabled(void);
void PrepareGSM(struct GsmConfig_t *config);

#endif
