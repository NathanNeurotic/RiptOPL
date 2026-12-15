"""An MMCE card that comes back is asked again for the art and music it did not have.

A card is never listed, so each name it said it does not have is remembered instead (ArtIndex::noteAbsent), and a
USB hotplug no longer clears that. A card taken to a PC and put back may hold new covers, so its return must.

A probe that fails because the bus is busy is not a removal: forgetting then would make every missing picture on
the page pay its 1.2-1.5 s open again.

This compiles MmceSlotState::probePresence (src/sources/mmcesupport.cpp) on the host with a scripted card.
"""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
src = (root / 'src/sources/mmcesupport.cpp').read_text(encoding='utf-8').replace('\r\n', '\n')


def function(signature):
    start = src.index(signature)
    return src[start:src.index('\n}\n', start) + 3]


constants = ''.join(re.search(r'^constexpr int %s = [^\n]+\n' % name, src, re.M).group(0)
                    for name in ('MMCE_PRESENCE_PROBE_MAX', 'MMCE_PRESENCE_RETRY_US'))
with tempfile.TemporaryDirectory(prefix='mmce-return-') as tmp:
    cpp = Path(tmp) / 'return.cpp'
    cpp.write_text(r'''
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
struct base_game_info_t { int unused; };
struct item_list_t;
static char gMMCEPrefix[32] = "RIPTOPL/";
static int failures, probes; /* the next `failures` probes get no answer */
static int fileXioDevctl(const char *, int, void *, int, void *, int)
{
    ++probes;
    if (failures > 0) {
        --failures;
        return -1;
    }
    return 0;
}
static int sleeps;
static void DelayThread(int) { ++sleeps; }
static int artDrops, missDrops, bgmDrops;
void artIndexInvalidateDevice(const char *prefix) { assert(!strcmp(prefix, "mmce")); ++artDrops; }
void cacheInvalidateFailMemo() { ++missDrops; }
void bgmInvalidateDefault() { ++bgmDrops; }
#include "mmceslot.h"
''' + constants + function('void MmceSlotState::getDeviceRoot(') + function('void MmceSlotState::refreshArtRoots(')
        + function('void MmceSlotState::resetState(') + function('void MmceSlotState::probePresence(') + r'''
static void dropped(int times) { assert(artDrops == times && missDrops == times && bgmDrops == times); }
int main()
{
    /* A slot that has never held a card is asked once, at init too: an empty slot pays no retries. */
    static MmceSlotState empty;
    empty.slotIndex = 1;
    failures = 1000;
    empty.probePresence();
    assert(!empty.present && probes == 1 && sleeps == 0);
    failures = probes = sleeps = 0;

    static MmceSlotState slot;
    slot.slotIndex = 0;
    slot.probePresence();
    assert(slot.present && !strcmp(slot.prefix, "mmce0:/RIPTOPL/"));
    dropped(1);

    /* Still there: nothing to ask again, also when one or two probes of the idle poll find the bus busy. */
    slot.probePresence(true);
    failures = MMCE_PRESENCE_PROBE_MAX - 1;
    slot.probePresence(true);
    assert(slot.present && failures == 0);
    dropped(1);

    /* Pulled. It has answered nothing since, so there is nothing to forget yet. */
    failures = 1000;
    slot.probePresence(true);
    slot.probePresence(true);
    assert(!slot.present && slot.prefix[0] == '\0');
    dropped(1);

    /* While it is out, the idle poll asks once and does not pause: three asks with two 200 ms pauses held the I/O
       worker about 1 s on every poll. Init and the check before a launch still ask MMCE_PRESENCE_PROBE_MAX times. */
    probes = sleeps = 0;
    slot.probePresence(true);
    assert(!slot.present && probes == 1 && sleeps == 0);
    probes = sleeps = 0;
    slot.probePresence();
    assert(!slot.present && probes == MMCE_PRESENCE_PROBE_MAX && sleeps == MMCE_PRESENCE_PROBE_MAX - 1);

    /* Back, perhaps with new covers on it, or another card altogether. The poll finds it. */
    failures = 0;
    slot.probePresence(true);
    assert(slot.present && !strcmp(slot.prefix, "mmce0:/RIPTOPL/"));
    dropped(2);

    /* An NBD server session resets the IOP and the page starts over: the card may have been changed meanwhile. */
    slot.resetState(0);
    failures = MMCE_PRESENCE_PROBE_MAX - 1; /* a busy bus does not hide it at init */
    slot.probePresence();
    assert(slot.present);
    dropped(3);
}
''')
    # Which callers are polls: the idle poll asks for both slots as a poll, init and the check before a PS1 launch
    # do not.
    poll = function('int MmceSource::needsUpdate(')
    assert poll.count('probePresence(true)') == 2 and poll.count('probePresence()') == 0, 'the idle poll must probe as a poll'
    assert src.count('probePresence()') == 2, 'init and the launch check probe with the full retry budget'
    header = (root / 'include/mmceint.h').read_text(encoding='utf-8').replace('\r\n', '\n')
    start = header.index('struct MmceSlotState\n')
    (Path(tmp) / 'mmceslot.h').write_text(header[start:header.index('\n};\n', start) + 4])
    exe = Path(tmp) / 'return'
    subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-o', str(exe), str(cpp)], check=True)
    subprocess.run([str(exe)], check=True)
print('PASS: a returning MMCE card is asked again for what it did not have; a busy bus is not a return')
