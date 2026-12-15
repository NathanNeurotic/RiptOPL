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
static void DelayThread(int) {}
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
    static MmceSlotState slot;
    slot.slotIndex = 0;
    slot.probePresence();
    assert(slot.present && !strcmp(slot.prefix, "mmce0:/RIPTOPL/"));
    dropped(1);

    /* Still there: nothing to ask again, also when one or two probes find the bus busy. */
    slot.probePresence();
    failures = MMCE_PRESENCE_PROBE_MAX - 1;
    slot.probePresence();
    assert(slot.present && failures == 0);
    dropped(1);

    /* Pulled. It has answered nothing since, so there is nothing to forget yet. */
    failures = 1000;
    slot.probePresence();
    slot.probePresence();
    assert(!slot.present && slot.prefix[0] == '\0');
    dropped(1);

    /* Back, perhaps with new covers on it, or another card altogether. */
    failures = 0;
    slot.probePresence();
    assert(slot.present && !strcmp(slot.prefix, "mmce0:/RIPTOPL/"));
    dropped(2);

    /* An NBD server session resets the IOP and the page starts over: the card may have been changed meanwhile. */
    slot.resetState(0);
    slot.probePresence();
    assert(slot.present);
    dropped(3);
}
''')
    header = (root / 'include/mmceint.h').read_text(encoding='utf-8').replace('\r\n', '\n')
    start = header.index('struct MmceSlotState\n')
    (Path(tmp) / 'mmceslot.h').write_text(header[start:header.index('\n};\n', start) + 4])
    exe = Path(tmp) / 'return'
    subprocess.run(['g++', '-std=c++17', '-Wall', '-Wextra', '-Werror', '-o', str(exe), str(cpp)], check=True)
    subprocess.run([str(exe)], check=True)
print('PASS: a returning MMCE card is asked again for what it did not have; a busy bus is not a return')
