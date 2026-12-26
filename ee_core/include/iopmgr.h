/*
  Copyright 2009-2010, Ifcaro, jimmikaelkael & Polo
  Copyright 2006-2008 Polo
  Licenced under Academic Free License version 3.0
  Review OpenUsbLd README & LICENSE files for further details.

  Some parts of the code are taken from HD Project by Polo
*/

#ifndef IOPMGR_H
#define IOPMGR_H

int New_Reset_Iop(const char *arg, int arglen);
int Reset_Iop(const char *arg, int flag);
void Restart_Iop(void);
#ifdef RETROACHIEVEMENTS
#include "../../modules/network/common/ra_snap.h"
extern unsigned int ra_marks[RA_MARKS];
void RA_Mark(int step); /* stamp one RA_MARK_* step of the game's start */
#define RA_MARK_STEP(step) RA_Mark(step)
#else
#define RA_MARK_STEP(step) ((void)0)
#endif

#endif /* IOPMGR */
