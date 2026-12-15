#!/usr/bin/env python3
"""A module that is already loaded is not waited for while another one starts.

sysLoadModuleBuffer holds one lock for a whole load, the driver's own start included, and asked whether the
module was already loaded only after taking it. A driver's start can take seconds (the MX4SIO one waits for the
bus it shares with the pads and the MMCE cards). Start Device asks for the BDM core once for each of its eight
pages, on the menu thread, so pressed while the IO worker was starting a driver it froze the menu for that long.

This runs the real sysLoadModuleBuffer. The second thread is a call made while a module is starting; the lock
says who would have had to wait. Host only: how long a start takes needs a console.
"""
from pathlib import Path
import os
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = (ROOT / 'src/platform/system.cpp').read_text(encoding='utf-8')


def function(signature):
    start = SOURCE.index(signature)
    brace = SOURCE.index('{', start)
    end, depth = brace + 1, 1
    while depth:
        depth += (SOURCE[end] == '{') - (SOURCE[end] == '}')
        end += 1
    return SOURCE[start:end]


HARNESS = r'''
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
typedef int s32;
#define LOG(...) ((void)0)
constexpr int MAX_MODULES = 64;
static void *g_sysLoadedModBuffer[MAX_MODULES];
static s32 sysLoadModuleLock = 1;
static int held, waits, starts, startResult;
static void (*whileStarting)(void), (*whileWaiting)(void);
/* What the other thread does at that point, once. */
static void meanwhile(void (**other)(void))
{
    void (*run)(void) = *other;
    *other = NULL;
    if (run)
        run();
}
namespace raii {
struct SemaLock {
    explicit SemaLock(s32)
    {
        meanwhile(&whileWaiting);
        waits += held;
        held++;
    }
    ~SemaLock() { held--; }
};
}
static int SifExecModuleBuffer(void *, unsigned int, unsigned int, const char *, int *result)
{
    assert(held);
    starts++;
    meanwhile(&whileStarting);
    *result = startResult;
    return 20 + starts;
}
@LOAD@
static char core[4], driver[4], late[4], both[4];
static int load(void *module) { return sysLoadModuleBuffer(module, 4, 0, NULL); }

int main()
{
    assert(load(core) == 0 && starts == 1);
    assert(load(core) == 0 && starts == 1); /* once is enough */

    /* The IO worker starts a driver; meanwhile the menu asks for the core again. */
    whileStarting = [] { assert(load(core) == 0 && starts == 2); };
    assert(load(driver) == 0 && starts == 2);
    assert(waits == 0);

    /* One that is not loaded yet has to wait its turn. */
    g_sysLoadedModBuffer[1] = NULL;
    whileStarting = [] { assert(load(late) == 0); };
    assert(load(driver) == 0 && waits == 1);

    /* Two threads ask for the same one: the second finds it loaded when its turn comes. */
    int before = starts;
    whileWaiting = [] { assert(load(both) == 0); };
    assert(load(both) == 0 && starts == before + 1);

    /* A driver that declined to stay is not taken for loaded. */
    static char refused[4];
    startResult = 1;
    assert(load(refused) == -2);
    startResult = 0;
    before = starts;
    assert(load(refused) == 0 && starts == before + 1);

    /* A full table still knows its own modules and refuses new ones. */
    static char many[MAX_MODULES][4], extra[4];
    int n = 0;
    while (load(many[n]) == 0)
        n++;
    assert(load(many[0]) == 0 && load(core) == 0);
    assert(load(extra) == -1);
    puts("module loads: a loaded module never waits for another one's start (host only)");
}
'''

parts = ''
if 'static int sysModuleLoaded(' in SOURCE:
    parts = function('static int sysModuleLoaded(') + '\n'
harness = HARNESS.replace('@LOAD@', parts + function('int sysLoadModuleBuffer('))
with tempfile.TemporaryDirectory() as tmp:
    cpp, exe = Path(tmp) / 'load.cpp', Path(tmp) / 'load.exe'
    cpp.write_text(harness, encoding='utf-8')
    flags = ['-std=gnu++17', '-Wall', '-Wextra', '-Werror']
    if os.name != 'nt':
        flags += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all']
    subprocess.run([os.environ.get('CXX', 'g++'), *flags, str(cpp), '-o', str(exe)], check=True, timeout=120)
    subprocess.run([str(exe)], check=True, timeout=30)
