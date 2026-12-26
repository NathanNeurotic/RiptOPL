#ifndef __SYSEXEC_H
#define __SYSEXEC_H

#include <string.h>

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

// Street Fighter Alpha Anthology and Vampire: Darkstalkers Collection put (word at 0x80000 | word at 0xC0000) into a
// header of their data, and hang if a loader left anything there (issue #434, found by pcm720). For all other discs
// the two functions below do nothing: 0x80000 may still hold code of the loader that started RiptOPL.
constexpr unsigned int LOW_WORDS_BYTES = 0x100; // OSDMenu, which found the cause, keeps the same room free at 0x80000

inline bool sysReadsLowWords(const char *startup)
{
    static const char *const discs[] = {
        "SLUS_213.17", // Street Fighter Alpha Anthology (US)
        "SLES_540.85", // Street Fighter Alpha Anthology (Europe)
        "SLPM_664.09", // Street Fighter Zero: Fighters' Generation
        "SLPM_668.54", // the same, budget edition
        "SLPM_659.98", // Vampire: Darkstalkers Collection
        "SLPM_666.37", // the same, budget edition
    };

    for (const char *disc : discs)
        if (startup != NULL && !strcmp(startup, disc))
            return true;
    return false;
}

// The first word. Called before the disc starts.
inline void sysClearLowWords(const char *startup)
{
    if (sysReadsLowWords(startup))
        memset((void *)0x00080000, 0, LOW_WORDS_BYTES);
}

// The second. Where launch data of `size` bytes that would lie at `at` goes.
inline void *sysSkipLowWords(const char *startup, void *at, unsigned int size)
{
    u8 *start = static_cast<u8 *>(at), *words = (u8 *)0x000C0000;

    if (start + size > words && start < words + LOW_WORDS_BYTES && sysReadsLowWords(startup))
        return words + LOW_WORDS_BYTES;
    return at;
}

#endif
