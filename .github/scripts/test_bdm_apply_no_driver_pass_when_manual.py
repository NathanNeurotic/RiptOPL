"""A settings apply does not queue the BDM driver pass while BDM is on Manual and not started.

Every full settings apply (applyConfig(..., 0) -> initAllSupport -> bdmEnumerateDevices) queued
bdmLoadBlockDeviceModules on the IO worker. With the start mode on Manual and no page started, that pass
loaded every enabled transport's drivers, with their settle waits, right in front of the save that the
Settings Start button queues next: "Saving settings" stayed up for a long time before the file was written
(build 4418, all devices on Manual). Manual means nothing loads until the user starts the page, and
starting it queues the same pass (bdmLoadModules).

This compiles the real bdmEnumerateDevices from src/sources/bdmdevices.cpp against stubs and checks:
boot still queues the pass (the core-first load of the boot pass is kept); after boot, Manual or Off with
nothing started queues nothing; Auto, a started BDM and a UDPBD/PC CARD protocol (which floors the
effective mode at Auto) still queue it, once. Boot is the caller's flag (bdmdevices sits below opl), so it
also checks that initAllSupport passes gBootInProgress.

Use --baseline <bdmdevices.cpp> to see the check fail on the code before the fix.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
path = Path(sys.argv[2]) if len(sys.argv) == 3 and sys.argv[1] == '--baseline' else root / 'src/sources/bdmdevices.cpp'
source = path.read_text(encoding='utf-8-sig').replace('\r\n', '\n')
match = re.search(r'^void bdmEnumerateDevices\((int boot)?\)\s*\{', source, re.M)
assert match, 'bdmEnumerateDevices(int boot) not found'
function = source[match.start():source.index('\n}', match.start())] + '\n}\n'
call = 'bdmEnumerateDevices(boot)' if match.group(1) else 'bdmEnumerateDevices()'  # () = code before the fix

if path == root / 'src/sources/bdmdevices.cpp':
    opl = (root / 'src/app/opl.cpp').read_text(encoding='utf-8-sig').replace('\r\n', '\n')
    start = opl.index('\nvoid initAllSupport(')
    assert 'bdmEnumerateDevices(gBootInProgress);' in opl[start:opl.index('\n}', start)], \
        'initAllSupport must pass gBootInProgress to bdmEnumerateDevices'

HARNESS = r'''
#include <stdio.h>

#define START_MODE_DISABLED 0
#define START_MODE_MANUAL 1
#define START_MODE_AUTO 2
#define IO_CUSTOM_SIMPLEACTION 7
#define LOG(...) ((void)0)

static int boot, mode, udpbd, queued, initCalls;
int bdmDeviceModeStarted;
static int oplIsBootInProgress(void) { return boot; }
static int bdmEffectiveStartMode(void) { return udpbd && mode != START_MODE_AUTO ? START_MODE_AUTO : mode; }
static void bdmInitDevicesData(void) { initCalls++; }
static void bdmLoadBlockDeviceModules(void) {}
static int ioPutRequestUnlessWaiting(int type, void *data)
{
    if (type == IO_CUSTOM_SIMPLEACTION && data == (void *)&bdmLoadBlockDeviceModules)
        queued++;
    return 0;
}

FUNCTION

static int failures;
static void expect(const char *what, int b, int m, int u, int s, int want)
{
    boot = b, mode = m, udpbd = u, bdmDeviceModeStarted = s, queued = initCalls = 0;
    CALL;
    if (queued != want || initCalls != 1) {
        printf("FAIL %s: driver pass queued %d time(s), want %d (page data refreshed %d)\n", what, queued, want, initCalls);
        failures++;
    } else
        printf("ok   %s\n", what);
}

int main(void)
{
    expect("boot, Manual, nothing started", 1, START_MODE_MANUAL, 0, 0, 1);
    expect("boot, Off", 1, START_MODE_DISABLED, 0, 0, 1);
    expect("settings apply, Manual, nothing started", 0, START_MODE_MANUAL, 0, 0, 0);
    expect("settings apply, Off", 0, START_MODE_DISABLED, 0, 0, 0);
    expect("settings apply, Auto", 0, START_MODE_AUTO, 0, 0, 1);
    expect("settings apply, Manual, page started", 0, START_MODE_MANUAL, 0, 1, 1);
    expect("settings apply, Manual, UDPBD or PC CARD selected", 0, START_MODE_MANUAL, 1, 0, 1);
    return failures != 0;
}
'''

with tempfile.TemporaryDirectory() as directory:
    src = Path(directory) / 'harness.c'
    exe = Path(directory) / 'harness'
    code = HARNESS.replace('FUNCTION', function.replace('reinterpret_cast<void *>(&bdmLoadBlockDeviceModules)',
                                                         '(void *)&bdmLoadBlockDeviceModules')).replace('CALL', call)
    src.write_text(code)
    build = subprocess.run(['gcc', '-std=gnu99', '-Wall', '-Werror', '-Wno-unused-function', '-o', str(exe), str(src)],
                           capture_output=True, text=True, check=False)
    if build.returncode != 0:
        sys.exit('harness did not compile:\n' + build.stderr)
    run = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
    sys.stdout.write(run.stdout)
    if run.returncode != 0:
        sys.exit('bdmEnumerateDevices: driver pass gating failed')
print('ok')
