#include "ee_core/include/thread1.h"
#include "include/sysexec.h"

#include <string.h>

struct NextProgram
{
    const char *filename; // the kernel loads it, or NULL
    void *entry;          // it is in memory already
    int argc;
    char **argv;
};

static u8 nextStack[4096] __attribute__((aligned(16)));

static void startNext(void *arg)
{
    const NextProgram *next = static_cast<const NextProgram *>(arg);

    if (next->filename != NULL)
        LoadExecPS2(next->filename, next->argc, next->argv);
    else
        ExecPS2(next->entry, NULL, next->argc, next->argv);
}

static void leaveFor(NextProgram next)
{
    leaveInThread1(&startNext, &next, nextStack, sizeof(nextStack));
    startNext(&next);
}

void sysExecPS2(void *entry, int argc, char **argv)
{
    leaveFor({NULL, entry, argc, argv});
}

void sysLoadExecPS2(const char *filename, int argc, char **argv)
{
    leaveFor({filename, NULL, argc, argv});
}

constexpr unsigned int LOW_WORDS_BYTES = 0x100; // OSDMenu, which found the cause, keeps the same room free at 0x80000

static bool readsLowWords(const char *startup)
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

void sysClearLowWords(const char *startup)
{
    if (readsLowWords(startup))
        memset((void *)0x00080000, 0, LOW_WORDS_BYTES);
}

void *sysSkipLowWords(const char *startup, void *at, unsigned int size)
{
    u8 *start = static_cast<u8 *>(at), *words = (u8 *)0x000C0000;

    if (start + size > words && start < words + LOW_WORDS_BYTES && readsLowWords(startup))
        return words + LOW_WORDS_BYTES;
    return at;
}
