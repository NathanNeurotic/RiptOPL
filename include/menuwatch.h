#ifndef __OPL_MENUWATCH_H
#define __OPL_MENUWATCH_H

#include "include/diaglog.h"

/*
  Menu freeze report (diagnostic builds only).

  A watchdog thread checks that the menu keeps drawing frames. When no frame has been drawn for
  8 seconds (20 before the menu loop starts), it turns the screen magenta, writes what every EE
  thread is waiting on to mc0:/RIPTOPL-FREEZE.TXT (mc1: if that fails), then turns the screen green,
  or orange when neither card took the file. A screen that stays magenta means the write never
  finished: the IOP or the memory card is not answering.

  menuWatchStep() marks where the GUI thread is inside its frame, so the report can name the step
  it stopped in. Before the menu loop it marks the boot stage instead: a boot that never draws a
  frame first shows that stage's colour for 5 seconds, so a tester can say where it stopped even
  when the card write fails. A black screen that never shows any colour means the watchdog never
  ran (the EE stopped inside reset() or crashed), or the launcher left no picture for the colour to
  show on. Other builds compile all of this away.

  bootTrace() (diaglog.h) covers the part before the watchdog can run: from the first line of main() through
  the IOP reset, every module load and the boot stages up to the video setup, each step is printed
  on screen as it starts, so a boot that stops there leaves its last step on screen. From the video
  setup on, the stage colours take over.

  The same builds catch EE exceptions in the menu (a bad pointer, an unaligned access ...), which
  otherwise freeze the screen without a word: the screen turns dark red, RIPTOPL-CRASH.TXT is written
  to mc0: (mc1: if that fails) with the exception, the registers, the code addresses on the stack and
  the last PCs a VBlank found the EE at, then the screen turns green (written) or orange (not). Look
  the addresses up in the build's map file (opl.map).
*/

#ifdef __OPLDIAG
void menuWatchStart(void);
void menuWatchStep(int step);
void menuWatchHandoff(void);
void menuWatchStop(void);
#else
static inline void menuWatchStart(void)
{
}
static inline void menuWatchHandoff(void)
{
}
static inline void menuWatchStop(void)
{
}
static inline void menuWatchStep(int step)
{
    (void)step;
}
#endif

#endif
