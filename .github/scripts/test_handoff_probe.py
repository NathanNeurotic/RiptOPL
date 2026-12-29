"""The keep-IOP handoff probe must not refuse a target the child could still load (#755 triage).

sysLoadELFCommon (src/platform/elfldr_noreset.c) opens the target once more after the launch teardown, so a bad
path fails in OPL instead of inside the child loader. On FatBaldDad's UDPBD setup neutrino.elf on
mmce0: opened fine before the teardown and failed that probe after it, and the old probe refused on
the first failed open(). The child loads the target through fileXio, not newlib, so the probe now:

- returns at once, with no delay, when the first open() works (the normal case);
- accepts a file that only fileXio can open (the child's own route);
- retries a bounded ~3 s for a device that is still settling;
- on a real refusal, tells "device root still opens" from "device root gone" apart.

This compiles probeTargetOnce, probeDeviceRootOpens and probeTarget from src/platform/elfldr_noreset.c on the
host with open/fileXio/DelayThread replaced by a scripted device, and checks each outcome, the time
it costs and the diagnostic code it reports.

A refused handoff must not come back either: every caller has torn the menu down by then, and a return left the
launch screen standing for good (Neutrino on a memory card that had switched to the game's own card).
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / 'src/platform/elfldr_noreset.cpp').read_text(encoding='utf-8').replace('\r\n', '\n')
header = (root / 'include/launchdiag.h').read_text(encoding='utf-8').replace('\r\n', '\n')
failures = []


def function_text(signature, source=source):
    match = re.search(r'^' + re.escape(signature) + r'[^;{]*\)\s*\{', source, re.M)
    if match is None:
        failures.append('%s...) not found' % signature)
        return ''
    end = source.index('\n}', match.start())
    return source[match.start():end] + '\n}\n'


def define(name):
    match = re.search(r'^#define ' + name + r'\s+(.+)$', source, re.M)
    if match is None:
        failures.append('src/platform/elfldr_noreset.c: #define %s not found' % name)
        return '0'
    return match.group(1).strip()


enum = re.search(r'enum LaunchDiagRefusal \{.*?\};', header, re.S)
if enum is None:
    failures.append('include/launchdiag.h: enum LaunchDiagRefusal not found')

functions = ''.join(function_text(sig) for sig in (
    'static int probeTargetOnce(',
    'static int probeDeviceRootOpens(',
    'static int probeTarget(',
))

# -bsdfs=bd names the game's OWN bdm device ("<driver><devNr>p0"): a second stick on the same driver
# is usb1, never usb0. The bdm leg must copy massDeviceIndex before the teardown frees pDeviceData.
system_c = ''.join((root / p).read_text(encoding='utf-8') for p in ('src/platform/system.cpp', 'src/platform/sysneutrino.cpp', 'src/platform/sysdisc.cpp', 'src/platform/sysvmc.cpp')).replace('\r\n', '\n')
bdm_c = ''.join((root / p).read_text(encoding='utf-8') for p in ('src/sources/bdmsupport.cpp', 'src/sources/bdmlaunch.cpp')).replace('\r\n', '\n')
if '"-dvd=bdfs:%s%dp0", driver, bdDevNr >= 0 ? bdDevNr : 0' not in system_c:
    failures.append('sysLaunchNeutrino: the bdfs tuple must use the caller\'s bdm device number')

# Quick boot preserves the inherited stack the -dvd path points into.
# Only the condition of the -qb statement itself: the text between the last "if ((" before the -qb
# flag check and that check. (Other rules, like -logo's, name the same devices.)
qb_at = system_c.find('!neutrinoArgHasActiveFlag(gNeutrinoArgs, "-qb")')
qb_if = system_c.rfind('if ((', 0, qb_at) if qb_at >= 0 else -1
qb_cond = system_c[qb_if:qb_at] if qb_if >= 0 and qb_at - qb_if < 400 else None
for dev in ('usb', 'ilink', 'mx4sio', 'ata', 'udpfs', 'udpfsbd', 'udpbd'):
    if qb_cond is None or ('!strcmp(deviceName, "%s")' % dev) not in qb_cond:
        failures.append('sysLaunchNeutrino: expected automatic quick boot support for %s' % dev)
if qb_cond is None or 'fsOverride <= 1' not in qb_cond:
    failures.append('sysLaunchNeutrino: ATA quick boot must be limited to Auto or exFAT')
copy = bdm_c.find('int bdmDevNr = pDeviceData->massDeviceIndex;')
if copy < 0 or copy > bdm_c.find('deinitEx(sbNeutrinoDeinitException(neutrinoPath)') or \
        'neutrinoBsdfs, bdmDevNr, &neutrinoVmc);' not in bdm_c:
    failures.append('bdmTryNeutrinoLaunch: copy massDeviceIndex before deinitEx and pass it to sysLaunchNeutrino')

# The child loader serves every handoff; its colours must compile out with LAUNCH_DIAG 0.
loader = (root / 'elfldr/loader.c').read_text(encoding='utf-8').replace('\r\n', '\n')
if re.search(r'^\s*LAUNCHDIAG_BGCOLOUR\s*=', loader, re.M) or \
        not re.search(r'#if LAUNCH_DIAG\s*\n#define LAUNCHDIAG_CHILD_PAINT\(color\) \(LAUNCHDIAG_BGCOLOUR = \(color\)\)\s*\n#else\s*\n'
                      r'#define LAUNCHDIAG_CHILD_PAINT\(color\) \(\(void\)0\)', loader):
    failures.append('elfldr/loader.c: child colour writes must go through the LAUNCH_DIAG-gated LAUNCHDIAG_CHILD_PAINT')

# The probe must be what sysLoadELFCommon actually calls, ahead of the stage-10 marker.
common = function_text('static int sysLoadELFCommon(')
call = common.find('probeTarget(filename, diag)')
if call < 0 or call > common.find('launchDiagMark(10)'):
    failures.append('sysLoadELFCommon: must gate the handoff on probeTarget(filename, diag) before stage 10')
if re.search(r'open\(filename, O_RDONLY\)', common):
    failures.append('sysLoadELFCommon: a bare open() probe is back -- it refuses what the child could load')

# The menu is gone at every handoff, so each one that is refused has to leave the program.
keep_iop = re.search(r'^\w+ sysLoadELFKeepIOP\(', source, re.M)
functions += function_text(keep_iop.group(0)) if keep_iop else ''
functions += function_text('void sysLaunchNeutrino(', (root / 'src/platform/sysneutrino.cpp').read_text(encoding='utf-8').replace('\r\n', '\n'))
for path in sorted((root / 'src').rglob('*.cpp')):
    text = path.read_text(encoding='utf-8').replace('\r\n', '\n')
    for call in re.finditer(r'\n +(?:if \()?sysLoadELFApp(?:Fallback)?\(', text):
        if not re.search(r'\b(?:exit\(0\)|LoadExecPS2\()', '\n'.join(text[call.start() + 1:].split('\n')[:9])):
            failures.append('%s:%d: a refused handoff returns into the torn-down menu' %
                            (path.relative_to(root).as_posix(), text.count('\n', 0, call.start()) + 2))

HARNESS = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LOG(...) ((void)0)
#define O_RDONLY 0
#define PROBE_RETRIES @RETRIES@
#define PROBE_RETRY_US @RETRY_US@
@ENUM@

/* Scripted device: open() succeeds from call number openOkFrom on (0 = never), fileXioOpen likewise. */
static int openCalls, xioCalls, openOkFrom, xioOkFrom, rootOk;
static long delayedUs;
static int held, refused;
static char lastRoot[64];

static int open(const char *p, int f) { (void)p; (void)f; ++openCalls; return (openOkFrom && openCalls >= openOkFrom) ? 3 : -1; }
static int close(int fd) { (void)fd; return 0; }
static int fileXioOpen(const char *p, int f, int m) { (void)p; (void)f; (void)m; ++xioCalls; return (xioOkFrom && xioCalls >= xioOkFrom) ? 4 : -1; }
static int fileXioClose(int fd) { (void)fd; return 0; }
static int fileXioDopen(const char *p) { snprintf(lastRoot, sizeof(lastRoot), "%s", p); return rootOk ? 5 : -1; }
static int fileXioDclose(int fd) { (void)fd; return 0; }
static void DelayThread(int us) { delayedUs += us; }
static void launchDiagHold(int stage, int ms) { (void)ms; held = stage; }
static void launchDiagRefuse(int code) { refused = code; }
static int sysLoadELF(const char *filename, const char *partition, int argc, char *argv[], int resetIop)
{
    (void)filename; (void)partition; (void)argc; (void)argv; (void)resetIop;
    return -1; /* refused */
}
#define diagLog(...) ((void)0)
#define sysRunNeutrinoLaunch(...) sysLoadELF("", "", 0, NULL, 0) /* refused before the handoff */
typedef void neutrino_vmc_args_t;

@FUNCTIONS@

static int fails;
static void run(const char *name, const char *path, int openFrom, int xioFrom, int rootIsOk, int diag,
                int wantRet, long wantDelayUs, int wantHeld, int wantRefused, const char *wantRoot)
{
    int ret;
    openCalls = xioCalls = 0;
    delayedUs = 0;
    held = refused = 0;
    lastRoot[0] = 0;
    openOkFrom = openFrom;
    xioOkFrom = xioFrom;
    rootOk = rootIsOk;
    ret = probeTarget(path, diag);
    if (ret != wantRet || delayedUs != wantDelayUs || held != wantHeld || refused != wantRefused ||
        (wantRoot && strcmp(lastRoot, wantRoot))) {
        printf("FAIL %s: ret=%d delay=%ldus held=%d refused=%d root='%s' (want %d %ldus %d %d '%s')\n", name, ret,
               delayedUs, held, refused, lastRoot, wantRet, wantDelayUs, wantHeld, wantRefused, wantRoot ? wantRoot : "");
        fails++;
    }
}

int main(int argc, char *argv[])
{
    if (argc > 1) {
        if (!strcmp(argv[1], "sysLoadELFKeepIOP"))
            sysLoadELFKeepIOP("mc0:/gone.elf", "", argc, argv);
        else
            sysLaunchNeutrino("usb", "", "", 0, 0, "mc0:/gone.elf", "", 0, 0, 0, 0, NULL);
        return 3; /* came back */
    }
    const long step = PROBE_RETRY_US, all = (long)PROBE_RETRIES * PROBE_RETRY_US;

    run("first open works", "mmce0:/NEUTRINO/neutrino.elf", 1, 0, 1, 1, 0, 0, 0, 0, NULL);
    run("fileXio only", "mmce0:/NEUTRINO/neutrino.elf", 0, 1, 1, 1, 0, 0, 15, 0, NULL);
    run("settles on 4th open", "mmce0:/NEUTRINO/neutrino.elf", 4, 0, 1, 1, 0, 3 * step, 16, 0, NULL);
    run("fileXio settles later", "mass0:/NEUTRINO/neutrino.elf", 0, 3, 1, 1, 0, 2 * step, 15, 0, NULL);
    run("gone, root opens", "mmce0:/NEUTRINO/neutrino.elf", 0, 0, 1, 1, -1, all, 0, LAUNCHDIAG_REFUSE_OPEN_ROOT_OK, "mmce0:/");
    run("gone, root gone", "mmce0:NEUTRINO/neutrino.elf", 0, 0, 0, 1, -1, all, 0, LAUNCHDIAG_REFUSE_OPEN_ROOT_GONE, "mmce0:/");
    run("pfs root", "pfs0:OPL/NEUTRINO/neutrino.elf", 0, 0, 0, 1, -1, all, 0, LAUNCHDIAG_REFUSE_OPEN_ROOT_GONE, "pfs0:/");
    run("no diag: no markers", "mmce0:/NEUTRINO/neutrino.elf", 0, 1, 1, 0, 0, 0, 0, 0, NULL);
    run("no diag refusal", "mmce0:/NEUTRINO/neutrino.elf", 0, 0, 0, 0, -1, all, 0, 0, NULL);

    if (all < 2000000 || all > 5000000) {
        printf("FAIL retry budget %ld us: must stay a bounded few seconds\n", all);
        fails++;
    }
    return fails ? 1 : 0;
}
'''


def run_harness():
    program = (HARNESS.replace('@RETRIES@', define('PROBE_RETRIES'))
               .replace('@RETRY_US@', define('PROBE_RETRY_US'))
               .replace('@ENUM@', enum.group(0) if enum else '')
               .replace('@FUNCTIONS@', functions))
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / 'probe.c'
        exe = Path(tmp) / 'probe'
        src.write_text(program, encoding='utf-8')
        build = subprocess.run(['gcc', '-std=gnu99', '-Wall', '-Werror', '-Wno-unused-function', '-o', str(exe), str(src)],
                               capture_output=True, text=True)
        if build.returncode != 0:
            failures.append('harness did not compile:\n' + build.stderr)
            return
        result = subprocess.run([str(exe)], capture_output=True, text=True)
        if result.returncode != 0:
            lines = [line for line in result.stdout.splitlines() if line]
            # A crash prints nothing: never let a dead harness read as a pass.
            failures.extend(lines or ['harness exited %d with no result:\n%s' % (result.returncode, result.stderr)])
        for name in ('sysLoadELFKeepIOP', 'sysLaunchNeutrino'):
            if subprocess.run([str(exe), name], capture_output=True).returncode != 0:
                failures.append('%s: a refused handoff returns into the torn-down menu' % name)


run_harness()

if failures:
    print('Handoff probe checks FAILED:')
    for failure in failures:
        print(' - ' + failure)
    sys.exit(1)
print('handoff probe: 9 device scenarios, retry budget, call site and refusal OK')
