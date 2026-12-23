#include "ee_core/include/thread1.h"
#include "include/sysexec.h"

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
