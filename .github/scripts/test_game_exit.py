#!/usr/bin/env python3
"""A game that quits by itself comes back to the exit ELF, also with a virtual memory card in slot 1.

Such a game leaves its drivers on the IOP, MCEMU too: mc0: is then the virtual card, the exit ELF is on the real one,
and the loader hung. The in-game reset has restarted the IOP by the time it gets here and must not do so again.

Runs the real IGR_LoadExitElf() from ee_core against a model of the IOP: a reset can be refused, takes a while, and
nothing answers until it is done. It loses the address for commands to the IOP, cuts off a save to a virtual card, and
leaves the USB controller running, which then writes into the restarted IOP's memory.
"""
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def function(path, start):
    source = (ROOT / path).read_text(encoding='utf-8').replace('\r\n', '\n')
    if start not in source:
        sys.exit('%s not found in %s' % (start, path))
    at = source.index(start)
    return source[at:source.index('\n}\n', at) + 3]


loader = function('ee_core/src/iopmgr.c', 'void Restart_Iop(void)\n{') + function('ee_core/src/padhook.c', 'void IGR_LoadExitElf(void)\n{')

PROGRAM = r'''
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned char u8;
typedef struct { int epc, gp; } t_ExecData;
enum { GAME, BOOTING, CLEAN };
static const char *const names[] = {"still running the game's drivers", "still restarting", "clean, but nobody to answer"};
static int iop, address, busy, shutdowns, resets, refuse, wait;
static struct { volatile u8 combo_type; } Pad_Data;
#define PADEMU
enum { USB_MODE, DISC_MODE };
static struct { char ExitPath[32]; int GameMode; } cfg = {"mc0:/APPS/RIPTOPL.ELF", USB_MODE};
static jmp_buf started;
static char _end;
#define USE_LOCAL_EECORE_CONFIG __typeof__(&cfg) config = &cfg
#define EnableDebug 0
#define DBGCOL(...) ((void)0)
#define IGR_COMBO_START_SELECT 0xF6

static void needs(int state, const char *who)
{
    if (iop < state) {
        printf("FAIL: %s with the IOP %s\n", who, names[iop]);
        exit(1);
    }
}

static int Reset_Iop(void)
{
    if (!address || busy) {
        printf("FAIL: the reset %s\n", busy ? "cut off a save and left the USB controller running" : "went to address 0");
        exit(1);
    }
    if (refuse-- > 0)
        return 0;
    iop = BOOTING;
    address = 0;
    resets++;
    return 1;
}

static int SifIopSync(void)
{
    if (iop == BOOTING && wait-- <= 0)
        iop = CLEAN;
    return iop != BOOTING;
}

static void SifInitRpc(int mode) { (void)mode; needs(iop == BOOTING ? CLEAN : GAME, "SifInitRpc()"); address = 1; }
static int oplIGRShutdown(int poff)
{
    if (poff || !address || iop != GAME) {
        puts("FAIL: the shutdown before the reset");
        exit(1);
    }
    busy = 0;
    shutdowns++;
    return 0;
}
static void sbv_patch_disable_prefix_check(void) { needs(CLEAN, "the prefix patch"); }
static int LoadModule(const char *name, int len, const char *args) { (void)len; (void)args; needs(address ? CLEAN : CLEAN + 1, name); return 0; }
static int LoadElf(const char *name, t_ExecData *elf) { (void)elf; needs(CLEAN, name); return strcmp(name, cfg.ExitPath); }
static void ExecPS2(void *entry, void *gp, int argc, char **argv)
{
    (void)entry;
    (void)gp;
    longjmp(started, argc == 1 && !strcmp(argv[0], cfg.ExitPath) ? 1 : 2);
}
static void Exit(int code) { printf("FAIL: left for the browser (%d)\n", code); exit(1); }
static void WipeUserMemory(void *from, void *to) { (void)from; (void)to; }
static int GetMemorySize(void) { return 0; }
static void FlushCache(int op) { (void)op; }
static void delay(int count) { (void)count; }
static void LoadFileExit(void) {}
static void SifExitIopHeap(void) {}
static void SifExitRpc(void) {}

@LOADER@

static void run(const char *what, int state, int known, u8 combo, int expected)
{
    int how;

    iop = state;
    address = known;
    busy = state == GAME;
    Pad_Data.combo_type = combo;
    resets = shutdowns = 0;
    refuse = wait = 2;
    how = setjmp(started);
    if (!how)
        IGR_LoadExitElf();
    if (how != 1 || resets != expected || shutdowns != expected) {
        printf("FAIL: %s: %d resets of the IOP and %d shutdowns, expected %d\n", what, resets, shutdowns, expected);
        exit(1);
    }
}

int main(void)
{
    run("the in-game reset", CLEAN, 0, IGR_COMBO_START_SELECT, 0);
    run("a game that quits by itself", GAME, 1, 0, 1);
    run("a game that restarted the IOP before it quit", GAME, 0, 0, 1);
    cfg.GameMode = DISC_MODE; /* no virtual cards, and nobody there to answer a shutdown */
    run("a disc that quits by itself", CLEAN, 1, 0, 0);
    puts("game exit: the exit ELF is loaded from a clean IOP, shut down and reset once");
    return 0;
}
'''.replace('@LOADER@', loader)

with tempfile.TemporaryDirectory() as temp:
    source, exe = Path(temp) / 'exit.c', Path(temp) / 'exit.exe'
    source.write_text(PROGRAM, encoding='utf-8')
    subprocess.run(['gcc', '-std=gnu99', '-O1', '-Wall', '-Werror', '-Wno-unused-function', '-Wno-int-to-pointer-cast', str(source), '-o', str(exe)],
                   check=True, timeout=60)
    result = subprocess.run([str(exe)], timeout=30)
sys.exit(result.returncode)
