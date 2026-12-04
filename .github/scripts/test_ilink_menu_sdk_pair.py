"""The menu loads the PS2SDK's own i.LINK pair; games that reset the IOP get RiptOPL's.

Launchstation build 972 embeds the PS2SDK iLinkman and IEEE1394_bd_mini, and that pair finds
FifthFox's drive (SCPH-39001). RiptOPL's menu loads exactly those two, so listing and Ember (which
keeps the menu's IOP) run on the same driver code. ee_core's module table keeps RiptOPL's pair,
whose IEEE1394_bd waits out the drive's login hold after an IOP reset.
"""
from pathlib import Path
import re
import sys

root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / 'tools'))
import lite_devices  # noqa: E402


def read(path):
    return (root / path).read_text(encoding='utf-8-sig')


yaml = read('ps2.yaml')
embed = re.search(r'embed_irx: \[([^\]]*)\]', yaml).group(1).replace(' ', '').split(',')
for entry in ('iLinkman:iLinkman_sdk', 'IEEE1394_bd_mini:IEEE1394_bd_sdk',
              'iLinkman_fork:iLinkman', 'IEEE1394_bd_mini_fork:IEEE1394_bd'):
    assert entry in embed, entry + ' is not embedded'

for source in ('src/sources/bdmsupport.cpp', 'src/sources/bdmdevices.cpp'):
    text = read(source)
    assert '&iLinkman_sdk_irx, size_iLinkman_sdk_irx' in text, source + ': the menu must load the SDK iLinkman'
    assert '&IEEE1394_bd_sdk_irx, size_IEEE1394_bd_sdk_irx' in text, source + ': the menu must load the SDK IEEE1394_bd'
    assert '&iLinkman_irx' not in text and '&IEEE1394_bd_irx' not in text, source + ' still loads the fork pair'

system = read('src/platform/system.cpp')
assert '(void *)&iLinkman_irx;' in system and '(void *)&IEEE1394_bd_irx;' in system, \
    'games that reset the IOP must keep the fork pair'

externs = read('include/extern_irx.h')
for symbol in ('iLinkman_sdk_irx', 'IEEE1394_bd_sdk_irx'):
    assert 'IMPORT_BIN2C(%s);' % symbol in externs, symbol + ' is not declared'

# The iLink lite build keeps both pairs; every other lite build drops both.
for device in lite_devices.DEVICES:
    dropped = {lite_devices.split(e)[0] for e in lite_devices.dropped(embed, device)}
    pairs = {'iLinkman', 'IEEE1394_bd_mini', 'iLinkman_fork', 'IEEE1394_bd_mini_fork'}
    if device == 'ilink':
        assert not (dropped & pairs), 'the iLink lite build drops ' + str(dropped & pairs)
    else:
        assert pairs <= dropped, device + ' lite build keeps ' + str(pairs - dropped)

print('PASS: the menu loads the PS2SDK i.LINK pair, games that reset the IOP load the fork pair')
