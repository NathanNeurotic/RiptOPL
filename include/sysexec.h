#ifndef __SYSEXEC_H
#define __SYSEXEC_H

// Leave the menu for another program. It gets thread 1 as its main thread, whichever one the menu runs in: some games
// hang without it (ee_core/include/thread1.h). Neither function comes back. argv may be on the caller's stack.
void sysExecPS2(void *entry, int argc, char **argv);
void sysLoadExecPS2(const char *filename, int argc, char **argv);

#endif
