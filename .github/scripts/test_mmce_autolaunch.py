"""Host checks for argv MMCE settings, per-slot sends, and card history error handling."""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]


def read(name):
    return (root / name).read_text(encoding="utf-8")


def function(text, signature):
    i = text.index(signature)
    return text[i:text.index("\n}", i) + 3]


opl = read("src/app/opl.cpp")
settings = read("src/app/settingsio.cpp")
mini = function(opl, "void miniInit(")
assert "configReadMmceSlots(configOPL);" in function(settings, "void _loadConfig(")
assert "configSetInt(configOPL, CONFIG_OPL_MMCE_GAMEID_MIGR, 1);" in settings
assert mini.index("if (ret & CONFIG_OPL)") < mini.index("configReadMmceSlots(")
block = mini[mini.index("#if LITE_HAS_MMCE_TOOLS"):].split("#endif", 1)[0] + "#endif\n"
assert "mmceArmGameIDTransport(" not in mini
assert "if (mode == BDM_MODE && gEnableMX4SIO)\n        mmceLoadModules();" in mini
assert "if (gMMCEEnableGameID || gEnableMX4SIO)" in opl
table = read("src/core/settings.cpp")
assert "gMMCEIGRSlot, LITE_HAS_MMCE_TOOLS ? 3 : 0" in table
assert "gMMCEEnableGameID, 0" in table
mmce = read("src/sources/mmcesupport.cpp")
neutrino = read("src/platform/sysneutrino.cpp")
history = read("src/core/OSDHistory.cpp")
ui = read("src/ui/guisettings.cpp")
assert 'deviceIGRSlots[] = {NULL, "1", "2", NULL, NULL}' in ui
for key in ("CFG_MMCEGAMEID", "CFG_MMCEIGRSLOT"):
    assert f"diaSetEnum(ui, {key}, deviceIGRSlots);" in ui
bdm = function(read("src/sources/bdmlaunch.cpp"), "int NeutrinoLauncher::tryLaunch(")
assert bdm.index("mmceSendGameID(") < bdm.index("if (gEnableDebug && !gAutoLaunchBDMGame && bdmDriverIsATA(") < bdm.index("diagSaveBeforeLaunch();")
support = read("src/sources/supportbase.cpp")
disc = function(support, "int sbLaunchDiscNeutrino(")
assert 'mmceSendGameID(gameid, elf, 0, "")' in disc
defines = "\n".join(re.findall(r"^#define (?:MMCE_GAMEID_|CONFIG_OPL_MMCE)[^\n]+",
                               read("include/mmcesupport.h") + read("include/config.h"), re.M))

program = defines + r"""
#include <cassert>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include "include/OSDHistory.h"
#include "include/raii.h"

#define LOG(...) ((void)0)
#define diagLog(...) ((void)0)
#define DEBUG_PRINTF(...) ((void)0)
#define _l(x) 0
int warnings;
namespace host { struct Ui { void warning(int,int) { ++warnings; } }; Ui ui(){ return {}; } }
int gMMCEIGRSlot, gMMCEEnableGameID, loads, pings, sends, failed;
int gAutoLaunchBDMGame = 1, gAutoLaunchGame = 0;
struct config_set_t { int gameid, migrated, igr; };
int configGetInt(config_set_t *cfg, const char *key, int *out) {
    int value = !strcmp(key, CONFIG_OPL_MMCE_GAMEID) ? cfg->gameid :
                !strcmp(key, CONFIG_OPL_MMCE_GAMEID_MIGR) ? cfg->migrated :
                !strcmp(key, CONFIG_OPL_MMCEIGR_SLOT) ? cfg->igr : -99;
    if (value == -99) return 0;
    *out = value;
    return 1;
}
void mmceLoadModules() { ++loads; }
constexpr int MMCE_MODE_COUNT = 2;
int fileXioDevctl(const char *device, int cmd, void *data, int, void *, int) {
    if (cmd == 1) ++pings;
    else {
        assert(cmd == 8 && !strcmp((char *)data, "SLUS_203.12"));
        sends |= 1 << (device[4] - '0');
    }
    return failed == cmd ? -5 : 0;
}
struct MmceSlotState { int present; };
struct MmceSupport {
    int modLoaded, gameIdTargetMask;
    MmceSlotState slots[MMCE_MODE_COUNT];
    int sendGameID(const char *, const char *, int, const char *);
    int gameIdSettle(int) { settleCalls++; settleMask = gameIdTargetMask; return 0; }
    static int settleCalls, settleMask;
};
int MmceSupport::settleCalls = 0, MmceSupport::settleMask = 0;
MmceSupport gMmceSupport;
int delayCalls = 0, lastDelayUs = 0;
volatile int gArtWorkerBusy;
int artHold, artHolds, artResumes;
bool cacheArtStartsHeld() { return artHold; }
void cacheHoldArtStarts() { artHold = 1; ++artHolds; }
void cacheResumeArtStarts() { artHold = 0; ++artResumes; }
int artBusyDelays = -1; // DelayThread calls until the cover read ends; -1 never
void DelayThread(int us);
const char *gNeutrinoArgs = "";
""" + function(neutrino, "static int neutrinoArgActiveValue(") + function(neutrino, "int sysNeutrinoCardArgs(") + r"""
const char *sysLastPathSeparator(const char *path) { return strrchr(path, '/'); }
int records;
int sysAddHistoryRecord(const char *) { ++records; return 1; }
""" + function(neutrino, "int sysNeutrinoWorkDir(") + function(support, "static int sbPathOnCard(") + function(support, "bool sbNeutrinoAddHistory(") + r"""
""" + function(settings, "void configReadMmceSlots(") + function(mmce, "int MmceSupport::sendGameID(") + function(mmce, "int mmceGameIdSettle(") + r"""
void check(config_set_t cfg, int target, int igr, int expected, int vmc = 0,
           const char *path = "mass0:/neutrino.elf", int failure = 0,
           const char *extra = "") {
    gMMCEIGRSlot = LITE_HAS_MMCE_TOOLS ? 3 : 0;
    gMMCEEnableGameID = loads = pings = sends = 0;
    failed = failure;
    [[maybe_unused]] auto *configOPL = &cfg;
""" + block + r"""
    if (!LITE_HAS_MMCE_TOOLS) target = igr = expected = 0;
    assert(gMMCEIGRSlot == igr && gMMCEEnableGameID == target && loads == !!target);
    MmceSupport m{loads && failed != 2, 0, {{0}, {0}}};
    int result = m.sendGameID("SLUS_203.12", path, vmc, extra);
    assert(m.gameIdTargetMask == expected && result == (expected ? -1 : 0));
    if (!target || failure == 2) assert(!pings);
    if (failure != 8) assert(sends == expected);
}

using u8 = unsigned char;
enum { sceMcTypePS2 = 2, MC_FORMATTED = 1, MC_WAIT = 0, MC_NOWAIT = 1 };
enum { sceMcFileAttrReadable = 1, sceMcFileAttrWriteable = 2, sceMcFileCreateFile = 0x200, sceMcResNoEntry = -4 };
// A fake libmc: each call queues one result, mcSync hands it back (or keeps it pending: syncRc 0).
enum Op { OP_NONE, OP_INFO, OP_OPEN, OP_READ, OP_SEEK, OP_WRITE, OP_CLOSE, OP_MKDIR };
int submit[2], syncRc[2], cardRc[2], syncs, slot, writes, folders, openError, readError, shortRead, closeError;
int pending, stallOp, refuseOp;
Op pendingOp;
clock_t fakeTicks;
clock_t fakeClock() { return fakeTicks; }
void DelayThread(int us) {
    delayCalls++; lastDelayUs = us; fakeTicks += (clock_t)us * (CLOCKS_PER_SEC / 1000) / 1000;
    if (artBusyDelays > 0 && --artBusyDelays == 0) gArtWorkerBusy = 0;
}
#define clock fakeClock
// Like libmc: a call is refused while an earlier one is still registered, until mcSync reaps it.
int queue(Op op, int result) {
    if (op == refuseOp) return -1;
    if (pendingOp != OP_NONE) return pendingOp;
    pendingOp = op;
    pending = result;
    return 0;
}
int mcGetInfo(int i, int, int *type, void *, int *format) {
    slot = i;
    *type = sceMcTypePS2; *format = MC_FORMATTED; // even stale outputs look good
    if (submit[i]) return submit[i];
    return queue(OP_INFO, cardRc[i]);
}
int mcSync(int, int *, int *result) {
    if (pendingOp == OP_NONE) return -1;
    if (pendingOp == OP_INFO) ++syncs;
    if (pendingOp == stallOp) return 0;
    const int rc = pendingOp == OP_INFO ? syncRc[slot] : 1;
    if (rc == 1) *result = pending;
    if (rc != 0) pendingOp = OP_NONE; // finished or refused: nothing registered any more
    return rc;
}
int mcOpen(int port, int, const char *path, int flags) {
    assert(port == slot && !strncmp(path, "/BADATA-SYSTEM/history", 22));
    if (flags & sceMcFileCreateFile) {
        assert(flags & sceMcFileAttrWriteable);
        ++writes;
        return queue(OP_OPEN, 2);
    }
    assert(flags == sceMcFileAttrReadable);
    return queue(OP_OPEN, openError ? openError : 1);
}
int mcRead(int, void *buf, int len) {
    memset(buf, 0, len);
    if (shortRead) memcpy(buf, "TEST_ID", 8);
    return queue(OP_READ, readError ? -5 : len - shortRead);
}
int diskShort, preserved;
int mcSeek(int, int, int whence) {
    assert(whence == SEEK_END);
    return queue(OP_SEEK, diskShort < 0 ? -5 : MAX_HISTORY_ENTRIES * sizeof(HistoryEntry) - diskShort);
}
int mcClose(int fd) { return queue(OP_CLOSE, fd == closeError ? -5 : 0); }
int mcWrite(int, const void *buf, int len) {
    if (shortRead) preserved = !memcmp(buf, "TEST_ID", 8);
    return queue(OP_WRITE, len);
}
const char *GetSystemDataPath() { return "BADATA-SYSTEM"; }
char GetSystemFolderLetter() { return 'A'; }
int CreateSystemDataFolder(int port, const char *dir, char) { assert(port == slot && !strcmp(dir, "/BADATA-SYSTEM")); ++folders; return 0; }
int AddOldHistoryFileRecord(int, const char *, const HistoryEntry *) { assert(false); return 0; }
int GetTimestamp() { return 1; }
constexpr int HISTORY_MC_WAIT_MS = 2000;
""" + function(history, "static int HistoryMcWait(") + function(history, "static int HistoryMcClose(") + r"""
""" + function(history, "static int LoadHistoryFile(") + function(history, "static int SaveHistoryFile(") + \
    function(history, "static int AddHistoryRecord(") + r"""
int main() {
    for (int mask = 0; mask <= 3; ++mask)
        check({mask, 1, 3 - mask}, mask, 3 - mask, mask);
    check({-99, -99, -99}, 0, 3, 0);
    check({1, -99, 0}, 3, 0, 3); // legacy On
    check({-1, 1, 4}, 0, 0, 0);
    check({4, 1, -1}, 0, 0, 0);
    check({3, 1, 2}, 3, 2, 2, 1);
    check({1, 1, 1}, 1, 1, 1, 0, "mc0:/neutrino.elf");
    check({1, 1, 1}, 1, 1, 1, 0, "mmce0:/neutrino.elf");
    for (int failure : {1, 2, 8}) check({1, 1, 1}, 1, 1, 0, 0, nullptr, failure);
    const char *elf = "mass0:/neutrino.elf";
    // A card can switch on the history write even if the direct send is suppressed.
    gNeutrinoArgs = "-mc1=mmce0:/VMC/a.bin";
    sbNeutrinoAddHistory("SLUS_203.12", elf, nullptr);
    sbNeutrinoAddHistory("SLUS_203.12", elf, "-mc1=mc0:/b.bin");
    gNeutrinoArgs = "";
    sbNeutrinoAddHistory("SLUS_203.12", elf, "-cwd=mc:/files");
    sbNeutrinoAddHistory("SLUS_203.12", "mmce1:/neutrino.elf", "");
    assert(records == 4);
    sbNeutrinoAddHistory("SLUS_203.12", elf, "$-mc1=mc0:/b.bin --b -mc0=mmce1:/a.bin");
    gNeutrinoArgs = "-mc0=mc1:/a.bin";
    sbNeutrinoAddHistory("SLUS_203.12", elf, "-mc0=mass0:/a.bin");
    sbNeutrinoAddHistory("SLUS_203.12", elf, "-mc0=pfs0:/a.bin");
    assert(records == 7);
    gNeutrinoArgs = "";
    gAutoLaunchBDMGame = 0;
    gMMCEEnableGameID = MMCE_GAMEID_SLOT0;
    warnings = 0;
    assert(sbNeutrinoAddHistory("SLUS_203.12", "mc0:/neutrino.elf", "") && warnings == 1);
    assert(sbNeutrinoAddHistory("SLUS_203.12", "mc1:/neutrino.elf", "") && warnings == 1);
    assert(sbNeutrinoAddHistory("SLUS_203.12", "mmce0:/neutrino.elf", "") && warnings == 1);
    gMMCEEnableGameID = MMCE_GAMEID_OFF;
    assert(sbNeutrinoAddHistory("SLUS_203.12", "mc0:/neutrino.elf", "") && warnings == 1);
    assert(records == 11);
    gAutoLaunchBDMGame = 1;
    gNeutrinoArgs = "-mc0=mass0:/a.bin -cwd=mc1:/files";
    check({3, 1, 1}, 3, 1, 2, 0, elf);
    check({3, 1, 1}, 3, 1, 2, 0, elf, 0, "-cwd=mass0:/");
    check({3, 1, 1}, 3, 1, 3, 0, nullptr, 0, nullptr); // native ignores Neutrino args
    gNeutrinoArgs = "$-mc0=off --b -mc1=tail";
    check({3, 1, 1}, 3, 1, 3, 0, elf, 0, "-elf=foo-mc0=bar --b -cwd=mc0:/");
    check({3, 1, 1}, 3, 1, 1, 0, elf, 0, "-mc1=mass0:/b.bin");
    check({3, 1, 1}, 3, 1, 0, 1, elf, 0, "-mc1=mass0:/b.bin");
    check({3, 1, 1}, 3, 1, 3, 0, "mc1:/neutrino.elf", 0, "-cwd=mc0:/");
    check({1, 1, 1}, 1, 1, 1, 0, elf, 0, "-cwd=mmce0:/files");
    check({3, 1, 1}, 3, 1, 1, 0, elf, 0, "-mc1=mmce0:/VMC/file.bin");
    check({3, 1, 1}, 3, 1, 2, 0, elf, 0, "-mc0=mmce1:/VMC/file.bin");
    check({3, 1, 1}, 3, 1, 2, 0, elf, 0, "-mc0=mc1:/VMC/file.bin");
    gNeutrinoArgs = "-mc1=mmce0:/VMC/file.bin";
    check({3, 1, 1}, 3, 1, 1, 0, elf, 0, "-mc1=mass0:/VMC/file.bin");
    // Stale cached presence on a removed card must not trigger a 2.5 s history sleep or settle poll.
    gMmceSupport.modLoaded = 1;
    gMmceSupport.gameIdTargetMask = 0;
    gMmceSupport.slots[0].present = 1;
    gMmceSupport.slots[1].present = 0;
    failed = 1;
    delayCalls = lastDelayUs = MmceSupport::settleCalls = MmceSupport::settleMask = 0;
    assert(mmceGameIdSettle(5000, true) == 0);
    assert(delayCalls == 0 && gMmceSupport.gameIdTargetMask == 0 && MmceSupport::settleMask == 0);
    // A live card answering 0x1 after a history write IS waited on and settled.
    failed = 0;
    gMmceSupport.slots[0].present = 0;
    assert(mmceGameIdSettle(5000, true) == 0);
    assert(delayCalls == 1 && lastDelayUs == 2500 * 1000 && MmceSupport::settleMask == 3);
    // A cover read holding fileXio: no devctl probe behind it. Wait it out briefly, else watch by time.
    gMmceSupport.gameIdTargetMask = 0;
    gArtWorkerBusy = 1; artBusyDelays = -1;
    delayCalls = lastDelayUs = pings = MmceSupport::settleCalls = 0;
    artHolds = artResumes = 0;
    assert(mmceGameIdSettle(5000, true) == -1); // unconfirmed: the caller warns
    assert(pings == 0 && gMmceSupport.gameIdTargetMask == 0 && MmceSupport::settleCalls == 0);
    assert(delayCalls == 51 && lastDelayUs == 7500 * 1000);
    // New cover starts are held for the whole settle, then put back as found.
    assert(artHolds == 1 && artResumes == 1 && !artHold);
    gArtWorkerBusy = 1; artBusyDelays = 3; // the read ends inside the 500 ms grace
    delayCalls = lastDelayUs = pings = 0;
    assert(mmceGameIdSettle(5000, true) == 0);
    assert(pings == 2 && delayCalls == 4 && lastDelayUs == 2500 * 1000 && MmceSupport::settleMask == 3);
    gArtWorkerBusy = 0; artBusyDelays = -1;
    artHold = 1; artHolds = artResumes = 0; // a launch that already holds keeps its hold
    assert(mmceGameIdSettle(5000, false) == 0 && artHolds == 1 && artResumes == 0 && artHold);
    artHold = 0;
    failed = 0;
    const char *id = "SLUS_203.12";
    syncRc[0] = syncRc[1] = 1;
    cardRc[0] = -1;
    assert(AddHistoryRecord(id) == 0 && slot == 0 && writes == 1);
    submit[0] = -1; syncs = 0;
    assert(AddHistoryRecord(id) == 0 && slot == 1 && syncs == 1);
    submit[0] = 0; syncRc[0] = -1; cardRc[1] = -2;
    assert(AddHistoryRecord(id) < 0 && writes == 2);
    syncRc[0] = 1; cardRc[0] = -3;
    assert(AddHistoryRecord(id) < 0 && writes == 2);
    cardRc[0] = 0; readError = 1;
    assert(AddHistoryRecord(id) == -EIO && writes == 2);
    readError = 0; shortRead = 1; closeError = 1;
    assert(AddHistoryRecord(id) == -EIO && writes == 2);
    closeError = 0;
    assert(AddHistoryRecord(id) == -EIO && writes == 2); // full size, short transfer
    diskShort = -1;
    assert(AddHistoryRecord(id) == -EIO && writes == 2); // size unknown
    diskShort = 1;
    assert(AddHistoryRecord(id) == 0 && writes == 3 && folders == 0 && preserved);
    shortRead = 0; openError = -5;
    assert(AddHistoryRecord(id) == -EIO && writes == 3 && folders == 0);
    openError = sceMcResNoEntry;
    assert(AddHistoryRecord(id) == 0 && writes == 4 && folders == 1);
    openError = 0; closeError = 1;
    assert(AddHistoryRecord(id) == -EIO && writes == 4);
    closeError = 2;
    assert(AddHistoryRecord(id) == -EIO && writes == 5);
    closeError = 0; syncRc[0] = 0; fakeTicks = 0;
    assert(AddHistoryRecord(id) == -ETIMEDOUT && writes == 5 && fakeTicks >= 2000 * (CLOCKS_PER_SEC / 1000));
    // Every card call is bounded: a stall at any step ends the record, never the launch, and
    // nothing is written after a stalled open, read or close of the old file.
    syncRc[0] = 1;
    int late;
    assert(mcSync(MC_NOWAIT, nullptr, &late) == 1); // reap the timed-out mcGetInfo
    for (int op : {OP_OPEN, OP_READ, OP_WRITE, OP_CLOSE}) {
        stallOp = op; fakeTicks = 0;
        const int before = writes;
        assert(AddHistoryRecord(id) == -ETIMEDOUT && fakeTicks >= 2000 * (CLOCKS_PER_SEC / 1000));
        assert(writes == before + (op == OP_WRITE));
        // The timed-out call stays registered: the next record is refused, never queued over it.
        assert(pendingOp == op && AddHistoryRecord(id) == -1 && writes == before + (op == OP_WRITE));
        stallOp = 0; // the late reply arrives, but until mcSync reaps it the call is still registered
        int type, format;
        assert(mcGetInfo(0, 0, &type, nullptr, &format) == op && pendingOp == op);
        assert(mcSync(MC_NOWAIT, nullptr, &late) == 1 && pendingOp == OP_NONE);
        assert(AddHistoryRecord(id) == 0); // reaped: the card takes calls again
    }
    // libmc refusing a call (another one still in flight) is an error, not a wait.
    for (int op : {OP_OPEN, OP_READ, OP_WRITE}) {
        refuseOp = op; fakeTicks = 0;
        assert(AddHistoryRecord(id) == -EBUSY && fakeTicks == 0);
    }
    refuseOp = 0;
    assert(AddHistoryRecord(id) == 0);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / "check.cpp"
    exe = src.with_suffix(".exe")
    src.write_text("#include <initializer_list>\n" + program, encoding="utf-8")
    for enabled in (0, 1):
        subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                        f"-DLITE_HAS_MMCE_TOOLS={enabled}", "-I", str(root), str(src), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
print("PASS: MMCE autolaunch targets, driver and send failures, protected slots, and history I/O")
