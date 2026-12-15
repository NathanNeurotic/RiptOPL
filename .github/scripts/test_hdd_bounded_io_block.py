#!/usr/bin/env python3
"""The HDD source's menu-thread waits for the I/O worker are bounded (hddsupport.cpp hddBlockIo).

renameVcd, saveCueSettings and the Ember/VCD launches hold the I/O worker before they use pfs0:/pfs1: or the
VCD list it builds. They used to wait for it with ioBlockOps(1), which has no limit: one request stuck on a
device froze the menu for good. hddBlockIo waits a bounded time; when the worker does not go idle it lets go,
tells the user, and the action does nothing, so a launch never starts with I/O still in flight.

1. hddBlockIo itself, compiled against a scripted I/O queue: idle, stuck, and its bound.
2. Every caller: no unbounded wait is left, each call is checked, a failure returns before anything else
   runs, and a launch's call comes before its teardown and handoff.
"""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
hdd = (ROOT / 'src/sources/hddsupport.cpp').read_text(encoding='utf-8')


def strip_comments(text):
    text = re.sub(r'/\*.*?\*/', '', text, flags=re.S)
    return re.sub(r'//[^\n]*', '', text)


def function(signature):
    start = hdd.index(signature)
    return hdd[start:hdd.index('\n}\n', start) + 2]


helper = hdd[hdd.index('constexpr int HDD_IO_DRAIN_TICKS'):]
helper = helper[:helper.index('\n}\n') + 2]

program = r'''
#include <assert.h>
#include <stddef.h>
static int blocked, pending, stuck, lastTicks, messages, lastMessage;
static int ioBlockOpsTimed(int block, int ticks)
{
    lastTicks = ticks;
    if (block)
        blocked = 1;
    if (!stuck)
        pending = 0; /* the worker finishes what it was doing within the bound */
    return 0;
}
static int ioBlockOps(int block)
{
    assert(block == 0); /* only the unbounded wait would pass 1 */
    blocked = 0;
    return 0;
}
static int ioHasPendingRequests(void) { return pending; }
enum { _STR_HDD_OPL_PARTITION_BUSY = 7 };
static const char *_l(int id) { lastMessage = id; return ""; }
#define LOG(...)
namespace host {
struct Ui { int msgBox(const char *, int, void *) { messages++; return 0; } };
static Ui theUi;
static Ui &ui() { return theUi; }
}
@HELPER@
int main(void)
{
    static_assert(HDD_IO_DRAIN_TICKS > 0 && HDD_IO_DRAIN_TICKS <= 80, "a bound of seconds, never unbounded (< 0)");
    pending = 1; /* idle once the worker finishes */
    assert(hddBlockIo() == 1 && blocked && messages == 0 && lastTicks == HDD_IO_DRAIN_TICKS);
    blocked = 0;
    pending = 1, stuck = 1; /* a request stuck on a device */
    assert(hddBlockIo() == 0 && !blocked && messages == 1 && lastMessage == _STR_HDD_OPL_PARTITION_BUSY);
    assert(lastTicks == HDD_IO_DRAIN_TICKS);
    return 0;
}
'''.replace('@HELPER@', helper)

with tempfile.TemporaryDirectory(prefix='hdd-io-block-') as temp:
    source = Path(temp) / 'block.cpp'
    source.write_text(program, encoding='utf-8')
    exe = Path(temp) / 'block'
    subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', str(source), '-o', str(exe)],
                   check=True)
    subprocess.run([str(exe)], check=True)
print('ok   hddBlockIo: held when the worker goes idle; let go, the user told, when it does not within the bound')

code = strip_comments(hdd)
assert not re.search(r'\bioBlockOps\s*\(\s*1\s*\)', code), 'an unbounded ioBlockOps(1) wait is left in hddsupport.cpp'
assert not re.search(r'\bioBlockOpsTimed\s*\(\s*1\s*,\s*-', code), 'an unbounded ioBlockOpsTimed wait is left'
for at in [m.start() for m in re.finditer(r'\bhddBlockIo\s*\(\s*\)', code)]:  # the calls (the definition takes void)
    line = code[code.rfind('\n', 0, at) + 1:code.find('\n', at)]
    after = code[code.find('\n', at) + 1:]
    following = after[:after.find('\n')].strip()
    assert line.strip() == 'if (!hddBlockIo())' and following in ('return;', 'return 0;'), \
        'each hddBlockIo() is checked and a failure returns at once: ' + line.strip()

CALLERS = {
    'void HddSupport::renameVcd(': ('cueRenameGame(', 'vcdRenameFileInDir('),
    'int HddSource::saveCueSettings(': ('cueSaveGameSettings(',),
    'void HddSource::launchVcd(': ('hddDoLaunchEmber(', 'hddDoLaunchVcd('),
    'static void hddDoLaunchEmber(': ('fileXioMount(', 'deinit(', 'sysLaunchEmber('),
    'static void hddDoLaunchVcd(': ('hddInstallPopstarterMcFromCommon(', 'hddResolveHddPopstarter(', 'deinitEx(', 'sysLaunchPopstarter('),
}
for signature, later in CALLERS.items():
    body = strip_comments(function(signature))
    first = body.find('if (!hddBlockIo())')
    assert first >= 0, signature + ' holds the I/O worker with hddBlockIo'
    for call in later:
        assert first < body.index(call), f'{signature}: hddBlockIo() comes before {call}'
vcd = strip_comments(function('static void hddDoLaunchVcd('))
assert vcd.count('if (!hddBlockIo())') == 2, 'both POPSTARTER tiers hold the worker the bounded way'
print('ok   callers: renameVcd, saveCueSettings, launchVcd and the Ember/VCD launches use it, checked, before any work')
