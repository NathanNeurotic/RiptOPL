#ifndef __SYSEXEC_H
#define __SYSEXEC_H

#include "ee_core/include/thread1.h"

struct NextProgram
{
    const char *filename; // the kernel loads it, or NULL
    void *entry;          // it is in memory already
    int argc;
    char **argv;
};

inline void sysStartNext(void *arg)
{
    const NextProgram *next = static_cast<const NextProgram *>(arg);

    if (next->filename != NULL)
        LoadExecPS2(next->filename, next->argc, next->argv);
    else
        ExecPS2(next->entry, NULL, next->argc, next->argv);
}

inline void sysLeaveFor(NextProgram next)
{
    static u8 stack[4096] __attribute__((aligned(16)));

    leaveInThread1(&sysStartNext, &next, stack, sizeof(stack));
    sysStartNext(&next);
}

// Leave the menu for another program. It gets thread 1 as its main thread, whichever one the menu runs in: some games
// hang without it (ee_core/include/thread1.h). Neither function comes back. argv may be on the caller's stack.
inline void sysExecPS2(void *entry, int argc, char **argv)
{
    sysLeaveFor({NULL, entry, argc, argv});
}

inline void sysLoadExecPS2(const char *filename, int argc, char **argv)
{
    sysLeaveFor({filename, NULL, argc, argv});
}

#endif
