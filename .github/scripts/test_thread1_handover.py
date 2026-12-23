#!/usr/bin/env python3
"""The program that runs next gets thread 1 as its main thread, as after a cold boot.

ExecPS2(), LoadExecPS2() and Exit() keep the calling thread, with its ID, and delete all others. IGR leaves the
game in its own worker thread, so whatever ran after it had another ID, until the console was switched off. Some
games wake up "thread 1" and wait for ever when their main thread is another one (issue #434, Vampire:
Darkstalkers Collection). The finding is pcm720's, who fixed the same in OSDMenu.

Runs the real IGR_Exit() from ee_core and the real sysExecPS2() and sysLoadExecPS2() from the menu against a model
of the EE kernel's thread table: IDs are handed out from a queue of free ones, only a dormant thread can be
deleted, interrupts wake up the game's threads at any time, and a thread of a higher priority runs at once.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def read(path):
    return (ROOT / path).read_text(encoding='utf-8').replace('\r\n', '\n')


def cut(source, start, end):
    if start not in source:
        sys.exit('%r not found' % start)
    at = source.index(start)
    return source[at:source.index(end, at)]


# The parts of <kernel.h> that the code uses, and the model behind them. Valid C and C++.
KERNEL_H = r'''
#ifndef FAKE_KERNEL_H
#define FAKE_KERNEL_H
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned char u8;
typedef int s32;
typedef unsigned int u32;
typedef struct t_ee_thread
{
    int status;
    void *func;
    void *stack;
    int stack_size;
    void *gp_reg;
    int initial_priority;
    int current_priority;
    u32 attr;
    u32 option;
} ee_thread_t;
extern void *_gp;

#define THREADS 256
enum { NONE, DORMANT, READY, RUNNING, WAITING, SUSPENDED };
static struct { int state, priority, wakeups; void (*func)(void *); void *arg; } threads[THREADS];
static int queue[THREADS], queued; /* the free IDs, the next one to be handed out first */
static int fifo;                   /* a freed ID goes to the end of the queue, or is the next one */
static int current, creates, fail_create, fail_start, waker;
static u8 *stack_from, *stack_to;  /* where the new thread's stack may lie */
static jmp_buf left;
static struct { int thread, code, argc; const char *how; const void *entry, *gp; char **argv; } out;

static void stop(const char *why)
{
    printf("%s\n", why);
    exit(1);
}

static void release(int id)
{
    threads[id].state = NONE;
    if (fifo) {
        queue[queued++] = id;
    } else {
        memmove(queue + 1, queue, queued++ * sizeof(int));
        queue[0] = id;
    }
}

/* An interrupt wakes up the thread the scenario names, and whoever has the highest priority runs. */
static void interrupt(void)
{
    if (waker && threads[waker].state == WAITING)
        threads[waker].state = READY;
    for (int id = 1; id < THREADS; id++)
        if (threads[id].state == READY && threads[id].priority < threads[current].priority) {
            if (id == waker)
                stop("a thread of the game ran during the hand-over");
            threads[current].state = READY;
            threads[current = id].state = RUNNING;
            threads[id].func(threads[id].arg);
            stop("the new thread returned");
        }
}

static inline int GetThreadId(void) { return current; }

static inline int ChangeThreadPriority(int id, int priority)
{
    int old = threads[id ? id : current].priority;
    threads[id ? id : current].priority = priority;
    interrupt();
    return old;
}

static inline int TerminateThread(int id)
{
    interrupt();
    if (id == current || threads[id].state == NONE || threads[id].state == DORMANT)
        return -1;
    threads[id].state = DORMANT;
    return id;
}

static inline int DeleteThread(int id)
{
    interrupt();
    if (id == current || threads[id].state != DORMANT)
        return -1;
    release(id);
    return id;
}

static inline int CreateThread(ee_thread_t *thread)
{
    int id;
    u8 *stack = (u8 *)thread->stack;
    interrupt();
    if (++creates > THREADS)
        stop("CreateThread is called without end");
    if (thread->status || thread->current_priority || thread->attr || thread->option)
        stop("the thread's description is not initialised");
    if (thread->gp_reg != &_gp)
        stop("the new thread has another global pointer");
    if (stack < stack_from || stack + thread->stack_size > stack_to || (uintptr_t)stack % 16 || thread->stack_size % 16)
        stop("the new thread's stack is somewhere else");
    if (thread->stack_size < 2048)
        stop("the new thread's stack is too small");
    if (fail_create || !queued)
        return -1;
    /* The kernel puts the first context at the top of the stack. */
    memset(stack + thread->stack_size - 0x2a0, 0xcc, 0x2a0);
    id = queue[0];
    memmove(queue, queue + 1, --queued * sizeof(int));
    threads[id].state = DORMANT;
    threads[id].priority = thread->initial_priority;
    threads[id].wakeups = 0;
    threads[id].func = (void (*)(void *))thread->func;
    return id;
}

static inline int StartThread(int id, void *arg)
{
    interrupt();
    if (fail_start || threads[id].state != DORMANT)
        return -1;
    threads[id].state = READY;
    threads[id].arg = arg;
    interrupt();
    return id;
}

static inline int SleepThread(void)
{
    int next = 0;
    if (threads[current].wakeups > 0)
        return --threads[current].wakeups;
    threads[current].state = WAITING;
    for (int id = 1; id < THREADS; id++)
        if (threads[id].state == READY && (!next || threads[id].priority < threads[next].priority))
            next = id;
    if (!next)
        stop("every thread sleeps");
    if (!threads[next].func)
        stop("a thread of the game ran during the hand-over");
    threads[current = next].state = RUNNING;
    threads[next].func(threads[next].arg);
    stop("the new thread returned");
    return 0;
}

/* The caller keeps its thread, all others are deleted, 1 to 255. */
static void leave(const char *how, const void *entry, const void *gp, int code, int argc, char **argv)
{
    out.how = how;
    out.gp = gp;
    out.thread = current;
    out.entry = entry;
    out.code = code;
    out.argc = argc;
    out.argv = argv;
    for (int id = 1; id < THREADS; id++)
        if (id != current && threads[id].state != NONE)
            release(id);
    longjmp(left, 1);
}

static inline s32 ExecPS2(void *entry, void *gp, int argc, char **argv) { leave("ExecPS2", entry, gp, 0, argc, argv); return 0; }
static inline void LoadExecPS2(const char *file, s32 argc, char **argv) { leave("LoadExecPS2", file, NULL, 0, argc, argv); }
static inline void Exit(s32 code) { leave("Exit", NULL, NULL, code, 0, NULL); }

/* A console on which the threads up to `last` are in use, and the caller runs. */
static void console(int in_order, int last, int caller, int priority)
{
    memset(threads, 0, sizeof(threads));
    memset(&out, 0, sizeof(out));
    queued = creates = fail_create = fail_start = waker = 0;
    fifo = in_order;
    for (int id = 1; id < THREADS; id++) {
        if (id > last && id != caller) {
            queue[queued++] = id;
            continue;
        }
        threads[id].state = id % 3 == 0 ? READY : id % 3 == 1 ? WAITING : SUSPENDED;
        threads[id].priority = 64 + id % 7;
    }
    current = caller;
    threads[caller].state = RUNNING;
    threads[caller].priority = priority;
}

/* What the next program's first threads are called. */
static const char *next_ids(void)
{
    static char text[32];
    snprintf(text, sizeof(text), "%d %d %d", queue[0], queue[1], queue[2]);
    return text;
}
#endif
'''

COMMON = r'''
static const char *scenario;
#define CHECK(condition, ...)                        \
    do {                                             \
        if (!(condition)) {                          \
            printf("%s: ", scenario);                \
            printf(__VA_ARGS__);                     \
            printf("\n");                            \
            exit(1);                                 \
        }                                            \
    } while (0)

/* Every way of being called, for the function RUN() calls. */
static void scenarios(void)
{
    for (int order = 1; order >= 0; order--) {
        scenario = "from a worker thread, while thread 1 waits";
        console(order, 5, 6, 0);
        RUN();
        CHECK(out.thread == 1, "handed over in thread %d", out.thread);
        if (order)
            CHECK(!strcmp(next_ids(), "2 3 4"), "the next program's first threads are %s", next_ids());

        scenario = "from a worker thread, in a game that did not get thread 1";
        console(order, 12, 9, 0);
        RUN();
        CHECK(out.thread == 1, "handed over in thread %d", out.thread);

        scenario = "from a worker thread, when nobody has thread 1";
        console(order, 8, 7, 0);
        release(1);
        RUN();
        CHECK(out.thread == 1, "handed over in thread %d", out.thread);

        scenario = "from a worker thread, when thread 2 is free as well";
        console(order, 8, 7, 0);
        release(2);
        RUN();
        CHECK(out.thread == 1, "handed over in thread %d", out.thread);

        scenario = "from a worker thread, when thread 1 has ended";
        console(order, 8, 7, 0);
        threads[1].state = DORMANT;
        RUN();
        CHECK(out.thread == 1, "handed over in thread %d", out.thread);

        scenario = "with every thread in use";
        console(order, 255, 200, 0);
        RUN();
        CHECK(out.thread == 1, "handed over in thread %d", out.thread);

        scenario = "from a thread with wakeups to spare";
        console(order, 5, 6, 0);
        threads[6].wakeups = 3;
        RUN();
        CHECK(out.thread == 1, "handed over in thread %d", out.thread);

        scenario = "from an ordinary thread, while interrupts wake up a more important one";
        console(order, 5, 6, 64);
        for (int id = 1; id < 6; id++)
            threads[id].state = id == 4 ? WAITING : SUSPENDED;
        threads[4].priority = 5;
        waker = 4;
        RUN();
        CHECK(out.thread == 1, "handed over in thread %d", out.thread);

        scenario = "from thread 1";
        console(order, 5, 1, 64);
        for (int id = 2; id < 6; id++)
            threads[id].state = SUSPENDED;
        RUN();
        CHECK(out.thread == 1 && creates == 0, "handed over in thread %d after creating %d", out.thread, creates);

        /* Better in another thread than not at all. */
        scenario = "when no thread can be created";
        console(order, 5, 6, 0);
        fail_create = 1;
        RUN();
        CHECK(out.thread == 6, "handed over in thread %d", out.thread);

        scenario = "when the new thread does not start";
        console(order, 5, 6, 0);
        fail_start = 1;
        RUN();
        CHECK(out.thread == 6, "handed over in thread %d", out.thread);
    }
}
'''

padhook = read('ee_core/src/padhook.c')
exit_code = cut(padhook, 'static void IGR_Leave(', '// IGR VBLANK_END')
linkfile = read('ee_core/linkfile')

EE_CORE = r'''
#include <kernel.h>
#if __has_include("thread1.h")
#include "thread1.h"
#endif
static struct { char ExitPath[32]; void *igrExitEntry; } cfg;
#define USE_LOCAL_EECORE_CONFIG __typeof__(cfg) *config = &cfg
void *_gp;
static u8 ram[0x4000] __attribute__((aligned(16))); /* ee_core's last 16 KB, ending at _end */
#define _end (*(ram + sizeof(ram)))
/* The linker keeps this much free below _end, above the stack that the IGR worker may be using. */
#define _igr_fallback_end (ram + sizeof(ram) - @FREE@)
static void IGR_ExitElfEntry(void) {}
@EXIT@
static const void *program; /* what the game is left for, NULL for the console's Browser */

static void game(void)
{
    if (!setjmp(left))
        IGR_Exit(0x1234567);
    if (program ? strcmp(out.how, "ExecPS2") || out.entry != program || out.gp != &_gp || out.argc != 0 : strcmp(out.how, "Exit") || out.code != 0x1234567)
        stop(program ? "the exit program is not started" : "the console's Browser is not started with the game's code");
}
#define RUN() game()
@COMMON@
int main(void)
{
    static int trampoline;
    stack_to = ram + sizeof(ram);
    stack_from = _igr_fallback_end;

    strcpy(cfg.ExitPath, "mc0:/BOOT/BOOT.ELF");
    program = (void *)IGR_ExitElfEntry;
    scenarios();
    program = cfg.igrExitEntry = &trampoline; /* on the HDD */
    scenarios();
    cfg.ExitPath[0] = '\0';
    program = NULL;
    scenarios();
    puts("ok");
    return 0;
}
'''

MENU = r'''
#include "src/platform/sysexec.cpp"
void *_gp;
static int entry, load;

/* As the callers do: the arguments are on the stack of the thread that hands over. */
static void menu(void)
{
    char logo[] = "rom0:PS2LOGO", path[] = "cdrom0:\\SLPM_659.98;1";
    char *argv[] = {logo, path};

    stack_from = NULL;
    stack_to = (u8 *)UINTPTR_MAX;
    if (!setjmp(left)) {
        if (load)
            sysLoadExecPS2("rom0:PS2LOGO", 1, argv + 1);
        else
            sysExecPS2(&entry, 2, argv);
        stop("the hand-over came back");
    }
    if (load) {
        if (strcmp(out.how, "LoadExecPS2") || strcmp((const char *)out.entry, "rom0:PS2LOGO") || out.argc != 1 || strcmp(out.argv[0], "cdrom0:\\SLPM_659.98;1"))
            stop("the disc's program is not started as asked");
    } else if (strcmp(out.how, "ExecPS2") || out.entry != &entry || out.gp != NULL || out.argc != 2 ||
               strcmp(out.argv[0], "rom0:PS2LOGO") || strcmp(out.argv[1], "cdrom0:\\SLPM_659.98;1")) {
        stop("the program is not started as asked");
    }
}
#define RUN() menu()
@COMMON@
int main(void)
{
    scenarios();
    load = 1;
    scenarios();
    puts("ok");
    return 0;
}
'''


def run(name, code, compiler, tmp):
    source, binary = Path(tmp, name), Path(tmp, name + '.bin')
    source.write_text(code.replace('@COMMON@', COMMON), encoding='utf-8')
    build = subprocess.run(compiler + ['-g', '-O1', '-Wall', '-Wno-unused-function', '-fsanitize=address,undefined',
                                       '-fno-sanitize-recover=all', '-I', str(tmp), '-I', str(ROOT), '-I', str(ROOT / 'ee_core/include'),
                                       str(source), '-o', str(binary)], capture_output=True, text=True)
    if build.returncode:
        sys.exit('%s did not compile:\n%s' % (name, build.stderr))
    result = subprocess.run([str(binary)], capture_output=True, text=True)
    return result.stdout.strip() + result.stderr if result.returncode or result.stdout != 'ok\n' else ''


failures = []
with tempfile.TemporaryDirectory() as tmp:
    Path(tmp, 'kernel.h').write_text(KERNEL_H, encoding='utf-8')

    free = re.search(r'ASSERT\(_igr_fallback_end \+ (0x[0-9A-Fa-f]+) <= _end,', linkfile)
    if free is None:
        sys.exit('ee_core/linkfile no longer keeps room above the IGR stack')
    said = run('ee_core.c', EE_CORE.replace('@EXIT@', exit_code).replace('@FREE@', free.group(1)), ['gcc', '-std=gnu11', '-Wno-int-to-pointer-cast', '-Wno-pointer-to-int-cast'], tmp)
    if said:
        failures.append('ee_core, leaving the game ' + said)

    menu = 'src/platform/sysexec.cpp'
    if (ROOT / menu).exists():
        said = run('menu.cpp', MENU, ['g++', '-std=c++17'], tmp)
        if said:
            failures.append('the menu, starting a program ' + said)
        if menu not in read('ps2.yaml'):
            failures.append('ps2.yaml does not build ' + menu)
    else:
        failures.append('there is no %s: the menu starts games in whatever thread it runs in' % menu)

    # Whatever the menu starts goes through these two. Only the way back to the console's own Browser does not.
    for path in sorted((ROOT / 'src').rglob('*.c*')):
        if path == ROOT / menu:
            continue
        code = re.sub(r'//[^\n]*|/\*[\s\S]*?\*/', '', path.read_text(encoding='utf-8'))
        for call in re.findall(r'(?<!\w)(?:ExecPS2|LoadExecPS2)\([^;]*;', code):
            if not call.startswith('LoadExecPS2("rom0:OSDSYS"'):
                failures.append('%s starts a program by itself: %s' % (path.relative_to(ROOT), call))

if failures:
    sys.exit('\n'.join(failures))
print('hand-over in thread 1: OK')
