"""A BDM page whose first PS2 scan fails must not rescan on every idle poll -- and must say why.

sbReadList (src/sources/supportbase.c) keeps the old list and leaves bdmULSizePrev at -2 ("never scanned")
when neither CD nor DVD opens and there is no ul.cfg. bdmNeedsUpdate used to treat a published page
still at -2 as needing a scan on EVERY poll (the #186 rescue), and menuUpdateHook polls each BDM page
about every 2 s of idle. So a device whose folders would not open rescanned forever, and every pass
also rebuilt APPS and Favourites (menuDeferredUpdate) -- every L3 on every page waited behind it
(FifthFox, USB and MX4SIO). Upstream never had the rescue: "no change" returns 0.

This compiles bdmNeedsUpdate and bdmUpdateGameList from src/sources/bdmsupport.c on the host against stubs
and checks:

- a failed first scan runs ONCE; 30 idle polls and a generation bump add no scans;
- that failure raises one BDM_PS2_FOLDERS_UNREADABLE message naming the prefix and the errno;
- SELECT/L3 (libViewConsumeDirty) still rescans, and says so again if it fails again;
- a slot whose identity is not ready yet is still re-polled every pass (the -2 bypass upstream has);
- a successful scan, a subfolder scan and the PS1 view raise no message.

A second harness compiles the real span of src/sources/supportbase.c (sbReadListErrno through sbReadList)
against a scripted opendir: a folder that will not open records its errno, the next scan clears it,
and a driver that fails without setting errno never reports a stale one.

Run with --baseline <file> to point it at another bdmsupport.c (for example the pre-fix one from git)
and watch the no-rescan and message cases fail.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import sys as _sys, os as _os; _sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)))
import hostmap  # noqa: F401  (maps host::ui()/app()/library() calls back to the names the mocks use)


root = Path(__file__).resolve().parents[2]
source_path = root / 'src/sources/bdmsupport.cpp'
if len(sys.argv) == 3 and sys.argv[1] == '--baseline':
    source_path = Path(sys.argv[2])
source = source_path.read_text(encoding='utf-8').replace('\r\n', '\n')
failures = []


def function_text(signature):
    # Whole definition (a prototype ends in ';'), closing brace included.
    match = re.search(r'^' + re.escape(signature) + r'[^;{]*\)\s*\{', source, re.M)
    if match is None:
        failures.append('%s: %s...) not found' % (source_path, signature))
        return ''
    end = source.index('\n}', match.start())
    return source[match.start():end] + '\n}\n'


# The two are BdmSource members now; the harness stubs were written for free functions, so rename the extracted text.
functions = (function_text('int bdmPageWithheld(') +
             function_text('static int bdmPrepareLibrary(') +
             function_text('int BdmSource::needsUpdate(').replace('int BdmSource::needsUpdate(', 'static int bdmNeedsUpdate(', 1) +
             function_text('int BdmSource::update(').replace('int BdmSource::update(', 'static int bdmUpdateGameList(', 1))

HARNESS = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define START_MODE_DISABLED 0
#define START_MODE_AUTO 2
#define LIB_VIEW_ISO 0
#define LIB_VIEW_PS1 1
#define LIB_VIEW_MIXED 2
#define IO_OK 0
#define IO_CUSTOM_SIMPLEACTION 1
#define IO_MENU_UPDATE_DEFFERED 2
#define IO_IDLE_REFRESH 4
#define SFX_BD_CONNECT 1
#define SFX_BD_DISCONNECT 2
#define BDM_TYPE_USB 1
#define BDM_TYPE_UDPBD 5
#define BDM_TYPE_PCCF 6
#define BDM_DEVICE_ROOT_MAX 16
#define BDM_PS1_SCAN_RETRY_MAX 15
#define _STR_BDM_PS2_FOLDERS_UNREADABLE 4242

typedef struct base_game_info base_game_info_t;

typedef struct
{
    int mode;
    void *priv;
    void *owner;
    unsigned char flags;
} item_list_t;
#define MODE_FLAG_READ_ONLY 0x08
static int sbListCacheReadOnly;
static void sbListCacheFirstRead(int mode, int bit) { (void)mode; (void)bit; } /* Cache Game List: off here */

typedef struct
{
    struct
    {
        int visible;
    } menuItem;
} opl_io_module_t;

typedef struct
{
    int ForceRefresh;
    int bdmDeviceType;
    unsigned int bdmDeviceTick;
    int bdmULSizePrev;
    int bdmMissCount;
    int FoldersCreated, connectScanPending;
    char bdmPrefix[64];
    int ThemesLoaded;
    int LanguagesLoaded;
    base_game_info_t *bdmGames;
    int bdmGameCount;
    base_game_info_t *bdmPs1Games;
    int bdmPs1GameCount;
    int ps1Scanned, ps2Scanned, ps1ScanFailed, ps1ScanRetries, ps1RetryPass;
    unsigned int ps2RowsGeneration, ps1RowsGeneration;
    unsigned int identifiedUnmountSeq, volumeId;
    int identityPending, identityProbePending;
} bdm_device_data_t;
static volatile unsigned int BdmUnmountSeq;

static int scanSystem;
static void bdmScanStage(int, int system) { scanSystem = system; }
static int bdmDeviceModeStarted;
static unsigned int BdmGeneration = 1;

/* ---- the world the two functions see ---- */
static int view = LIB_VIEW_ISO;
static const char *browseSub = "";
static const char *mountedRoot;
static const char *bdmModeMountedRoot(int mode) { (void)mode; return mountedRoot; }
static int dirty;              /* SELECT / L3 pending */
static int reusePending;
static int deviceResults[64];  /* what bdmUpdateDeviceData returns, pass by pass (0 after the list) */
static int deviceResultCount, deviceCalls;
static int scanFails = 1;      /* sbReadList: 1 = neither CD nor DVD opens (keeps -2), 0 = success */
static int scans, messages, lastMessageError;
static int ps1Result, ps1Incomplete, ps1Scans, cueResult;
static char lastMessagePath[64];

static int bdmEffectiveStartMode(void) { return START_MODE_AUTO; }
static void bdmReportUnsupportedDrives(void) {}
static int bdmTransportEnabled(int type) { (void)type; return 1; }
static int gBDMStartMode = START_MODE_AUTO; /* as saved; bdmEffectiveStartMode floors it */
#define BDM_VOLUME_ID_UNKNOWN 0u
#define VOLUME_A 7u
static void moduleUpdateMenu(int mode, int a, int b) { (void)mode; (void)a; (void)b; }
static int gAllGames;
static void loadFavourites(void) {}
static int libViewConsumeDirty(int mode) { (void)mode; int d = dirty; dirty = 0; return d; }
static int libViewCanReusePending(int mode) { (void)mode; return reusePending; }
static int folderDirty;
static int folderConsumeDirty(int mode) { (void)mode; int value = folderDirty; folderDirty = 0; return value; }
static int bdmShouldQueueModuleLoad(void) { return 0; }
static void bdmLoadBlockDeviceModules(void *arg) { (void)arg; }
static int ioPutRequest(int type, void *data) { (void)type; (void)data; return IO_OK; }
static int pending, idlePending, rejected, continuations;
static int ioGetPending(int type) { return type == IO_MENU_UPDATE_DEFFERED ? pending : type == IO_IDLE_REFRESH ? idlePending : 0; }
static int ioPutRequestUnlessWaiting(int type, void *data) {
    if (type == IO_MENU_UPDATE_DEFFERED) {
        ++continuations;
        if (!data || rejected) return -1;
    }
    return IO_OK;
}
static int identityRecovers;
static int bdmUpdateDeviceData(item_list_t *itemList)
{
    (void)itemList;
    int r = deviceCalls < deviceResultCount ? deviceResults[deviceCalls] : 0;
    deviceCalls++;
    if (identityRecovers) { /* the identity check reads the volume again: A, the one the slot was identified as */
        bdm_device_data_t *d = (bdm_device_data_t *)itemList->priv;
        if (d->volumeId != VOLUME_A) /* ...unless the slot no longer says so: identified again */
            r = 1;
        d->volumeId = VOLUME_A;
        d->identityPending = 0;
        identityRecovers = 0;
    }
    if (r == 1) {
        mountedRoot = "mass0:";
        snprintf(((bdm_device_data_t *)itemList->priv)->bdmPrefix, 64, "%s", mountedRoot);
        ((opl_io_module_t *)itemList->owner)->menuItem.visible = 1;
    }
    return r;
}
static void sfxPlay(int id) { (void)id; }
static int folderPasses, themePasses, languagePasses;
static void sbCreateFolders(const char *path, int disc) { ++folderPasses; (void)path; (void)disc; }
static int libListViewActive(item_list_t *itemList) { (void)itemList; return view; }
static int thmAddElements(const char *p, const char *s, int m) { ++themePasses; (void)p; (void)s; (void)m; return 0; }
static int lngAddLanguages(const char *p, const char *s, int m) { ++languagePasses; (void)p; (void)s; (void)m; return 0; }
static void bdmBuildPs1Prefix(char *t, int n, int slot) { snprintf(t, n, "mass%d:/", slot); }
static int ps1FillGameList(const char *p, base_game_info_t **g, int previousCount) { (void)p; (void)g; (void)previousCount; ps1Scans++; return ps1Result; }
static int ps1GameListNeedsRetry(void) { return ps1Incomplete; }
static int cueFillGameList(const char *p, base_game_info_t **g) { (void)p; (void)g; ps1Scans++; return cueResult; }
static int ps1ReadCachedList(const char *p, base_game_info_t **g, int previousCount, int, int, int, int emberOnly) {
    return emberOnly ? cueFillGameList(p, g) : ps1FillGameList(p, g, previousCount);
}
static const char *folderGetSub(int mode) { (void)mode; return browseSub; }
static int eventDuringScan; /* a device event lands while the folders are read */
static int sbReadList(base_game_info_t **list, const char *prefix, const char *sub, int *fsize, int *count)
{
    (void)list; (void)prefix; (void)sub;
    scans++;
    if (eventDuringScan) {
        eventDuringScan = 0;
        BdmGeneration++;
    }
    if (scanFails)
        return *count; /* total failure: list, count and fsize untouched */
    *fsize = -1;       /* both folders opened, no ul.cfg */
    *count = 0;
    return 0;
}
static int sbGetReadListError(void) { return 5; /* EIO */ }
static void setErrorMessagePathCode(int id, const char *path, int error)
{
    if (id != _STR_BDM_PS2_FOLDERS_UNREADABLE)
        return;
    messages++;
    snprintf(lastMessagePath, sizeof(lastMessagePath), "%s", path);
    lastMessageError = error;
}

@FUNCTIONS@

/* ---- one slot, driven the way menuDeferredUpdate drives it ---- */
static bdm_device_data_t dev;
static opl_io_module_t owner;
static item_list_t list = {2, &dev, &owner};
static int failed;

static void reset(void)
{
    pending = idlePending = rejected = continuations = 0;
    folderPasses = themePasses = languagePasses = 0;
    memset(&dev, 0, sizeof(dev));
    dev.bdmULSizePrev = -2;
    dev.bdmDeviceType = BDM_TYPE_USB;
    dev.bdmDeviceTick = (unsigned int)-1;
    dev.volumeId = VOLUME_A;
    owner.menuItem.visible = 0;
    mountedRoot = NULL;
    view = LIB_VIEW_ISO;
    browseSub = "";
    dirty = 0;
    deviceResultCount = deviceCalls = 0;
    scanFails = 1;
    scans = messages = lastMessageError = 0;
    ps1Result = ps1Incomplete = ps1Scans = cueResult = 0;
    lastMessagePath[0] = '\0';
}

/* One deferred update: needsUpdate, and the rebuild (itemUpdate) when it says so. */
static void pass(void)
{
    int r = bdmNeedsUpdate(&list);
    if (r == 1)
        bdmUpdateGameList(&list);
}

/* The connect pass: bdmUpdateDeviceData publishes the page and reports 1. */
static void connectDevice(void)
{
    snprintf(dev.bdmPrefix, sizeof(dev.bdmPrefix), "mass0:");
    owner.menuItem.visible = 1;
    deviceResults[0] = 1;
    deviceResultCount = 1;
    pass();
}

#define CHECK(cond, ...)                         \
    do {                                         \
        if (!(cond)) {                           \
            printf("FAIL %s: ", __func__);       \
            printf(__VA_ARGS__);                 \
            printf("\n");                        \
            failed = 1;                          \
        }                                        \
    } while (0)

static void failedScanRunsOnce(void)
{
    reset();
    connectDevice();
    CHECK(scans == 1, "connect pass scanned %d times, want 1", scans);
    for (int i = 0; i < 30; i++)
        pass();
    CHECK(scans == 1, "30 idle polls after a failed first scan rescanned: %d scans, want 1", scans);
    BdmGeneration++; /* another device's hotplug */
    pass();
    CHECK(scans == 1, "a generation bump rescanned a failed page: %d scans, want 1", scans);
}

static void failedScanSaysWhere(void)
{
    reset();
    connectDevice();
    for (int i = 0; i < 10; i++)
        pass();
    CHECK(messages == 1, "%d unreadable-folder messages, want 1", messages);
    CHECK(strcmp(lastMessagePath, "mass0:") == 0, "message path '%s', want 'mass0:'", lastMessagePath);
    CHECK(lastMessageError == 5, "message error %d, want 5", lastMessageError);
}

static void selectStillRetries(void)
{
    reset();
    connectDevice();
    dirty = 1; /* SELECT or L3 */
    pass();
    CHECK(scans == 2, "SELECT after a failed scan: %d scans, want 2", scans);
    CHECK(messages == 2, "a failed retry should say so again: %d messages, want 2", messages);
    scanFails = 0;
    dirty = 1;
    pass();
    CHECK(scans == 3 && messages == 2, "successful retry: %d scans / %d messages, want 3 / 2", scans, messages);
}

static void manualStartWithPendingView(void)
{
    for (int visible = 0; visible <= 1; ++visible) {
        reset();
        owner.menuItem.visible = visible;
        view = LIB_VIEW_MIXED;
        scanFails = 0;
        dirty = 1;
        deviceResults[0] = 0; /* identity not available on the first poll */
        deviceResults[1] = 1;
        deviceResultCount = 2;
        pass();
        CHECK(deviceCalls == 1 && !scans && !ps1Scans, "slot %d built a list without a device", visible);
        pass();
        CHECK(deviceCalls == 2 && scans == 1 && ps1Scans == 1 && !dirty,
              "slot %d did not identify and build both lists on connect", visible);
        pass();
        CHECK(scans == 1 && ps1Scans == 1, "slot %d repeated the connect scan", visible);
        dirty = 1;
        pass();
        CHECK(deviceCalls == 2 && scans == 2, "visible device must refresh without another identity probe");
    }
}

static void identityWaitStillPolls(void)
{
    reset();
    snprintf(dev.bdmPrefix, sizeof(dev.bdmPrefix), "mass0:");
    deviceResults[0] = deviceResults[1] = deviceResults[2] = 0; /* mounted, identity not ready */
    deviceResults[3] = 1;                                       /* identity ready: published */
    deviceResultCount = 4;
    for (int i = 0; i < 3; i++)
        pass();
    CHECK(deviceCalls == 3, "unpublished never-scanned slot polled %d times in 3 passes, want 3", deviceCalls);
    owner.menuItem.visible = 1; /* what bdmUpdateDeviceData does as it returns 1 */
    pass();
    CHECK(scans == 1, "publish pass scanned %d times, want 1", scans);
}

static void successIsQuiet(void)
{
    reset();
    scanFails = 0;
    connectDevice();
    for (int i = 0; i < 10; i++)
        pass();
    CHECK(scans == 1 && messages == 0, "successful scan: %d scans / %d messages, want 1 / 0", scans, messages);
    CHECK(deviceCalls == 1, "a scanned page polled the device %d times, want 1 (the per-generation cache)", deviceCalls);
}

static void subfolderAndPs1AreQuiet(void)
{
    reset();
    browseSub = "RPGs";
    connectDevice();
    CHECK(messages == 0, "a subfolder scan failure raised %d messages, want 0", messages);

    reset();
    view = LIB_VIEW_PS1;
    connectDevice();
    for (int i = 0; i < 10; i++)
        pass();
    CHECK(deviceCalls == 1, "a published PS1 page probed its slot %d times, want 1", deviceCalls);
    BdmGeneration++;
    pass();
    CHECK(deviceCalls == 2, "PS1 must still check the slot on hotplug");
    CHECK(scans == 0 && messages == 0, "PS1 view: %d PS2 scans / %d messages, want 0 / 0", scans, messages);
}

/* CodeRabbit on PR 541: an L3 to the PS2 view committed after the retry was chosen must still scan PS2. */
static void retryThenViewChange(void)
{
    reset(); scanFails = 0;
    view = LIB_VIEW_PS1;
    ps1Result = 1; ps1Incomplete = 1;
    connectDevice();
    int ps2Before = scans;
    CHECK(bdmNeedsUpdate(&list) == 1 && dev.ps1RetryPass, "a PS1 retry should be chosen");
    view = LIB_VIEW_ISO; /* the pending L3 commits before the scan */
    bdmUpdateGameList(&list);
    CHECK(scans == ps2Before + 1 && !dev.ps1RetryPass, "a view change after the retry was chosen must scan PS2");
}

static void ps1ViewReuse(void)
{
    reset(); scanFails = 0; view = LIB_VIEW_PS1;
    ps1Result = 2; ps1Incomplete = 0; connectDevice();
    CHECK(dev.ps1Scanned, "complete scan must be reusable");
    int before = ps1Scans;
    reusePending = 1; dirty = 1; pass();
    CHECK(ps1Scans == before, "pure L3 must reuse completed PS1 list");
    view = LIB_VIEW_MIXED; dirty = 1; pass();
    int iso = scans;
    dirty = 1; pass();
    CHECK(scans == iso && dev.ps2Scanned, "empty but complete PS2 root should be reusable");
    view = LIB_VIEW_PS1; dirty = folderDirty = 1; pass();
    CHECK(!dev.ps2Scanned && !folderDirty, "L3 leaving a folder must retire those PS2 rows");
    view = LIB_VIEW_MIXED; dirty = scanFails = 1; pass();
    CHECK(scans == ++iso && !dev.ps2Scanned, "last-good count cannot prove a successful rescan");
    scanFails = 0; dirty = 1; pass();
    CHECK(scans == ++iso && dev.ps2Scanned && ps1Scans == before, "retry only PS2");
    reusePending = 0; dirty = 1; view = LIB_VIEW_ISO; pass();
    CHECK(!dev.ps1Scanned, "explicit refresh in PS2 must invalidate PS1 reuse");
    view = LIB_VIEW_PS1; reusePending = 1; dirty = 1; pass();
    CHECK(ps1Scans == ++before, "return to PS1 after refresh must scan");
    BdmGeneration++; dirty = 1; pass();
    CHECK(ps1Scans == ++before, "generation change must bypass L3 reuse");
    dev.ForceRefresh = 1; dirty = 1; pass();
    CHECK(ps1Scans == ++before, "forced refresh must bypass L3 reuse");
    reusePending = 0;
}

static void ps1Recovery(void)
{
    for (int mixed = 0; mixed < 2; mixed++) {
        reset(); scanFails = 0;
        view = mixed ? LIB_VIEW_MIXED : LIB_VIEW_PS1;
        ps1Result = 1; ps1Incomplete = 1;
        connectDevice();
        CHECK(dev.bdmPs1GameCount == 1 && dev.ps1ScanFailed, "partial list must retain the retry flag");
        int ps2Before = scans;
        pass();
        CHECK(ps1Scans == 2 && dev.ps1ScanRetries == 1, "cached generation must not swallow retry");
        CHECK(scans == ps2Before && dev.ps1RetryPass, "a PS1 retry pass must not rescan the PS2 folders");
        ps1Result = 2; ps1Incomplete = 0; pass();
        CHECK(dev.bdmPs1GameCount == 2 && !dev.ps1ScanFailed && !dev.ps1ScanRetries, "retry must restore both cores");
        int previous = ps1Scans; pass();
        CHECK(ps1Scans == previous, "complete scan must settle");

        dirty = 1; ps1Incomplete = 1; pass();
        for (int i = 0; i < BDM_PS1_SCAN_RETRY_MAX; i++) pass();
        previous = ps1Scans;
        for (int i = 0; i < 30; i++) pass();
        CHECK(ps1Scans == previous && dev.ps1ScanRetries == BDM_PS1_SCAN_RETRY_MAX, "partial failures must exhaust the budget");
        dirty = 1; pass();
        CHECK(!dev.ps1ScanRetries, "explicit refresh must re-arm retries");
        ps1Result = -1; pass();
        CHECK(dev.bdmPs1GameCount == 2, "full failure must preserve last-good count");
        for (int i = 0; i < BDM_PS1_SCAN_RETRY_MAX + 3; i++) pass();
        CHECK(dev.ps1ScanRetries == BDM_PS1_SCAN_RETRY_MAX, "full failures must exhaust the budget");
        BdmGeneration++; pass();
        CHECK(dev.ps1ScanFailed && !dev.ps1ScanRetries, "device change must re-arm recovery without losing the failed scan");
        previous = ps1Scans; pass();
        CHECK(ps1Scans == previous + 1, "unrelated hotplug must not lose pending recovery");
    }
    reset(); view = LIB_VIEW_PS1; connectDevice();
    dev.bdmDeviceType = BDM_TYPE_UDPBD;
    ps1Incomplete = 1; cueResult = 3; dirty = 1; pass();
    CHECK(dev.bdmPs1GameCount == 3 && !dev.ps1ScanFailed, "UDPBD must ignore stale union retry state");
    cueResult = -1; dirty = 1; pass();
    CHECK(dev.ps1ScanFailed && dev.bdmPs1GameCount == 3, "UDPBD Ember failure must preserve rows and retry");
    cueResult = 3; pass();
    CHECK(!dev.ps1ScanFailed, "UDPBD Ember retry must recover");
    dev.ps1ScanFailed = 1; dev.bdmMissCount = 1;
    int polls = deviceCalls, retryCount = dev.ps1ScanRetries;
    pass();
    CHECK(deviceCalls == polls + 1 && dev.ps1ScanRetries == retryCount, "active disconnect debounce must poll before PS1 recovery");
    dev.bdmMissCount = 0;
    int beforeRetry = ps1Scans; pass();
    CHECK(ps1Scans == beforeRetry + 1, "PS1 retry must resume when presence recovers");
    dev.ps1ScanFailed = 1; owner.menuItem.visible = 0;
    int previous = ps1Scans; pass();
    CHECK(ps1Scans == previous, "hidden page must not retry");
    printf("BDM PS1 recovery: partial/full failures, budget, refresh, generation, mixed view and UDPBD checked\n");
}

static void batchedConnect(void)
{
    reset(); pending = 5; view = LIB_VIEW_MIXED;
    connectDevice();
    CHECK(!folderPasses && !themePasses && !languagePasses, "setup ahead of other probes: folders=%d themes=%d languages=%d", folderPasses, themePasses, languagePasses);
    CHECK(owner.menuItem.visible && continuations == 1 && !scans && !ps1Scans, "list walked ahead of other probes");
    pass();
    CHECK(folderPasses == 1 && themePasses == 1 && languagePasses == 1, "setup must run once before scanning");
    CHECK(scans == 1 && ps1Scans == 1 && continuations == 1 && deviceCalls == 1, "first list must run once");
    // The running probe is counted. Both idle-only and mixed batches must defer the scan.
    for (int urgent = 0; urgent <= 1; ++urgent) {
        reset(); pending = urgent; idlePending = 2 - urgent;
        connectDevice();
        CHECK(continuations == 1 && !scans && dev.connectScanPending, "idle/mixed batch walked the library early");
        pass();
        CHECK(scans == 1 && continuations == 1, "idle batch continuation must scan exactly once");
    }
    reset(); idlePending = 1; connectDevice();
    CHECK(scans == 1 && !continuations, "lone running idle poll should scan inline");
    reset(); pending = 2; rejected = 1;
    connectDevice();
    CHECK(scans == 1 && !dev.connectScanPending, "rejected continuation lost the scan");
    reset(); pending = 2; connectDevice();
    deviceResults[1] = -1; deviceResultCount = 2; ++BdmGeneration;
    pass();
    CHECK(!folderPasses && !themePasses && !languagePasses, "removed drive received setup");
    CHECK(deviceCalls == 2 && !scans && !dev.connectScanPending, "removed drive was scanned");
    reset(); pending = 2; connectDevice(); ++BdmGeneration;
    dev.bdmMissCount = 1; pass();
    CHECK(!scans && dev.connectScanPending, "ignored disconnect debounce");
    dev.bdmMissCount = 0; ++BdmGeneration; pass();
    CHECK(deviceCalls == 3 && scans == 1, "other slot change lost the first list");
    reset(); pending = 2; connectDevice();
    dev.identityPending = dev.identityProbePending = 1;
    pass();
    CHECK(!scans && dev.connectScanPending && deviceCalls == 2, "unconfirmed identity must not start the first list");
    dev.identityPending = dev.identityProbePending = 0;
    pass();
    CHECK(scans == 1 && !dev.connectScanPending, "resolved identity must release the first list");
}

/* The rows' stamp (what the hidden-games manager checks) moves only when rows are published or a probe
 * confirms them, never with bdmDeviceTick alone. */
static void rowsStampFollowsPublishedRows(void)
{
    reset();
    scanFails = 0;
    CHECK(dev.ps2RowsGeneration == 0, "a reset page carries a row stamp %u", dev.ps2RowsGeneration);
    connectDevice();
    CHECK(dev.ps2RowsGeneration == BdmGeneration + 1, "connect scan: stamp %u, want %u", dev.ps2RowsGeneration, BdmGeneration + 1);
    BdmGeneration++; /* a hotplug anywhere: the probe finds the same device */
    pass();
    CHECK(dev.ps2RowsGeneration == BdmGeneration + 1, "confirmed rows: stamp %u, want %u", dev.ps2RowsGeneration, BdmGeneration + 1);
    BdmGeneration++;
    dev.bdmMissCount = 1; /* the probe did not see the device: the rows shown are unconfirmed */
    pass();
    CHECK(dev.ps2RowsGeneration != BdmGeneration + 1, "a miss confirmed the rows (stamp %u)", dev.ps2RowsGeneration);
    dev.bdmMissCount = 0;
    BdmGeneration++;
    deviceResults[deviceCalls] = 1; /* another device: rescanned and published */
    deviceResultCount = deviceCalls + 1;
    pass();
    CHECK(dev.ps2RowsGeneration == BdmGeneration + 1, "republished rows: stamp %u, want %u", dev.ps2RowsGeneration, BdmGeneration + 1);

    /* An identity still unproven (a removal whose check could not read the volume): no confirmation, and the
     * probe runs again on the next pass even though nothing else changed. */
    BdmGeneration++;
    dev.identityPending = 1;
    const unsigned int dated = dev.ps2RowsGeneration;
    pass();
    CHECK(dev.ps2RowsGeneration == dated, "pending identity: stamp %u, want it kept at %u and not confirmed", dev.ps2RowsGeneration, dated);
    const int calls = deviceCalls;
    pass();
    CHECK(deviceCalls == calls + 1, "pending identity skipped the next probe");
    const int scansPending = scans;
    identityRecovers = 1; /* the next check reads the volume and it matches: no rescan, the rows are confirmed */
    pass();
    CHECK(dev.identityPending == 0 && scans == scansPending, "recovery rescanned or stayed pending");
    CHECK(dev.ps2RowsGeneration == BdmGeneration + 1, "recovered identity: stamp %u, want %u", dev.ps2RowsGeneration, BdmGeneration + 1);

    /* A rescan after a device change that cannot read the folders keeps the old rows, undated. */
    BdmGeneration++; /* the device event: the cache gate must not answer this pass */
    deviceResults[deviceCalls] = 1;
    deviceResultCount = deviceCalls + 1;
    dev.bdmGameCount = 3; /* rows from before */
    scanFails = 1;
    const int scansBefore = scans;
    pass();
    CHECK(scans == scansBefore + 1, "the device change did not rescan (%d scans, want %d)", scans, scansBefore + 1);
    CHECK(dev.ps2RowsGeneration == 0, "rows kept by a failed rescan were dated %u", dev.ps2RowsGeneration);
    scanFails = 0;
    dirty = 1; /* SELECT: read again */
    pass();
    CHECK(dev.ps2RowsGeneration == BdmGeneration + 1, "rows read again: stamp %u, want %u", dev.ps2RowsGeneration, BdmGeneration + 1);

    /* An event while the folders are read: the rows keep the generation the read began in. */
    const unsigned int began = BdmGeneration;
    eventDuringScan = 1;
    dirty = 1;
    pass();
    CHECK(BdmGeneration == began + 1 && dev.ps2RowsGeneration == began + 1,
          "rows read across an event: stamp %u, want %u (generation now %u)", dev.ps2RowsGeneration, began + 1, BdmGeneration);
}

/* Rows a partial PS1 scan or a failed PS2 scan kept after a device change stay undated, and a PS1-only retry
 * that skips CD/DVD does not date the PS2 rows it never read. */
static void keptRowsStayUndated(void)
{
    reset();
    scanFails = 0;
    view = LIB_VIEW_MIXED;
    owner.menuItem.visible = 1;
    connectDevice();
    CHECK(dev.ps2RowsGeneration == BdmGeneration + 1 && dev.ps1RowsGeneration == BdmGeneration + 1,
          "connect in Mixed: dates %u/%u, want %u", dev.ps2RowsGeneration, dev.ps1RowsGeneration, BdmGeneration + 1);

    BdmGeneration++; /* another stick in the slot: rescanned */
    deviceResults[deviceCalls] = 1;
    deviceResultCount = deviceCalls + 1;
    dev.bdmGameCount = 3;        /* the old stick's CD/DVD rows */
    dev.bdmPs1GameCount = 2;     /* and its PS1 rows */
    scanFails = 1;               /* CD/DVD unreadable: sbReadList keeps the 3 rows */
    ps1Result = 2;               /* PS1 returns a count... */
    ps1Incomplete = 1;           /* ...but the scan is partial */
    pass();
    CHECK(dev.ps2RowsGeneration == 0, "rows a failed PS2 scan kept were dated %u", dev.ps2RowsGeneration);
    CHECK(dev.ps1RowsGeneration == 0, "rows a partial PS1 scan kept were dated %u", dev.ps1RowsGeneration);

    ps1Incomplete = 0;           /* the PS1-only retry reads POPS whole */
    const int ps2Scans = scans;
    pass();
    CHECK(scans == ps2Scans, "the PS1 retry read CD/DVD");
    CHECK(dev.ps1RowsGeneration == BdmGeneration + 1, "PS1 retry: date %u, want %u", dev.ps1RowsGeneration, BdmGeneration + 1);
    CHECK(dev.ps2RowsGeneration == 0, "the PS1 retry dated PS2 rows it never read (%u)", dev.ps2RowsGeneration);
}

/* A page refreshed while its slot's identity is unproven shows whatever stick is in there. The one the slot was
 * identified as must not vouch for those rows when it answers again: they are read again first. */
static void rowsReadWhilePendingAreReadAgain(void)
{
    for (int ps1 = 0; ps1 < 2; ps1++) {
        reset();
        scanFails = 0;
        view = ps1 ? LIB_VIEW_PS1 : LIB_VIEW_ISO;
        ps1Result = 1;
        connectDevice();
        BdmGeneration++;
        dev.identityPending = 1; /* A is out, and the stick in its place cannot say who it is yet */
        dirty = 1;               /* Menu > Refresh reads that stick without a probe */
        pass();
        const int before = scans + ps1Scans;
        identityRecovers = 1; /* A is back before the other one could be asked */
        pass();
        CHECK(scans + ps1Scans == before + 1, "view %d: the other stick's rows were confirmed as A's", view);
        const unsigned int dated = ps1 ? dev.ps1RowsGeneration : dev.ps2RowsGeneration;
        CHECK(dated == BdmGeneration + 1, "view %d: rows read again dated %u, want %u", view, dated, BdmGeneration + 1);
    }
    /* A refresh that could read nothing kept A's rows: A confirms them without another scan. */
    for (int ps1 = 0; ps1 < 2; ps1++) {
        reset();
        scanFails = 0;
        view = ps1 ? LIB_VIEW_PS1 : LIB_VIEW_ISO;
        ps1Result = 1;
        connectDevice();
        BdmGeneration++;
        dev.identityPending = 1;
        scanFails = 1;
        ps1Result = -1;
        dev.bdmGameCount = 1;
        dirty = 1;
        pass();
        const int before = scans + ps1Scans;
        identityRecovers = 1;
        dev.ps1ScanRetries = BDM_PS1_SCAN_RETRY_MAX; /* the PS1 retry is another matter */
        pass();
        const unsigned int dated = ps1 ? dev.ps1RowsGeneration : dev.ps2RowsGeneration;
        CHECK(scans + ps1Scans == before && dated == BdmGeneration + 1, "view %d: A's own rows: %d more scans, date %u, want 0 and %u",
              view, scans + ps1Scans - before, dated, BdmGeneration + 1);
    }
}

/* POPS or EMBER cannot be read and the other one can: the rows are this stick's when the slot held none before. */
static void partialFirstReadIsDated(void)
{
    reset();
    scanFails = 0;
    view = LIB_VIEW_MIXED;
    ps1Result = 2;
    ps1Incomplete = 1;
    connectDevice();
    CHECK(dev.ps1ScanFailed && dev.ps1RowsGeneration == BdmGeneration + 1, "first partial PS1 read: date %u, want %u",
          dev.ps1RowsGeneration, BdmGeneration + 1);
    pass(); /* the retry is partial again: the same rows, the same date */
    CHECK(dev.ps1RowsGeneration == BdmGeneration + 1, "a partial retry took the date away (%u)", dev.ps1RowsGeneration);
}

/* BDM explicitly Off while UDPBD keeps it running (bdmEffectiveStartMode): only UDPBD's page stays. */
static void offHidesEveryOtherPage(void)
{
    const int types[] = {BDM_TYPE_USB, BDM_TYPE_UDPBD, BDM_TYPE_PCCF};
    for (int i = 0; i < 3; i++) {
        reset();
        scanFails = 0;
        connectDevice();
        dev.bdmDeviceType = types[i];
        pass();
        CHECK(owner.menuItem.visible, "type %d: the page went without a reason", types[i]);
        gBDMStartMode = START_MODE_DISABLED;
        pass();
        CHECK(owner.menuItem.visible == (types[i] != BDM_TYPE_USB), "type %d with BDM Off: visible %d", types[i], owner.menuItem.visible);
        gBDMStartMode = START_MODE_AUTO;
    }
}

int main(void)
{
    rowsStampFollowsPublishedRows();
    keptRowsStayUndated();
    rowsReadWhilePendingAreReadAgain();
    partialFirstReadIsDated();
    offHidesEveryOtherPage();
    batchedConnect();
    failedScanRunsOnce();
    failedScanSaysWhere();
    selectStillRetries();
    manualStartWithPendingView();
    identityWaitStillPolls();
    successIsQuiet();
    subfolderAndPs1AreQuiet();
    ps1Recovery();
    ps1ViewReuse();
    retryThenViewChange();
    if (!failed)
        printf("bdm scan retry: all cases passed\n");
    return failed;
}
'''

# The error number in that message comes from the REAL scan: scanForISO records the errno of a CD/DVD
# folder that will not open, and sbReadList clears it at the start of every scan. Compile that span of
# src/sources/supportbase.c (sbReadListErrno through sbReadList) against a scripted opendir.
support = (root / 'src/sources/supportbase.cpp').read_text(encoding='utf-8').replace('\r\n', '\n')
span_start = support.find('static int sbReadListErrno;')
span_end_match = re.search(r'^int sbReadList\([^;{]*\)\s*\{', support, re.M)
if span_start < 0 or span_end_match is None:
    failures.append('src/sources/supportbase.c: sbReadListErrno ... sbReadList span not found')
    scan_span = ''
else:
    scan_span = support[span_start:support.index('\n}', span_end_match.start())] + '\n}\n'

SCAN_HARNESS = r'''
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define LOG(...) ((void)0)
#define O_RDONLY 0
#define FOLDER_SUB_MAX 128
#define ISO_GAME_NAME_MAX 160
#define ISO_GAME_EXTENSION_MAX 4
#define UL_GAME_NAME_MAX 32
#define GAME_STARTUP_MAX 12
#define GAME_FORMAT_USBLD 0
#define GAME_FORMAT_OLD_ISO 1
#define GAME_FORMAT_ISO 2
#define GAME_FORMAT_FOLDER 3
#define SCECdPS2CD 0x12
#define SCECdPS2DVD 0x14
#define FIO_MT_RDONLY 0

typedef struct
{
    char name[ISO_GAME_NAME_MAX + 1];
    char startup[GAME_STARTUP_MAX + 1];
    char extension[ISO_GAME_EXTENSION_MAX + 1];
    unsigned char parts;
    unsigned char media;
    unsigned short format;
    int sizeMB;
} base_game_info_t;

typedef struct
{
    char name[UL_GAME_NAME_MAX];
    char startup[GAME_STARTUP_MAX];
    unsigned char parts;
    unsigned char media;
} USBExtreme_game_entry_t;

struct game_list_t
{
    base_game_info_t gameinfo;
    struct game_list_t *next;
};

struct game_cache_list
{
    unsigned int count;
    base_game_info_t *games;
};

static int gEnableFolderNav;
static int sbListCacheTrust; /* Cache Game List: off in this harness, so every scan reads the folders */

/* Scripted device: which folder names refuse opendir, and with what errno. Opened folders are empty. */
static const char *failPath1, *failPath2;
static int failErrno;
static int fakeDir;
static DIR *stub_opendir(const char *path)
{
    if ((failPath1 && !strcmp(path, failPath1)) || (failPath2 && !strcmp(path, failPath2))) {
        if (failErrno >= 0) /* -1: a driver that fails without setting errno */
            errno = failErrno;
        return NULL;
    }
    return (DIR *)&fakeDir;
}
static struct dirent *stub_readdir(DIR *d) { (void)d; return NULL; }
static int stub_closedir(DIR *d) { (void)d; return 0; }
#define opendir stub_opendir
#define readdir stub_readdir
#define closedir stub_closedir

static int loadISOGameListCache(const char *path, struct game_cache_list *c) { (void)path; (void)c; errno = 99; return -1; }
static void freeISOGameListCache(struct game_cache_list *c) { (void)c; }
static int queryISOGameListCache(const struct game_cache_list *c, base_game_info_t *g, const char *n, int *h) { (void)c; (void)g; (void)n; (void)h; return ENOENT; }
static int updateISOGameList(const char *p, const struct game_cache_list *c, const struct game_list_t *h, int n) { (void)p; (void)c; (void)h; (void)n; return 0; }
static int isValidIsoName(char *name, int *len) { (void)name; *len = 0; return 0; }
static int sysLoadIsofsModule(void) { return 0; }
static int fileXioMount(const char *m, const char *p, int f) { (void)m; (void)p; (void)f; return -1; }
static int fileXioUmount(const char *m) { (void)m; return 0; }
static int GetStartupExecName(const char *p, char *o, int n) { (void)p; (void)o; (void)n; return -1; }
static int openFile(const char *p, int f) { (void)p; (void)f; return -1; } /* no ul.cfg */
static int getFileSize(int fd) { (void)fd; return 0; }
static int stub_read(int fd, void *b, int n) { (void)fd; (void)b; (void)n; return 0; }
static int stub_close(int fd) { (void)fd; return 0; }
#define read stub_read
#define close stub_close

@SPAN@

int main(void)
{
    base_game_info_t *list = NULL;
    int fsize = -2, count = 0, failed = 0;

    failPath1 = "mass0:CD";
    failPath2 = "mass0:DVD";
    failErrno = EIO;
    sbReadList(&list, "mass0:", "", &fsize, &count);
    if (fsize != -2 || sbGetReadListError() != EIO) {
        printf("FAIL neither folder opens: fsize %d (want -2, list kept), error %d (want EIO=%d)\n", fsize, sbGetReadListError(), EIO);
        failed = 1;
    }

    failPath1 = failPath2 = NULL;
    sbReadList(&list, "mass0:", "", &fsize, &count);
    if (fsize != -1 || sbGetReadListError() != 0) {
        printf("FAIL both folders open: fsize %d (want -1), error %d (want 0: cleared by the new scan)\n", fsize, sbGetReadListError());
        failed = 1;
    }

    failPath1 = "mass0:CD";
    failErrno = ENOENT;
    fsize = -2;
    sbReadList(&list, "mass0:", "", &fsize, &count);
    if (fsize != -1 || sbGetReadListError() != ENOENT) {
        printf("FAIL only CD refuses: fsize %d (want -1, not a total failure), error %d (want ENOENT)\n", fsize, sbGetReadListError());
        failed = 1;
    }
    /* A driver that fails without setting errno must not report the cache lookup's leftover (99). */
    failPath1 = "mass0:CD";
    failPath2 = "mass0:DVD";
    failErrno = -1;
    fsize = -2;
    sbReadList(&list, "mass0:", "", &fsize, &count);
    if (sbGetReadListError() != 0) {
        printf("FAIL silent driver failure: error %d (want 0, not a stale errno)\n", sbGetReadListError());
        failed = 1;
    }
    free(list);
    if (!failed)
        printf("bdm scan retry: real scan records and clears the folder error\n");
    return failed;
}
'''


def compile_and_run(name, program):
    with tempfile.TemporaryDirectory() as tmp:
        c_file = Path(tmp) / (name + '.cpp')
        exe = Path(tmp) / name
        c_file.write_text(program, encoding='utf-8')
        build = subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Wno-unused-function', '-o', str(exe), str(c_file)],
                               capture_output=True, text=True)
        if build.returncode != 0:
            failures.append('%s harness did not compile:\n%s%s' % (name, build.stdout, build.stderr))
            return
        run = subprocess.run([str(exe)], capture_output=True, text=True)
        sys.stdout.write(run.stdout)
        if run.returncode != 0:
            failures.append('%s harness reported failures' % name)


if not failures:
    compile_and_run('needs_update', HARNESS.replace('@FUNCTIONS@', functions))
    compile_and_run('scan_error', SCAN_HARNESS.replace('@SPAN@', scan_span))

# The removed rescue must stay removed: it is the only thing that made a failed page rescan per poll.
if 'neverScanned && connectedAndPublished' in source:
    failures.append('bdmNeedsUpdate: the #186 per-poll rescue is back')

if failures:
    print('\n'.join(failures))
    sys.exit(1)
