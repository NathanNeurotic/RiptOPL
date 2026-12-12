"""The block-device driver pass loads the BDM core before any driver that imports it.

usbmass_bd, IEEE1394_bd, mx4sio_bd and the others import the bdm library, and an IOP module whose import
is not resident is refused with a link error (-200). The core was loaded only by a started device page
(bdmInit). With the device start mode on Manual or Off no page is started at boot, while this pass is
queued regardless, so iLinkman loaded and IEEE1394_bd was refused: "ILINK man=0 bd=-200 drivers did NOT
load" on the diagnostic build's boot screen.

Use --baseline <bdmsupport.cpp> to see the check fail on the code before the fix.
"""
from pathlib import Path
import sys

root = Path(__file__).resolve().parents[2]
path = Path(sys.argv[2]) if len(sys.argv) == 3 and sys.argv[1] == '--baseline' else root / 'src/sources/bdmsupport.cpp'
source = path.read_text(encoding='utf-8-sig')

start = source.index('void bdmLoadBlockDeviceModules(void)\n{')
body = source[start:source.index('\n}', start)]

core = body.find('bdmLoadCoreModules(0);')
assert core >= 0, 'the driver pass never loads the BDM core'
for driver in ('bdmLoadUsbMassBd()', '&iLinkman_sdk_irx', '&IEEE1394_bd_sdk_irx', '&mx4sio_bd_irx', 'hddDiagLoadModulesReady()'):
    at = body.find(driver)
    assert at >= 0, driver + ' is no longer loaded in this pass; update this test'
    assert core < at, 'the BDM core must be loaded before ' + driver

# Only when a driver is going to be loaded: an all-off configuration keeps the core out of IOP memory.
guard = body.rfind('if (bdmShouldQueueModuleLoad())', 0, core)
assert guard >= 0 and body[guard:core].count('\n') == 1, 'the core load must be gated on a driver being wanted'

# The core load takes sysLoadModuleLock itself and must not run under bdmLoadModuleLock's wait.
assert core < body.index('WaitSema(bdmLoadModuleLock);'), 'load the core before taking bdmLoadModuleLock'

# The imports this rests on.
for imports in ('modules/ilink/IEEE1394_bd/src/imports.lst',):
    assert 'bdm_IMPORTS_start' in (root / imports).read_text(encoding='utf-8'), imports + ' no longer imports bdm'

print('ok')
