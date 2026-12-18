"""Backend fixes ported from RIPPS2 (akilluminati47/RIPPS2, builds 114-115).

1. POPS files: vcdConfirmPopsFiles lets a launch through only when POPS_IOX.PAK and POPS.PAK, or POPS.ELF
   with IOPRP252.IMG, are beside the game, and otherwise asks, naming what is missing. When another started
   drive has a complete set, it first offers to copy over only the files this drive lacks (RIPPOPS, builds
   89 and 115); a declined or failed copy falls back to the ask.
2. IOP reset: reset() makes every source forget its "module loaded" latches, so the next initAllSupport
   loads iLink, MX4SIO, ATA, PCCF, UDPBD, HDD, MMCE and UDPFS again (they stayed dead after the NBD server).
3. FreeType: neither FT_Init_FreeType nor FT_Done_FreeType is called; both live in ftinit.c with every
   module's table and would link them all back in.
4. MMCE Game ID: the send waits to SEE the card go busy before it trusts "not busy"; a failed busy query
   is retried and never reads as "ready" (CodeRabbit on OPL #1084).
5. FreeType: a failed module add leaves no library handle behind for fntEnd to free twice.
"""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
vcd = (root / 'src/sources/vcdsupport.cpp').read_text()
start = vcd.index('static const char *const vcdPopsFiles[]')
block = vcd[start:vcd.index('static int vcdRaModuleStatus(')]

program = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#define POPS_FOLDER "POPS"
#define LOG(...) ((void)0)
#define _STR_POPS_FILES_MISSING 0
#define _STR_POPS_COPY_OFFER 1
#define _STR_POPS_COPYING 2
#define _STR_POPS_COPY_FAILED 3
#define MAX_BDM_DEVICES 2
#define BDM_MODE 0
static const char *_l(int id)
{
    static const char *const text[] = {"missing=[%s] in %s%s", "offer from %s: [%s] to %s%s", "copying %s", "failed %s to %s%s"};
    return text[id];
}
static int offered, copied, failCopy, rendered;
static const char *hddFolder = "SRC/POPS/";
static int bdmSlotEverConnected(int mode) { (void)mode; return 0; } /* mass%d:/ is no host path */
static int mmceModulesLoaded(void) { return 0; }
static int hddVisitCommonPops(int (*visit)(const char *folder, void *arg), void *arg) { return visit(hddFolder, arg); }
static int vcdSafeCopyFile(const char *src, const char *dst)
{
    char buf[16];
    size_t n;
    FILE *in, *out;
    if (failCopy)
        return -3;
    in = fopen(src, "rb");
    out = fopen(dst, "wb");
    assert(in && out);
    n = fread(buf, 1, sizeof(buf), in);
    fwrite(buf, 1, n, out);
    fclose(in);
    fclose(out);
    copied++;
    return 0;
}
static char vcdSep(const char *p) { (void)p; return '/'; }
static char last[512];
static int answer, asked;
namespace host {
struct Ui {
    int msgBox(const char *s, int confirm, void *unused)
    {
        (void)unused;
        asked++;
        if (!strncmp(s, "offer", 5))
            offered++;
        snprintf(last, sizeof(last), "%s", s);
        return confirm ? answer : 0;
    }
    void renderTextScreen(const char *s) { (void)s; rendered++; }
};
static Ui theUi;
static Ui &ui() { return theUi; }
}
''' + block + r'''
static void put(const char *name) { char p[64]; snprintf(p, sizeof(p), "POPS/%s", name); FILE *f = fopen(p, "wb"); fputs("x", f); fclose(f); }
static void putIn(const char *dir, const char *name, const char *text) { char p[64]; snprintf(p, sizeof(p), "%s%s", dir, name); FILE *f = fopen(p, "wb"); fputs(text, f); fclose(f); }
static int has(const char *name, const char *text) { char p[64], got[8] = ""; snprintf(p, sizeof(p), "POPS/%s", name); FILE *f = fopen(p, "rb"); if (!f) return 0; if (!fgets(got, sizeof(got), f)) got[0] = 0; fclose(f); return !strcmp(got, text); }
static void clearIn(const char *dir) { const char *n[] = {"POPS_IOX.PAK", "POPS.ELF", "POPS.PAK", "IOPRP252.IMG"}; char p[64]; for (int i = 0; i < 4; i++) { snprintf(p, sizeof(p), "%s%s", dir, n[i]); unlink(p); } }
static void clear(void) { const char *n[] = {"POPS_IOX.PAK", "POPS.ELF", "POPS.PAK", "IOPRP252.IMG"}; char p[64]; for (int i = 0; i < 4; i++) { snprintf(p, sizeof(p), "POPS/%s", n[i]); unlink(p); } }
int main(void) {
    mkdir("POPS", 0777);
    mkdir("SRC", 0777);
    mkdir("SRC/POPS", 0777);
    answer = 0;
    asked = 0; assert(vcdConfirmPopsFiles("") == 1 && asked == 0);             /* no root: nothing to check */
    asked = 0; assert(vcdConfirmPopsFiles("./") == 0 && asked == 1);           /* nothing there: asked, declined */
    assert(strstr(last, "POPS_IOX.PAK") && strstr(last, "POPS.PAK / POPS.ELF + IOPRP252.IMG"));
    answer = 1; assert(vcdConfirmPopsFiles("./") == 1); answer = 0;            /* launch anyway */
    put("POPS_IOX.PAK");
    asked = 0; assert(vcdConfirmPopsFiles("./") == 0 && !strstr(last, "POPS_IOX.PAK"));
    put("POPS.PAK");
    asked = 0; assert(vcdConfirmPopsFiles("./") == 1 && asked == 0);           /* set 1: IOX + PAK */
    clear(); put("POPS_IOX.PAK"); put("POPS.ELF"); put("IOPRP252.IMG");
    asked = 0; assert(vcdConfirmPopsFiles("./") == 1 && asked == 0);           /* set 2: IOX + ELF + IMG */
    clear(); put("POPS_IOX.PAK"); put("POPS.ELF");
    asked = 0; assert(vcdConfirmPopsFiles("./") == 0 && asked == 1);           /* ELF needs its IOPRP252.IMG */
    assert(strstr(last, "[IOPRP252.IMG]"));
    clear(); put("POPS.PAK");
    asked = 0; assert(vcdConfirmPopsFiles("./") == 0 && strstr(last, "[POPS_IOX.PAK]"));
    assert(offered == 0 && copied == 0);                                        /* no source anywhere: no offer */

    /* RIPPOPS: another drive has a set. Only what this drive lacks is offered and copied; nothing is overwritten */
    clear(); put("POPS.PAK");
    putIn("SRC/POPS/", "POPS_IOX.PAK", "y"); putIn("SRC/POPS/", "POPS.PAK", "y"); putIn("SRC/POPS/", "POPS.ELF", "y");
    putIn("SRC/POPS/", "IOPRP252.IMG", "y");
    answer = 1; asked = 0;
    assert(vcdConfirmPopsFiles("./") == 1 && asked == 1 && offered == 1 && copied == 3 && rendered == 3);
    assert(strstr(last, "offer from SRC/POPS/: [POPS_IOX.PAK, POPS.ELF, IOPRP252.IMG] to ./POPS"));
    assert(has("POPS_IOX.PAK", "y") && has("POPS.ELF", "y") && has("IOPRP252.IMG", "y") && has("POPS.PAK", "x"));

    /* declined: nothing copied, then the usual ask */
    clear(); offered = copied = 0; answer = 0; asked = 0;
    assert(vcdConfirmPopsFiles("./") == 0 && asked == 2 && offered == 1 && copied == 0 && strstr(last, "missing=["));
    assert(!has("POPS_IOX.PAK", "y"));

    /* a copy that fails: told, then the usual ask names what is still missing */
    clear(); offered = 0; answer = 1; failCopy = 1; asked = 0;
    assert(vcdConfirmPopsFiles("./") == 1 && asked == 3 && offered == 1); /* offer, failure, ask (answered launch) */
    failCopy = 0;

    /* an incomplete set elsewhere (no POPS_IOX.PAK) is no source */
    clear(); clearIn("SRC/POPS/"); putIn("SRC/POPS/", "POPS.PAK", "y"); offered = 0; answer = 0; asked = 0;
    assert(vcdConfirmPopsFiles("./") == 0 && asked == 1 && offered == 0);

    /* this drive is never its own source */
    clear(); put("POPS.PAK"); hddFolder = "./POPS/"; putIn("SRC/POPS/", "POPS_IOX.PAK", "y"); offered = 0; asked = 0;
    assert(vcdConfirmPopsFiles("./") == 0 && offered == 0);
    return 0;
}
'''
with tempfile.TemporaryDirectory(prefix='ripps2-port-') as temp:
    src = Path(temp) / 'pops.cpp'
    src.write_text(program)
    exe = Path(temp) / 'pops.exe'
    subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Wextra', '-Werror', str(src), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], cwd=temp, check=True)
print('ok   POPS files: both sets pass, another drive\'s set is offered and copied, a missing set asks')

opl = (root / 'src/app/opl.cpp').read_text()
body = opl[opl.index('void reset(void)\n{'):]
body = body[:body.index('\n}\n')]
for hook in ('bdmIopWasReset', 'hddIopWasReset', 'mmceIopWasReset', 'udpfsIopWasReset'):
    assert hook + '();' in body, hook + ' is not called from reset()'
bdm = (root / 'src/sources/bdmsupport.cpp').read_text()
bdmReset = bdm[bdm.index('void bdmIopWasReset(void)'):]
bdmReset = bdmReset[:bdmReset.index('\n}\n')]
for latch in ('iUSBModLoaded', 'iLinkModLoaded', 'iLinkManModLoaded', 'ieee1394ModLoaded', 'mx4sioModLoaded',
              'pccfModLoaded', 'hddModLoaded', 'udpbdModLoaded', 'udpbdNicClaimed', 'bdmDeviceModeStarted'):
    assert latch in bdmReset, latch + ' survives an IOP reset'
print('ok   reset() clears every source module latch')

fnt = (root / 'src/gfx/fntsys.cpp').read_text()
code = re.sub(r'//[^\n]*', '', fnt)
assert 'FT_Init_FreeType(' not in code and 'FT_Done_FreeType(' not in code, 'ftinit.c would link every FreeType module'
for module in ('tt_driver_class', 'cff_driver_class', 'sfnt_module_class', 'ft_smooth_renderer_class'):
    assert '&' + module in code, module + ' is not registered'
print('ok   FreeType registers only the TrueType/CFF modules')

mmce = (root / 'src/sources/mmcesupport.cpp').read_text()
send = mmce[mmce.index('int MmceSupport::sendGameID('):]
send = send[:send.index('\n}\n')]
assert 'fileXioDevctl(mmceDevice, 0x8,' in send and 'waitCardReady(' not in send and 'DelayThread(' not in send, 'Game ID send waits again'
assert 'waitGameIdSendOn' not in mmce and 'MMCE_GAMEID_START_MS' not in mmce, 'the Game ID start wait is back'
print('ok   MMCE Game ID is sent and the launch goes on, with no wait for the switch to begin')

# The latches are cleared, not just named: run bdmIopWasReset with every latch set.
latches = ('iUSBModLoaded', 'iLinkModLoaded', 'iLinkManModLoaded', 'ieee1394ModLoaded', 'mx4sioModLoaded',
           'pccfModLoaded', 'hddModLoaded', 'udpbdModLoaded', 'udpbdNicClaimed', 'bdmDeviceModeStarted',
           'moduleLoadFirstPassDone', 'udpbdSecondProbeDone', 'mx4sioSecondProbeDone', 'usbSecondProbeDone',
           'ilinkProbeDone')
reset_program = '#include <assert.h>\n#include <string.h>\nstatic int ' + ', '.join(l + ' = 1' for l in latches) + \
    ', pccfProbeGeneration, udpbdLoadedProtocol = 1, udpfsBdLoadedServerIp[4] = {1, 2, 3, 4};\nstruct { void setLoadedNetProtocol(int p) { udpbdLoadedProtocol = p; } } gBdmSupport;\n' + bdmReset + '\n}\nint main(void)\n{\n    bdmIopWasReset();\n' + \
    ''.join('    assert(%s == 0);\n' % l for l in latches) + \
    '    assert((udpfsBdLoadedServerIp[0] | udpfsBdLoadedServerIp[1] | udpfsBdLoadedServerIp[2] | udpfsBdLoadedServerIp[3]) == 0);\n' + \
    '    assert(udpbdLoadedProtocol == -1 && pccfProbeGeneration == 1);\n    bdmIopWasReset();\n' + \
    '    assert(pccfProbeGeneration == 1); /* CF probes again only when the reset unloaded it */\n    return 0;\n}\n'
with tempfile.TemporaryDirectory(prefix='ripps2-reset-') as temp:
    src = Path(temp) / 'reset.cpp'
    src.write_text(reset_program)
    exe = Path(temp) / 'reset.exe'
    subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Wextra', '-Werror', str(src), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print('ok   bdmIopWasReset clears every latch and asks CF to probe again')

# MMCE Game ID, run against scripted busy-query answers (-1 = the devctl failed).
wait = mmce[mmce.index('int MmceSupport::waitCardReady('):].replace('MmceSupport::', 'static ', 1)
wait = wait[:wait.index('\n}\n') + 3]
swapOn = mmce[mmce.index('int MmceSupport::waitSwapDoneOn('):].replace('MmceSupport::', 'static ', 1)
swapOn = swapOn[:swapOn.index('\n}\n') + 3]
settle = mmce[mmce.index('int MmceSupport::gameIdSettle('):].replace('MmceSupport::', 'static ', 1)
settle = settle[:settle.index('\n}\n') + 3]
lacks = mmce[mmce.index('static int mmceLacksBusyQuery('):]
lacks = lacks[:lacks.index('\n}\n') + 3]
startKey = mmce[mmce.index('static int mmceStartPressed('):]
startKey = startKey[:startKey.index('\n}\n') + 3]
sleepKey = mmce[mmce.index('static void mmceSleepReadingStart('):]
sleepKey = sleepKey[:sleepKey.index('\n}\n') + 3]
defines = ''.join(line + '\n' for line in mmce.splitlines() if line.startswith(('constexpr int MMCE_GAMEID_START', 'constexpr int MMCE_GAMEID_QUERY', 'constexpr int MMCE_CARD_READY', 'constexpr int MMCE_HISTORY_SWITCH', 'constexpr int MMCE_START_SAMPLE')))
mmce_program = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define LOG(...) ((void)(0 && printf(__VA_ARGS__)))     /* arguments stay referenced */
#define diagLog(...) ((void)(0 && printf(__VA_ARGS__)))
#define KEY_START 1
#define _STR_MMCE_GAMEID_CARD_WAIT 0
#define _STR_PLEASE_WAIT 1
#define MMCE_MODE_COUNT 2
''' + defines + r'''
static int gAutoLaunchGame, gAutoLaunchBDMGame;
static int script[512], scriptLen, calls, startPressed, slept, rendered, acked, noBusyQuery, asked[2], lastAsked = -1;
/* The script is the card's state over time, read by the busy query (0x2). The presence probe (0x1) reads the
   same state: a card whose next busy answer is -1 is silent for everything, so presence fails too and uses
   up that slot -- unless noBusyQuery, a firmware that answers presence but has no busy query at all. -2 is a
   card that answers the presence probe and falls silent before the busy query (the start of a swap, between
   the two commands): presence answers, the busy query fails. Every query is also counted for the slot asked. */
static int fileXioDevctl(const char *d, int cmd, void *a, unsigned al, void *b, unsigned bl)
{
    (void)a; (void)al; (void)b; (void)bl;
    assert(cmd == 0x1 || cmd == 0x2);
    assert(strncmp(d, "mmce", 4) == 0 && (d[4] == '0' || d[4] == '1'));
    asked[d[4] - '0']++;
    lastAsked = d[4] - '0';
    int answer = calls < scriptLen ? script[calls] : script[scriptLen - 1];
    if (cmd == 0x1) {
        if (noBusyQuery || answer != -1)
            return 0;
        calls++;
        return -1;
    }
    calls++;
    return answer < 0 ? -1 : answer;
}
/* START: presses still to come, each read at once (startPressed), or a tap held from tapFrom until tapUntil, in us
   of sleep (slept). readPads samples the pad as pad.c does (the last sample becomes the old one) and getKeyOn is an
   edge between the two: each press is seen once, and a tap that begins and ends between two reads is never seen. */
static int tapFrom = -1, tapUntil = -1, padDown, padWasDown;
static void tap(int from, int until) { tapFrom = from; tapUntil = until; padDown = padWasDown = 0; }
static void readPads(void) { padWasDown = padDown; padDown = tapFrom >= 0 && slept >= tapFrom && slept < tapUntil; }
static int getKeyOn(int key) { (void)key; if (startPressed > 0) { startPressed--; return 1; } return padDown && !padWasDown; }
static const char *_l(int id) { return id == _STR_PLEASE_WAIT ? "Please wait." : "%d"; }
static char lastLine[64]; /* the last frame drawn */
namespace host { struct Ui { void renderTextScreen(const char *s) { rendered++; acked += !strcmp(s, "Please wait."); snprintf(lastLine, sizeof(lastLine), "%s", s); } }; static Ui theUi; static Ui &ui() { return theUi; } }
static void DelayThread(int us) { slept += us; }
''' + r'''
static int gameIdTargetMask = (1 << 0);
static int waitCardReady(const char *device, int *start);
''' + lacks + startKey + sleepKey + wait + swapOn + settle + r'''
int main(void)
{
    const int noQuery[] = {-1};
    const int stuckBusy[] = {1};

    /* Recover an actual failed probe: presence, then busy, bounded. */
    const int idleCard[] = {0};
    memcpy(script, idleCard, sizeof(idleCard)); scriptLen = 1; calls = 0;
    calls = 0;
    assert(waitSwapDoneOn("mmce0:/", "test", NULL) == 0 && calls == 1); /* nothing waited out: no settle */
    const int stillLoading[] = {1, 1, 0};
    memcpy(script, stillLoading, sizeof(stillLoading)); scriptLen = 3; calls = 0;
    assert(waitSwapDoneOn("mmce0:/", "test", NULL) == 1 && calls == 3); /* busy: waited out */
    const int silentThenLoading[] = {-1, -1, 1, 0};
    memcpy(script, silentThenLoading, sizeof(silentThenLoading)); scriptLen = 4; calls = 0;
    assert(waitSwapDoneOn("mmce0:/", "test", NULL) == 1 && calls == 4); /* silent, then loading: waited out */
    const int silentThenIdleCard[] = {-1, -1, 0};
    memcpy(script, silentThenIdleCard, sizeof(silentThenIdleCard)); scriptLen = 3; calls = 0;
    assert(waitSwapDoneOn("mmce0:/", "test", NULL) == 1 && calls == 3); /* silent, then idle: a swap ended between polls */
    memcpy(script, noQuery, sizeof(noQuery)); scriptLen = 1; calls = 0;
    assert(waitSwapDoneOn("mmce0:/", "test", NULL) == 0 && calls == (MMCE_CARD_READY_SILENT_MS + 199) / 200); /* never answers: bounded */
    noBusyQuery = 1;
    calls = slept = 0;
    assert(waitSwapDoneOn("mmce0:/", "test", NULL) == 0 && calls == 2 && slept == 0); /* presence but no busy query (asked twice): ~0 ms */
    noBusyQuery = 0;
    /* The card answers the presence probe and falls silent before the busy query: the start of its swap, not a
       firmware without the busy query. Waited out like any silence, then reported, so the caller settles. */
    const int fellSilentBetween[] = {-2, -1, 0};
    memcpy(script, fellSilentBetween, sizeof(fellSilentBetween)); scriptLen = 3; calls = 0;
    assert(waitSwapDoneOn("mmce0:/", "test", NULL) == 1 && calls == 3);
    const int fellSilentThenLoading[] = {-2, -1, -1, 1, 0};
    memcpy(script, fellSilentThenLoading, sizeof(fellSilentThenLoading)); scriptLen = 5; calls = 0;
    assert(waitSwapDoneOn("mmce0:/", "test", NULL) == 1 && calls == 5);
    /* The card's silence is on screen like the rest of its wait (a frame for every look that found it silent),
       and START launches now: 0, so the caller does not settle a card that answers nothing. The press is answered
       at once with one "Please wait." frame. An idle card draws nothing. */
    memcpy(script, idleCard, sizeof(idleCard)); scriptLen = 1; calls = rendered = 0;
    assert(waitSwapDoneOn("mmce0:/", "test", NULL) == 0 && calls == 1 && rendered == 0);
    memcpy(script, silentThenIdleCard, sizeof(silentThenIdleCard)); scriptLen = 3; calls = rendered = 0;
    assert(waitSwapDoneOn("mmce0:/", "test", NULL) == 1 && calls == 3 && rendered == 2);
    memcpy(script, noQuery, sizeof(noQuery)); scriptLen = 1; calls = slept = rendered = acked = 0;
    assert(waitSwapDoneOn("mmce0:/", "test", NULL) == 0 && rendered == (MMCE_CARD_READY_SILENT_MS + 199) / 200);
    calls = slept = rendered = acked = 0;
    startPressed = 1;
    assert(waitSwapDoneOn("mmce0:/", "test", NULL) == 0 && calls == 1 && slept == 0 && rendered == 1 && acked == 1);
    startPressed = 0;

    /* The MX4SIO leg's settle: settled on an idle card or one without the busy query, not on one that fell silent
       between the presence and busy queries (the swap starting): that one is looked at again. */
    memcpy(script, idleCard, sizeof(idleCard)); scriptLen = 1; calls = slept = 0;
    assert(gameIdSettle(1000) == 0 && calls == 1 && slept == 0);
    memcpy(script, fellSilentBetween, sizeof(fellSilentBetween)); scriptLen = 3; calls = slept = 0;
    assert(gameIdSettle(1000) == 0 && calls == 3 && slept == 200 * 1000);
    noBusyQuery = 1;
    memcpy(script, noQuery, sizeof(noQuery)); scriptLen = 1; calls = slept = 0;
    assert(gameIdSettle(1000) == 0 && calls == 2 && slept == 0);
    noBusyQuery = 0;
    calls = slept = 0;
    assert(gameIdSettle(1000) == -1 && calls == 1000 / 200 + 1); /* never answers: expired, bounded */
    /* Dual-slot settle re-checks every targeted slot each pass so a late switch on slot 0 is still seen. */
    gameIdTargetMask = (1 << 0) | (1 << 1);
    const int lateSwitchOnSlot0[] = {0, 1, -1, 0, 1, 0, 0, 0};
    memcpy(script, lateSwitchOnSlot0, sizeof(lateSwitchOnSlot0)); scriptLen = 8;
    calls = slept = 0; asked[0] = asked[1] = 0;
    assert(gameIdSettle(1000) == 0 && calls == 8 && slept == 600 * 1000 && asked[0] == 7 && asked[1] == 8);
    gameIdTargetMask = 0;
    calls = 0;
    assert(gameIdSettle(1000) == 0 && calls == 0); /* no send this launch: nothing to settle */
    gameIdTargetMask = (1 << 0);

    /* START is read about once a frame while a wait sleeps between its looks at the card (getKeyOn is an edge
       between two reads), so a quick tap between two looks still launches, at the next look; the card is still
       asked once per interval. Each press is answered once with "Please wait.". */
    memcpy(script, noQuery, sizeof(noQuery)); scriptLen = 1;
    calls = slept = rendered = acked = 0;
    tap(250 * 1000, 350 * 1000); /* the silent phase looks at 200 and 400 ms */
    assert(waitSwapDoneOn("mmce0:/", "test", NULL) == 0 && calls == 3 && slept == 260 * 1000 && acked == 1 && !strcmp(lastLine, "Please wait."));
    /* The card wait reads START before either bound: a press caught in its last sleep launches (1), even on the
       look that would have ended the wait unconfirmed (-1) or at the cap (0). */
    memcpy(script, noQuery, sizeof(noQuery)); scriptLen = 1;
    calls = slept = rendered = acked = 0;
    tap(7100 * 1000, 7200 * 1000); /* the 30th silent look, at 7250 ms, ends the wait unconfirmed */
    assert(waitCardReady("mmce0:/", NULL) == 1 && calls == 30 && slept == 7100 * 1000 && acked == 1);
    tap(-1, -1);
    calls = slept = 0;
    assert(waitCardReady("mmce0:/", NULL) == -1 && calls == 30 && slept == 29 * 250 * 1000);
    memcpy(script, stuckBusy, sizeof(stuckBusy)); scriptLen = 1;
    calls = slept = rendered = acked = 0;
    tap(179900 * 1000, 179950 * 1000); /* the look at 180 s ends the wait at the cap */
    assert(waitCardReady("mmce0:/", NULL) == 1 && calls == 721 && slept == 179910 * 1000 && acked == 1);
    tap(-1, -1);
    calls = slept = rendered = acked = 0;
    assert(waitCardReady("mmce0:/", NULL) == 0 && calls == 721 && acked == 0);

    /* No slot resolved (Auto mode after the card was taken out): neither wait asks anything or waits. */
    memcpy(script, noQuery, sizeof(noQuery)); scriptLen = 1; calls = slept = 0;
    assert(waitSwapDoneOn("", "test", NULL) == 0 && calls == 0 && slept == 0);
    return 0;
}
'''
with tempfile.TemporaryDirectory(prefix='ripps2-mmce-') as temp:
    src = Path(temp) / 'mmce.cpp'
    src.write_text(mmce_program)
    exe = Path(temp) / 'mmce.exe'
    subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', str(src), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print('ok   MMCE: failed device probes retain bounded recovery; normal launches do not wait for card switching')

# The launch resolves its core, the Neutrino-to-OPL-core fallback included, before the OPL core's preparation:
# a launch that falls back gets the early history write before any card-side
# file is opened (it used to skip them, and sysLaunchLoaderElf wrote the record right before the IOP reset).
vmc_prep = mmce[mmce.index('static void mmcePrepareVmcSlots('):mmce.index('void MmceSource::launch(')]
assert 'vmc_fd = fileXioOpen(' in vmc_prep, 'mmcePrepareVmcSlots must open the configured VMC file'
launch = mmce[mmce.index('void MmceSource::launch('):]
assert launch.count('sbResolveNeutrinoPath(') == 1, 'the MMCE launch resolves neutrino.elf once, before the OPL core preparation'
assert launch.index('sbResolveNeutrinoPath(') < launch.index('_STR_NEUTRINO_NOT_FOUND') < launch.index('if (!coreLoader) {') \
    < launch.index('sbEnsureIgrUsbDrivers(compatmask);') < launch.index('sysAddHistoryRecord(') < launch.index('mmcePrepareVmcSlots('), \
    'a Neutrino setting that falls back to the OPL core must get the OPL core preparation, history write first'
assert launch.count('sbEnsureIgrUsbDrivers(') == 1, 'one IGR driver check per MMCE launch, before any card switch'
print('ok   MMCE: the core (and its OPL-core fallback) is resolved before the OPL core preparation, so a fallback writes history early too')

new_library = fnt[fnt.index('static FT_Error fntNewLibrary('):]
new_library = new_library[:new_library.index('\n}\n')]
add_fail = new_library[new_library.index('FT_Add_Module('):]
assert add_fail.index('FT_Done_Library(*library);') < add_fail.index('*library = NULL;') < add_fail.index('return error;'), \
    'a failed FT_Add_Module must not leave a freed library for fntEnd'
print('ok   FreeType: a failed module add leaves no library for fntEnd to free again')
