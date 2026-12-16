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
assert bdm.index("sbNeutrinoAddHistory(") < bdm.index("mmceSendGameID(")
assert "if (!bdmDriverIsMx4sio(bdmCurrentDriver) || mmceModulesLoaded())" in bdm
mmce_history = mmce.index("sbNeutrinoAddHistory(mmceStartup, neutrinoPath, neutrinoExtraArgs, true);")
assert mmce.rindex("mmceSendGameID(", 0, mmce_history) < mmce_history < mmce.index("gMmceSupport.waitBeforeHandoff(slotRoot)", mmce_history) < mmce.index("host::app().deinitEx(", mmce_history)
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

#define LOG(...) ((void)0)
#define diagLog(...) ((void)0)
#define DEBUG_PRINTF(...) ((void)0)
#define _l(x) 0
namespace host { struct Ui { void warning(int,int) { assert(false); } }; Ui ui(){ return {}; } }
int gMMCEIGRSlot, gMMCEEnableGameID, loads, pings, sends, waits, failed;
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
int historySwitch, settles;
struct MmceSupport {
    int modLoaded, gameIdTargetMask, gameIdSwitchSeenMask;
    struct Slot { int present; } slots[2] = {};
    int sendGameID(const char *, const char *, int, const char *);
    int waitHistorySwitch(const char *device, const char *) {
        if (gameIdSwitchSeenMask & (1 << (device[4] - '0'))) return 0;
        ++waits;
        return historySwitch;
    }
    void settleDeviceFs(const char *) { assert(historySwitch); ++settles; }
};
MmceSupport gMmceSupport{};
int mmceModulesLoaded() { return gMmceSupport.modLoaded; }
const char *gNeutrinoArgs = "";
""" + function(neutrino, "static int neutrinoArgActiveValue(") + function(neutrino, "int sysNeutrinoCardArgs(") + r"""
const char *sysLastPathSeparator(const char *path) { return strrchr(path, '/'); }
int records;
int recordResult = 1;
int sysAddHistoryRecord(const char *) { ++records; return recordResult; }
void sbNeutrinoAddHistory(const char *, const char *, const char *, bool = false);
""" + function(neutrino, "int sysNeutrinoWorkDir(") + function(support, "static int sbPathOnCard(") + function(support, "void sbNeutrinoAddHistory(") + r"""
""" + function(settings, "void configReadMmceSlots(") + function(mmce, "int MmceSupport::sendGameID(") + r"""
void check(config_set_t cfg, int target, int igr, int expected, int vmc = 0,
           const char *path = "mass0:/neutrino.elf", int failure = 0,
           const char *extra = "", int cwdWait = 0) {
    gMMCEIGRSlot = LITE_HAS_MMCE_TOOLS ? 3 : 0;
    gMMCEEnableGameID = loads = pings = sends = waits = 0;
    failed = failure;
    [[maybe_unused]] auto *configOPL = &cfg;
""" + block + r"""
    if (!LITE_HAS_MMCE_TOOLS) target = igr = expected = 0;
    assert(gMMCEIGRSlot == igr && gMMCEEnableGameID == target && loads == !!target);
    MmceSupport m{loads && failed != 2, 0, 0};
    int result = m.sendGameID("SLUS_203.12", path, vmc, extra);
    assert(m.gameIdTargetMask == expected && result == (expected ? -1 : 0));
    if (!target || failure == 2) assert(!pings);
    if (failure != 8) assert(sends == expected);
    assert(waits == (expected && (cwdWait || (path && !strncmp(path, "mmce0:", 6)))));
}

using u8 = unsigned char;
enum { sceMcTypePS2 = 2, MC_FORMATTED = 1, MC_WAIT = 0, MC_NOWAIT = 1 };
int submit[2], syncRc[2], cardRc[2], syncs, slot, writes, folders, openError, readError, shortRead, closeError;
clock_t fakeTicks;
clock_t fakeClock() { return fakeTicks; }
void DelayThread(int us) { fakeTicks += (clock_t)us * (CLOCKS_PER_SEC / 1000) / 1000; }
#define clock fakeClock
int mcGetInfo(int i, int, int *type, void *, int *format) {
    slot = i;
    *type = sceMcTypePS2; *format = MC_FORMATTED; // even stale outputs look good
    return submit[i];
}
int mcSync(int, void *, int *result) { ++syncs; *result = cardRc[slot]; return syncRc[slot]; }
int fakeOpen(const char *path, int flags) {
    assert(path[2] == slot + '0');
    if (flags & O_TRUNC) { ++writes; return 2; }
    if (openError) { errno = openError; return -1; }
    return 1;
}
int fakeRead(int, void *buf, int len) {
    if (readError) return -1;
    memset(buf, 0, len);
    if (shortRead) memcpy(buf, "TEST_ID", 8);
    return len - shortRead;
}
int diskShort, preserved;
int fakeSeek(int, int, int whence) {
    assert(whence == SEEK_END);
    return diskShort < 0 ? -1 : MAX_HISTORY_ENTRIES * sizeof(HistoryEntry) - diskShort;
}
#define lseek fakeSeek
int fakeClose(int fd) { return fd == closeError ? -1 : 0; }
int fakeWrite(int, const void *buf, int len) {
    if (shortRead) preserved = !memcmp(buf, "TEST_ID", 8);
    return len;
}
#define open fakeOpen
#define read fakeRead
#define close fakeClose
#define write fakeWrite
const char *GetSystemDataPath() { return "BADATA-SYSTEM"; }
char GetSystemFolderLetter() { return 'A'; }
int CreateSystemDataFolder(const char *, char) { ++folders; return 0; }
void AddOldHistoryFileRecord(const char *, const HistoryEntry *) { assert(false); }
int GetTimestamp() { return 1; }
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
    check({1, 1, 1}, 1, 1, 0, 0, "mc0:/neutrino.elf");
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
    assert(records == 0);
    sbNeutrinoAddHistory("SLUS_203.12", elf, "$-mc1=mc0:/b.bin --b -mc0=mmce1:/a.bin");
    gNeutrinoArgs = "-mc0=mc1:/a.bin";
    sbNeutrinoAddHistory("SLUS_203.12", elf, "-mc0=mass0:/a.bin");
    sbNeutrinoAddHistory("SLUS_203.12", elf, "-mc0=pfs0:/a.bin");
    assert(records == 3);
    // With the MMCE transport resident, MMCE filesystem paths are safe to
    // use after waiting for the card, unlike physical mcN: paths.
    gNeutrinoArgs = "";
    gMmceSupport.modLoaded = 1;
    gMmceSupport.gameIdSwitchSeenMask = 3; // stale launch state
    gMMCEEnableGameID = 0;
    failed = pings = waits = settles = 0;
    historySwitch = 1;
    sbNeutrinoAddHistory("SLUS_203.12", "mmce1:/neutrino.elf", "");
    assert(records == 4 && pings == 2 && waits == 2 && settles == 2);
    assert(gMmceSupport.gameIdSwitchSeenMask == 0);
    sbNeutrinoAddHistory("SLUS_203.12", elf, "-mc1=mmce0:/VMC/a.bin");
    assert(records == 5 && waits == 4 && settles == 4);
    sbNeutrinoAddHistory("SLUS_203.12", elf, "-cwd=mc0:/files");
    sbNeutrinoAddHistory("SLUS_203.12", "mc1:/neutrino.elf", "");
    assert(records == 5 && waits == 4);
    gMmceSupport.gameIdSwitchSeenMask = 1; // explicit switch already settled on slot 0
    sbNeutrinoAddHistory("SLUS_203.12", elf, "", true);
    assert(records == 6 && waits == 5 && settles == 5);
    recordResult = 0;
    sbNeutrinoAddHistory("SLUS_203.12", elf, "");
    assert(records == 7 && waits == 5 && settles == 5);
    recordResult = 1;
    failed = 1; // no responding card: no wait, unless it was already present
    gMmceSupport.slots[1].present = 1;
    sbNeutrinoAddHistory("SLUS_203.12", elf, "");
    assert(records == 8 && waits == 6 && settles == 6);
    gMmceSupport = {};
    failed = historySwitch = 0;
    gNeutrinoArgs = "-mc0=mass0:/a.bin -cwd=mc1:/files";
    check({3, 1, 1}, 3, 1, 0, 0, elf);
    check({3, 1, 1}, 3, 1, 2, 0, elf, 0, "-cwd=mass0:/");
    check({3, 1, 1}, 3, 1, 3, 0, nullptr, 0, nullptr); // native ignores Neutrino args
    gNeutrinoArgs = "$-mc0=off --b -mc1=tail";
    check({3, 1, 1}, 3, 1, 3, 0, elf, 0, "-elf=foo-mc0=bar --b -cwd=mc0:/");
    check({3, 1, 1}, 3, 1, 1, 0, elf, 0, "-mc1=mass0:/b.bin");
    check({3, 1, 1}, 3, 1, 0, 1, elf, 0, "-mc1=mass0:/b.bin");
    check({3, 1, 1}, 3, 1, 0, 0, "mc1:/neutrino.elf", 0, "-cwd=mc0:/");
    check({1, 1, 1}, 1, 1, 1, 0, elf, 0, "-cwd=mmce0:/files", 1);
    check({3, 1, 1}, 3, 1, 1, 0, elf, 0, "-mc1=mmce0:/VMC/file.bin", 1);
    check({3, 1, 1}, 3, 1, 2, 0, elf, 0, "-mc0=mmce1:/VMC/file.bin", 1);
    check({3, 1, 1}, 3, 1, 0, 0, elf, 0, "-mc0=mc1:/VMC/file.bin");
    gNeutrinoArgs = "-mc1=mmce0:/VMC/file.bin";
    check({3, 1, 1}, 3, 1, 1, 0, elf, 0, "-mc1=mass0:/VMC/file.bin");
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
    shortRead = 0; openError = EIO;
    assert(AddHistoryRecord(id) == -EIO && writes == 3 && folders == 0);
    openError = ENOENT;
    assert(AddHistoryRecord(id) == 0 && writes == 4 && folders == 1);
    openError = 0; closeError = 1;
    assert(AddHistoryRecord(id) == -EIO && writes == 4);
    closeError = 2;
    assert(AddHistoryRecord(id) == -EIO && writes == 5);
    closeError = 0; syncRc[0] = 0; fakeTicks = 0;
    assert(AddHistoryRecord(id) == -ETIMEDOUT && writes == 5 && fakeTicks >= 2000 * (CLOCKS_PER_SEC / 1000));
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
