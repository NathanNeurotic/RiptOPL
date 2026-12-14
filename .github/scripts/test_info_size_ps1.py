"""Info-screen #Size for PS1 rows and for rows reached by moving on the info page (original #1057).

Compiles sbResolvePs1Size and cueGameSizeMB from the production sources against a temporary PS1
root, then checks that info-page moves re-request details, APA sizes are read on the
selected partition, and the stat permission belongs to one thread.
"""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]


def read(path):
    return (root / path).read_text(encoding="utf-8")


def function(source, signature):
    start = source.index(signature)
    depth = 0
    for index in range(source.index("{", start), len(source)):
        depth += {"{": 1, "}": -1}.get(source[index], 0)
        if depth == 0:
            return source[start:index + 1]
    raise AssertionError(signature)


cue = read("src/sources/cuesupport.cpp")
base = read("src/sources/supportbase.cpp")
program = r'''
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#define lseek64 lseek
typedef long long s64;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef unsigned char u8;
enum { CUE_IMAGE_NONE, CUE_IMAGE_CUE, CUE_IMAGE_EXE, CUE_IMAGE_BIN, CUE_IMAGE_PENDING };
#define FIO_S_IFREG 0x2000
#define FIO_S_IFDIR 0x1000
struct iox_dirent_t {
    struct { u32 mode, size, hisize; } stat;
    char name[256];
};
static int udpfsPos, udpfsClose, udpfsError;
static bool udpfsUnknownMode, failCueStat, failBinStat;
static int testStat(const char *path, struct stat *st) {
    assert(strncmp(path, "mass0:", 6) != 0);
    if ((failBinStat && strstr(path, "Track 1")) || (failCueStat && strstr(path, "Spyro.cue")) || (udpfsUnknownMode && !strncmp(path, "udpfs:", 6))) {
        errno = EIO;
        return -1;
    }
    return stat(path, st);
}
#define stat(...) testStat(__VA_ARGS__)
static int fileXioDopen(const char *path) {
    assert(!strcmp(path, "udpfs:/EMBER/games/Spyro") || !strcmp(path, "mass0:/EMBER/games/Spyro")); udpfsPos = 0; return 7;
}
static int fileXioDread(int fd, iox_dirent_t *entry) {
    assert(fd == 7);
    if (udpfsError && udpfsPos == 1) return -5;
    int i = udpfsPos++;
    if (i == 4) return 0;
    memset(entry, 0, sizeof(*entry));
    snprintf(entry->name, sizeof(entry->name), "%s",
        i == 0 ? "Track 1.bin" : i == 1 ? "Track 2.BIN" : i == 2 ? "extra.bin" : "Spyro.cue");
    entry->stat.mode = i == 2 ? FIO_S_IFDIR : FIO_S_IFREG;
    if ((udpfsUnknownMode && i == 3) || (failBinStat && i == 0)) entry->stat.mode = 0;
    entry->stat.size = (i == 0 ? 4u : i == 1 ? 1u : 9u) << 20;
    entry->stat.hisize = i == 0 ? 1 : 0;
    return 1;
}
static int fileXioDclose(int fd) { assert(fd == 7); ++udpfsClose; return 0; }
#define POPS_FOLDER "POPS"
#define EMBER_FOLDER_DEFAULT "EMBER"
#define EMBER_GAMES_FOLDER "games"
#define CUE_ROW_EXTENSION ".CUE"
#define CONFIG_ITEM_SIZE "#Size"
#define CONFIG_ITEM_FORMAT "#Format"
typedef struct { char name[161], startup[13], extension[8]; u32 sizeMB; u8 vcdFolder, media; } base_game_info_t;
typedef struct { int size; const char *format; } config_set_t;
static int gate = 1;
static struct { int configStatSizeEnabled() { return gate; } } gSupportBase;
static void configSetInt(config_set_t *c, const char *, int v) { c->size = v; }
static void configSetStr(config_set_t *c, const char *, const char *v) { c->format = v; }
static int vcdBuildGamePath(const char *root, const char *name, int folder, const char *ext, char *out, int size) {
    if (folder < 0 || folder > 10) return 0;
    char dir[6] = "POPS";
    if (folder) dir[4] = (char)('0' + folder - 1);
    int n = snprintf(out, size, "%s%s/%s%s", root, dir, name, ext);
    return n >= 0 && n < size;
}
static int cueIsCueEntry(const base_game_info_t *g) { return g && !strcasecmp(g->extension, CUE_ROW_EXTENSION); }
''' + re.search(r'static const char \*const cueDiscExts\[\] = \{[^}]*\};', cue).group(0) + "\n" \
    + "\n".join(function(cue, s) for s in ("static char cueSep(", "static const char *cueEmberFolder(",
                                            "static void cueBuildGamesDir(", "static int cueNameIsDiscImage(",
                                            "const char *cueImageFormat(u8", "const char *cueImageFormat(const base_game_info_t",
                                            "unsigned int cueGameSizeMB(")) \
    + "\n" + function(base, "static int sbFileSizeMB(") + "\n" + function(base, "void sbResolvePs1Size(") + r'''
int main(int argc, char **argv) {
    char rootDir[512];
    snprintf(rootDir, sizeof(rootDir), "%s/", argv[1]);
    config_set_t c = {-1, NULL};
    base_game_info_t vcd = {"Crash", "Crash", ".VCD", 0, 3, 0};
    base_game_info_t ember = {"Spyro", "Spyro", ".CUE", 0, 0, CUE_IMAGE_PENDING};
    base_game_info_t iso = {"Gt", "Gt", ".iso", 0, 0, 0};
    gate = 0; sbResolvePs1Size(&vcd, rootDir, &c); assert(c.size == -1 && vcd.sizeMB == 0); /* scroll path: no IO */
    gate = 1; sbResolvePs1Size(&vcd, rootDir, &c); assert(c.size == 3 && vcd.sizeMB == 3);
    /* UDPFS supplies 64-bit sizes in DREAD; a failed scan must not publish a partial total. */
    u8 image = CUE_IMAGE_PENDING;
    bool measured;
    assert(cueGameSizeMB("udpfs:/", "Spyro", image, measured) == 4101 && measured && udpfsClose == 1 && image == CUE_IMAGE_CUE);
    udpfsError = 1;
    image = CUE_IMAGE_PENDING;
    assert(cueGameSizeMB("udpfs:/", "Spyro", image, measured) == 0 && !measured && udpfsClose == 2 && image == CUE_IMAGE_PENDING);
    udpfsError = 0; udpfsUnknownMode = true;
    assert(cueGameSizeMB("udpfs:/", "Spyro", image, measured) == 4101 && measured && udpfsClose == 3 && image == CUE_IMAGE_PENDING);
    udpfsUnknownMode = false;
    assert(cueGameSizeMB("mass0:/", "Spyro", image, measured) == 4101 && measured && udpfsClose == 4 && image == CUE_IMAGE_CUE);
    image = CUE_IMAGE_PENDING;
    failBinStat = true;
    assert(cueGameSizeMB("udpfs:/", "Spyro", image, measured) == 0 && !measured && image == CUE_IMAGE_CUE);
    image = CUE_IMAGE_PENDING;
    assert(cueGameSizeMB(rootDir, "Spyro", image, measured) == 0 && !measured && image == CUE_IMAGE_CUE);
    failBinStat = false;
    /* An uncertain alternate format must neither discard a complete BIN size nor replace the format. */
    failCueStat = true;
    sbResolvePs1Size(&ember, rootDir, &c);
    assert(ember.sizeMB == 5 && ember.media == CUE_IMAGE_PENDING && c.format == NULL);
    failCueStat = false;
    image = CUE_IMAGE_PENDING;
    assert(cueGameSizeMB(rootDir, "ExeOnly", image, measured) == 0 && measured && image == CUE_IMAGE_EXE);
    /* Ember: every top-level .bin track counts; the .cue, other files and sub-folders do not. */
    c.size = -1; sbResolvePs1Size(&ember, rootDir, &c); assert(c.size == 5 && ember.sizeMB == 5);
    assert(ember.media == CUE_IMAGE_CUE && c.format != NULL && !strcmp(c.format, "CUE"));
    c.size = -1; sbResolvePs1Size(&iso, rootDir, &c); assert(c.size == -1);   /* not a PS1 row */
    c.size = -1; sbResolvePs1Size(&vcd, rootDir, &c); assert(c.size == -1);   /* cached: no restat */
    base_game_info_t missing = {"Gone", "Gone", ".CUE", 0, 0, CUE_IMAGE_PENDING};
    c.size = -1; sbResolvePs1Size(&missing, rootDir, &c); assert(c.size == 0);
    assert(argc == 2 && argv[1][0]);
    puts("PASS: PS1 #Size resolves the VCD and the Ember tracks under the PS1 root, only on the info path");
}
'''
with tempfile.TemporaryDirectory(prefix="info-size-") as tmp:
    tmp = Path(tmp)
    lib = tmp / "lib"
    (lib / "POPS2").mkdir(parents=True)
    (lib / "POPS2" / "Crash.VCD").write_bytes(b"\0" * (3 << 20))
    exe_only = lib / "EMBER" / "games" / "ExeOnly"
    exe_only.mkdir(parents=True)
    (exe_only / "Demo.exe").write_bytes(b"fixture")
    game = lib / "EMBER" / "games" / "Spyro"
    (game / "extra").mkdir(parents=True)
    (game / "Spyro (Track 1).bin").write_bytes(b"\0" * (4 << 20))
    (game / "Spyro (Track 2).BIN").write_bytes(b"\0" * (1 << 20))
    (game / "Spyro.cue").write_bytes(b"\0" * (2 << 20))
    (game / "extra" / "x.bin").write_bytes(b"\0" * (2 << 20))
    src, exe = tmp / "t.cpp", tmp / "t"
    src.write_text(program, encoding="utf-8")
    subprocess.run(["c++", "-std=gnu++17", "-Wall", "-Werror", str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe), str(lib)], check=True)

info = function(read("src/ui/menusys.cpp"), "void menuHandleInputInfo()")
for move in ("menuPrevV()", "menuNextV()", "menuListPage(-1)", "menuListPage(1)", "menuFirstPage()", "menuLastPage()"):
    assert re.search(re.escape(move) + r";\s*menuRequestInfoSize\(\);", info), move
request = function(read("src/ui/menusys.cpp"), "static void menuQueueInfoSize(")
assert "isFolder" in request and "LIB_VIEW_PS1" in request, "row eligibility lives in menuRequestInfoSize"
assert "LIB_VIEW_PS1" not in function(read("src/ui/menuitems.cpp"), "void itemExecSquare("), "PS1 rows are sized now"

for path in ("src/sources/bdmsupport.cpp", "src/sources/mmcesupport.cpp", "src/sources/ethsupport.cpp",
             "src/sources/udpfssupport.cpp"):
    assert re.search(r"Source::config\([^)]*\)\s*\{.*?ps1Size\(itemList, game, config\);", read(path), re.S), path
assert "gsOf(o)->ps1Size(o, &game, config)" in read("src/sources/favsupport.cpp")

hdd = read("src/sources/hddsupport.cpp")
assert "g->sizeMB = vcds[i].sizeMB;" in hdd
scan = hdd[hdd.index('int n = cueScanDir("pfs1:/", &cues);'):]
assert scan.index("cueGameSizeMB") > scan.index('fileXioUmount("pfs1:")'), "the Ember scan does not measure every row"
assert "vcdScanOpenDir(dirPath, outList, 1)" in function(read("src/sources/vcdsupport.cpp"), "int vcdScanDirRoot(")
resolve = function(hdd, "static u32 hddVcdResolveSize(")
assert "sbConfigStatSizeEnabled()" in resolve
assert "hddIsPopsPartitionGame(part)" in resolve
assert 'cueGameSizeMB(root, name, image, measured)' in resolve
assert 'ps1SizeKnown' in resolve and 'if (measured)' in resolve
assert re.search(r'if \(fileXioMount\([^\n]+!= 0\)\s*return sizeMB;', resolve), "a format retry must preserve measured size"
assert re.search(r'if \(!liveHome\) \{.*?fileXioUmount\("pfs1:"\);\s*if \(fileXioMount\(', resolve, re.S)
assert resolve.count("host::ui().lock()") == 2, "snapshot and write back under the UI lock"

gate = function(base, "int SupportBase::configStatSizeEnabled(")
assert "GetThreadId()" in gate
assert "GetThreadId()" in function(base, "void SupportBase::setConfigStatSize(")
print("PASS: info-page moves re-request details; APA Ember details are on demand; the gate is per thread")


# Exercise the production Info worker with a counting source and a replaceable UI config.
# No HDD is needed to prove that an existing CFG is not reopened for a size-only request.
worker_program = r'''
#include <assert.h>
#include <stddef.h>
#include <initializer_list>
#include <string.h>
#include <stdio.h>
#define CONFIG_ITEM_SIZE "#Size"
#define CONFIG_ITEM_FORMAT "#Format"
#define CONFIG_ITEM_PS1_CFG_ID "#Ps1CfgId"
#define VCD_ID_MAX 16
enum { PS1_ROW_VCD, PS1_ROW_CUE };
enum { LIB_VIEW_PS1 = 1 };
enum { BDM_MODE = 0, BDM_MODE_LAST = 7, ETH_MODE = 8, HDD_MODE = 9, MMCE_MODE = 10, UDPFS_MODE = 11, MMCE_MODE1 = 12, FAV_MODE = 13 };
struct config_set_t {
    int size; int savedSetting;
    const char *serial = "";
    const char *format = nullptr;
    int uid = 0;
    bool dirty = false;
    bool modified() const { return dirty; }
    void refreshUid() { ++uid; }
};
enum { CUE_IMAGE_CUE = 1, CUE_IMAGE_PENDING = 4 };
struct base_game_info_t { unsigned int sizeMB; const char *name = "Game"; int media = 0; };
struct item_list_t { int mode; int view; int delay = 0; };
static item_list_t ata = {1, LIB_VIEW_PS1}, other = {FAV_MODE, LIB_VIEW_PS1}, ps2 = {1, 0};
static item_list_t *itemConfigList;
static int itemConfigId, menuSemaId;
static unsigned int itemConfigGeneration;
static unsigned int itemConfigSerialRefreshGeneration;
static unsigned int itemConfigRetryFrame;
static int guiFrameId, guiInactiveFrames, actionStatus;
static bool itemConfigWorkerPending;
static config_set_t *itemConfig;
static bool itemConfigBorrowed;
static bool wanted, bgmAllowed, statEnabled, replaceDuringSize, inconclusiveRead;
static int fullReads, sizeReads, sleeps;
static base_game_info_t row;
namespace raii { struct SemaLock { explicit SemaLock(int) {} }; }
static bool menuInfoSizeStillWanted(item_list_t *, int, unsigned int) { return wanted; }
static int libListRowView(item_list_t *list, int) { return list->view; }
static bool isMmceMode(int mode) { return mode == MMCE_MODE || mode == MMCE_MODE1; }
[[maybe_unused]] static bool bgmDiscretionaryIoAllowed() { return bgmAllowed; }
static bool borrowOnDelay;
[[maybe_unused]] static void DelayThread(int) {
    ++sleeps;
    if (borrowOnDelay) { itemConfigBorrowed = true; bgmAllowed = true; }
    else wanted = false;
}
static bool configGetInt(config_set_t *c, const char *, int *value) { *value = c->size; return c->size != 0; }
static int configSetInt(config_set_t *c, const char *, int size) { c->size = size; return 1; }
static int configGetStr(config_set_t *c, const char *key, const char **out) {
    *out = !strcmp(key, CONFIG_ITEM_FORMAT) ? c->format : c->serial;
    return *out != NULL;
}
static int configSetStr(config_set_t *c, const char *, const char *value) { c->format = value; return 1; }
static const char *currentId = "";
static int ps1RowIdCached(const char *, int, char *out, int size, const char *) {
    snprintf(out, size, "%s", currentId);
    return *out != '\0';
}
static config_set_t *configAlloc(int, void *, void *) { return new config_set_t{0, 0}; }
static void configFree(config_set_t *c) { delete c; }
static void sbSetConfigStatSize(int enabled) { statEnabled = enabled; }
static int focusRequests, serialRequests;
static void cacheUpdateSelectedFocus(item_list_t *, const char *, int) { ++focusRequests; }
struct Source {
    const char *startup(item_list_t *, int) { return row.name; }
    int ps1ArtId(item_list_t *, int, const char *, char *, int, bool request, bool idOnly, bool selected) {
        assert(request && idOnly && selected && focusRequests == serialRequests + 1);
        ++serialRequests;
        return 0;
    }
    void *game(item_list_t *, int) { return &row; }
    int ps1RowKind(item_list_t *, int, int *ember) { *ember = row.media != 0; return 1; }
    const char *rowPrefix(item_list_t *, int) { return "mass0:/"; }
    const char *ps1IdRoot(item_list_t *list, int id, char *, int) { return rowPrefix(list, id); }
    void ps1Size(item_list_t *, base_game_info_t *g, config_set_t *c) {
        assert(statEnabled);
        if (g->media == CUE_IMAGE_PENDING) { ++sizeReads; g->media = CUE_IMAGE_CUE; c->format = "CUE"; }
        else if (!g->sizeMB) { ++sizeReads; g->sizeMB = 123; c->size = 123; c->format = "CUE"; }
        if (replaceDuringSize) ++itemConfigGeneration;
    }
    config_set_t *config(item_list_t *, int) {
        assert(statEnabled); ++fullReads;
        return new config_set_t{456, 99, inconclusiveRead ? nullptr : currentId};
    }
};
static Source source;
static Source *gsOf(item_list_t *) { return &source; }
struct Submenu { struct { int id, isFolder; } item; };
struct Menu { void *userdata; Submenu *current; };
struct Selection { Menu *item; };
static Submenu selectedRow{{7, 0}};
static Menu selectedMenu{&ata, &selectedRow};
static Selection selection{&selectedMenu};
static Selection *selected_item = &selection;
static int infoSizeWorkerPending, infoSizeRequestId, queueCalls, queueFailure, lockDepth;
static unsigned int infoSizeRequestGeneration;
static item_list_t *infoSizeRequestList;
static bool infoScreen;
static bool guiScreenInInfo() { return infoScreen; }
static void WaitSema(int) { assert(lockDepth++ == 0); }
static void SignalSema(int) { assert(--lockDepth == 0); }
static void _menuLoadConfig() {}
static void _menuLoadConfigAsync() {}
enum { IO_CUSTOM_SIMPLEACTION, IO_OK = 0 };
static int serialRequestsAtQueue;
static int ioPutRequest(int, void *) { assert(lockDepth == 0); serialRequestsAtQueue = serialRequests; ++queueCalls; return queueFailure; }
''' + function(read("src/ui/menusys.cpp"), "static bool menuSerialConfigRefreshPending(") + "\n" \
    + function(read("src/ui/menusys.cpp"), "static bool menuSerialConfigReadSucceeded(") + "\n" \
    + function(read("src/ui/menusys.cpp"), "static void menuResolveInfoSizeRequest(") + "\n" \
    + function(read("src/ui/menusys.cpp"), "static void _menuResolveInfoSize(") + "\n" \
    + function(read("src/ui/menusys.cpp"), "static void menuQueueInfoSize(") + "\n" \
    + function(read("src/ui/menusys.cpp"), "void menuRequestInfoSize(") + "\n" \
    + function(read("src/ui/menusys.cpp"), "static bool menuResumeInfoSize(") + "\n" \
    + function(read("src/ui/menusys.cpp"), "void menuPs1IdResolved(") + "\n" \
    + function(read("src/ui/menusys.cpp"), "static config_set_t *menuBorrowItemConfig(") + "\n" \
    + function(read("src/ui/menusys.cpp"), "void menuReleaseConfig(") + "\n" \
    + function(read("src/ui/menusys.cpp"), "static void _menuRequestConfig(") + r'''
static void reset(item_list_t *list, int size) {
    delete itemConfig;
    itemConfig = new config_set_t{size, 42};
    itemConfigList = list; itemConfigId = 7; itemConfigGeneration = 1;
    itemConfigSerialRefreshGeneration = 0;
    itemConfigBorrowed = false;
    itemConfigRetryFrame = guiFrameId = 0;
    wanted = bgmAllowed = true; statEnabled = replaceDuringSize = inconclusiveRead = false;
    fullReads = sizeReads = sleeps = 0; row = {}; currentId = "";
    borrowOnDelay = false;
    infoSizeWorkerPending = 0; infoSizeRequestList = nullptr; infoSizeRequestId = -1;
}
int main() {
    reset(&ata, 128);
    infoScreen = true;
    WaitSema(menuSemaId);
    auto *borrowed = menuBorrowItemConfig();
    SignalSema(menuSemaId);
    currentId = "SLUS_012.34";
    menuPs1IdResolved("Game", PS1_ROW_VCD, currentId);
    assert(itemConfigBorrowed && queueCalls == 0);
    menuResolveInfoSizeRequest(&ata, 7, 1);
    assert(fullReads == 0 && itemConfig == borrowed && borrowed->savedSetting == 42);
    menuReleaseConfig(borrowed);
    assert(serialRequests == 1 && serialRequestsAtQueue == 1);
    assert(menuSerialConfigRefreshPending() && infoSizeWorkerPending && queueCalls == 1);
    _menuResolveInfoSize();
    assert(fullReads == 1 && !strcmp(itemConfig->serial, currentId));
    reset(&ata, 0);
    queueCalls = 0;
    bgmAllowed = false;
    menuRequestInfoSize();
    _menuResolveInfoSize();
    assert(sleeps == 0 && sizeReads == 1 && itemConfig->size == 123 && !infoSizeWorkerPending);
    reset(&ata, 0);
    queueCalls = 0;
    WaitSema(menuSemaId);
    borrowed = menuBorrowItemConfig();
    SignalSema(menuSemaId);
    menuRequestInfoSize();
    assert(queueCalls == 0 && !infoSizeWorkerPending && sizeReads == 0);
    menuReleaseConfig(borrowed);
    assert(queueCalls == 1 && infoSizeWorkerPending);
    _menuResolveInfoSize();
    assert(sizeReads == 1 && itemConfig->size == 123 && !infoSizeWorkerPending);
    // If release wins the race with a queued worker, reuse its queue slot.
    reset(&ata, 0);
    queueCalls = 0;
    menuRequestInfoSize();
    auto generation = infoSizeRequestGeneration;
    borrowed = menuBorrowItemConfig();
    menuReleaseConfig(borrowed);
    assert(queueCalls == 1 && infoSizeRequestGeneration != generation);
    _menuResolveInfoSize();
    assert(sizeReads == 1 && !infoSizeWorkerPending);
    // Leaving Info or changing rows must discard a deferred request.
    for (int leave = 0; leave < 2; ++leave) {
        reset(&ata, 0);
        infoScreen = true;
        queueCalls = 0;
        borrowed = menuBorrowItemConfig();
        menuRequestInfoSize();
        if (leave) infoScreen = false; else wanted = false;
        menuReleaseConfig(borrowed);
        assert(!infoSizeWorkerPending && !queueCalls && !infoSizeRequestList);
    }
    reset(&ata, 128);
    row.media = CUE_IMAGE_PENDING; row.sizeMB = 128;
    menuResolveInfoSizeRequest(&ata, 7, 1);
    assert(sizeReads == 1 && fullReads == 0 && itemConfig->size == 128 && !strcmp(itemConfig->format, "CUE"));
    menuResolveInfoSizeRequest(&ata, 7, 1);
    assert(sizeReads == 1);
    infoScreen = false;
    reset(&ata, 128);
    bgmAllowed = false;
    menuResolveInfoSizeRequest(&ata, 7, 1);
    assert(fullReads == 0 && sizeReads == 0 && sleeps == 0 && itemConfig->savedSetting == 42);
    reset(&ata, 0);
    auto *original = itemConfig;
    menuResolveInfoSizeRequest(&ata, 7, 1);
    assert(fullReads == 0 && sizeReads == 1 && itemConfig == original);
    assert(itemConfig->size == 123 && itemConfig->savedSetting == 42 && itemConfig->uid == 1 && !statEnabled);
    assert(itemConfig->format != NULL && !strcmp(itemConfig->format, "CUE"));
    reset(&ata, 128);
    currentId = "SLUS_012.34";
    menuResolveInfoSizeRequest(&ata, 7, 1);
    assert(fullReads == 1 && sizeReads == 0 && !strcmp(itemConfig->serial, currentId));
    reset(&ata, 0);
    itemConfig->serial = "SLUS_999.99";
    currentId = "SLUS_012.34";
    menuResolveInfoSizeRequest(&ata, 7, 1);
    assert(fullReads == 1 && sizeReads == 0 && !strcmp(itemConfig->serial, currentId));
    reset(&ata, 0);
    row.sizeMB = 321;
    menuResolveInfoSizeRequest(&ata, 7, 1);
    assert(fullReads == 0 && sizeReads == 0 && itemConfig->size == 321);
    reset(&ata, 0);
    replaceDuringSize = true;
    menuResolveInfoSizeRequest(&ata, 7, 1);
    assert(itemConfig->size == 0 && fullReads == 0 && !statEnabled);
    reset(&ata, 0);
    wanted = false;
    menuResolveInfoSizeRequest(&ata, 7, 1);
    assert(fullReads == 0 && sizeReads == 0);
    reset(&ata, 0);
    delete itemConfig; itemConfig = NULL;
    menuResolveInfoSizeRequest(&ata, 7, 1);
    assert(fullReads == 1 && sizeReads == 0 && itemConfig->size == 456);
    for (int mode : {BDM_MODE, BDM_MODE_LAST, ETH_MODE, HDD_MODE, MMCE_MODE, MMCE_MODE1, UDPFS_MODE}) {
        item_list_t device = {mode, LIB_VIEW_PS1};
        reset(&device, 0);
        menuResolveInfoSizeRequest(&device, 7, 1);
        assert(fullReads == 0 && sizeReads == 1 && itemConfig->size == 123);
    }
    reset(&other, 0);
    menuResolveInfoSizeRequest(&other, 7, 1);
    assert(fullReads == 1 && sizeReads == 0);
    reset(&ps2, 0);
    menuResolveInfoSizeRequest(&ps2, 7, 1);
    assert(fullReads == 1 && sizeReads == 0);
    reset(&ata, 128);
    currentId = "SLUS_012.34";
    infoScreen = false;
    menuPs1IdResolved("Game", PS1_ROW_VCD, currentId);
    assert(queueCalls == 0 && itemConfigSerialRefreshGeneration == itemConfigGeneration);
    // The serial arrived before settings opened. Closing without edits must
    // let the next browse request refresh the CFG without a second ID event.
    WaitSema(menuSemaId);
    borrowed = menuBorrowItemConfig();
    SignalSema(menuSemaId);
    _menuRequestConfig();
    assert(queueCalls == 0 && itemConfig == borrowed && !menuSerialConfigRefreshPending());
    menuReleaseConfig(borrowed);
    assert(menuSerialConfigRefreshPending());
    _menuRequestConfig();
    assert(queueCalls == 1 && itemConfig->savedSetting == 42 && itemConfigWorkerPending);
    _menuRequestConfig();
    assert(queueCalls == 1); // one worker for the same highlighted row
    queueCalls = 0;
    itemConfigWorkerPending = false;
    guiFrameId = 10; itemConfigRetryFrame = 11;
    _menuRequestConfig();
    assert(queueCalls == 0);
    guiFrameId = 11;
    _menuRequestConfig();
    assert(queueCalls == 1 && itemConfigWorkerPending);
    reset(&ata, 128);
    queueCalls = 0;
    itemConfigWorkerPending = false;
    currentId = "SLUS_012.34";
    infoScreen = true;
    menuPs1IdResolved("Other", PS1_ROW_VCD, currentId);
    menuPs1IdResolved("Game", PS1_ROW_CUE, currentId);
    menuPs1IdResolved("Game", PS1_ROW_VCD, "SLUS_999.99");
    assert(queueCalls == 0);
    itemConfig->dirty = true;
    menuPs1IdResolved("Game", PS1_ROW_VCD, currentId);
    assert(queueCalls == 0);
    itemConfig->dirty = false;
    itemConfig->serial = currentId;
    menuPs1IdResolved("Game", PS1_ROW_VCD, currentId);
    assert(queueCalls == 0);
    itemConfig->serial = "";
    menuPs1IdResolved("Game", PS1_ROW_VCD, currentId);
    assert(queueCalls == 1 && infoSizeWorkerPending && infoSizeRequestList == &ata && infoSizeRequestId == 7);
    menuPs1IdResolved("Game", PS1_ROW_VCD, currentId);
    assert(queueCalls == 1);
    inconclusiveRead = true;
    original = itemConfig;
    menuResolveInfoSizeRequest(&ata, 7, 1);
    assert(fullReads == 1 && itemConfig == original && itemConfig->savedSetting == 42 && itemConfigRetryFrame == 60);
    inconclusiveRead = false;
    guiFrameId = 60;
    menuResolveInfoSizeRequest(&ata, 7, 1);
    assert(fullReads == 2 && !strcmp(itemConfig->serial, currentId));
    delete itemConfig;
}
'''
with tempfile.TemporaryDirectory(prefix="info-worker-") as tmp:
    src, exe = Path(tmp) / "worker.cpp", Path(tmp) / "worker"
    src.write_text(worker_program, encoding="utf-8")
    subprocess.run(["c++", "-std=gnu++17", "-Wall", "-Werror", str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("PASS: PS1 Info worker reuses loaded CFG and cached HDD size; stale results cannot replace settings")

# Execute the APA resolver's row selection with same-named games on distinct partitions.
hdd_selection = r'''
#include <assert.h>
#include <stddef.h>
#include <string.h>
#define CONFIG_ITEM_SIZE "#Size"
#define CONFIG_ITEM_FORMAT "#Format"
typedef unsigned char u8;
enum { CUE_IMAGE_NONE };
struct item_list_t {};
struct base_game_info_t { const char *name; };
struct config_set_t { int size; };
static base_game_info_t games[] = {{"Same title"}, {"Same title"}};
static struct {
    base_game_info_t *vcdGames = games;
    int vcdGameCount = 2;
    int findVcdByName(const char *name) {
        for (int i = 0; i < vcdGameCount; ++i)
            if (!strcmp(name, vcdGames[i].name)) return i;
        return -1;
    }
} gHddSupport;
static bool sbConfigStatSizeEnabled() { return true; }
static struct HostUI { void lock() {} void unlock() {} } ui;
namespace host { static HostUI &ui() { return ::ui; } }
static int hddVcdResolveSize(int id, u8 *) { return 100 + id; }
static const char *cueImageFormat(u8) { return NULL; }
static void configSetInt(config_set_t *c, const char *, int size) { c->size = size; }
static void configSetStr(config_set_t *, const char *, const char *) {}
struct HddSource { void ps1Size(item_list_t *, base_game_info_t *, config_set_t *); };
''' + function(hdd, "void HddSource::ps1Size(") + r'''
int main() {
    HddSource source;
    config_set_t config{0};
    source.ps1Size(NULL, &games[1], &config);
    assert(config.size == 101);
    base_game_info_t favorite{"Same title"};
    source.ps1Size(NULL, &favorite, &config);
    assert(config.size == 100); // existing name-addressed favourite path
}
'''
with tempfile.TemporaryDirectory(prefix="apa-size-row-") as tmp:
    src, exe = Path(tmp) / "row.cpp", Path(tmp) / "row"
    src.write_text(hdd_selection, encoding="utf-8")
    subprocess.run(["c++", "-std=gnu++17", "-Wall", "-Werror", str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
assert 'strcmp(gHddSupport.vcdParts[id], part) == 0' in resolve
print("PASS: APA size resolves the exact selected row, not a same-name partition")
