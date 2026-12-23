#ifndef __SYSEXEC_H
#define __SYSEXEC_H

// Leave the menu for another program. It gets thread 1 as its main thread, whichever one the menu runs in: some games
// hang without it (ee_core/include/thread1.h). Neither function comes back. argv may be on the caller's stack.
void sysExecPS2(void *entry, int argc, char **argv);
void sysLoadExecPS2(const char *filename, int argc, char **argv);

// Street Fighter Alpha Anthology and Vampire: Darkstalkers Collection put (word at 0x80000 | word at 0xC0000) into a
// header of their data, and hang if a loader left anything there (issue #434, found by pcm720). For all other discs
// these two do nothing: 0x80000 may still hold code of the loader that started RiptOPL.
void sysClearLowWords(const char *startup);                              // the first word; before the disc starts
void *sysSkipLowWords(const char *startup, void *at, unsigned int size); // the second: where launch data for `at` goes

#endif
