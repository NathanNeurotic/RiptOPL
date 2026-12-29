#include "sys/fcntl.h"
#include <sys/stat.h> // stat -- PP. partition IMAGE0.VCD #Size
#include <new>
#include "include/host.h"
#include "include/opl.h"
#include "include/lang.h"
#include "include/gui.h"
#include "include/supportbase.h"
#ifdef RETROACHIEVEMENTS
#include "include/rapatch.h"
#include "include/rawatch.h"
#endif
#include "include/hddsupport.h"
#include "include/diaglog.h"
#include "include/riptlite.h" // LITE_HAS_*: a RiptOPLite build without this device
#include "include/hddint.h"
#include "include/cuesupport.h" // Ember rows share the HDD PS1 list with the VCD ones
#include "include/saveicon.h"   // saveIconPs1Directory
#include "include/vcdsupport.h" // HDD VCD view: vcdScanDirRoot + vcd_entry_t
#include "include/retrogem.h"
#include "include/libview.h"    // libViewActive / libListViewActive -- which list this page shows
#include "include/util.h"
#include "include/themes.h"
#include "include/textures.h"
#include "include/ioman.h"
#include "include/texcache.h" // cache quiesce before the POPSTARTER launch remounts pfs0:
#include "include/artindex.h" // a remount drops the pfs listings
#include "include/system.h"
#include "include/retroplore.h"
#include "include/nativevmc.h"
#include "include/extern_irx.h"
#include "include/cheatman.h"
#include "include/pnachload.h"
#include "include/gamesource.h"
#include "include/mmcesupport.h" // mmceSendGameID() cross-device game-id (#261)
#include "modules/iopcore/common/cdvd_config.h"
#include "modules/vmc/genvmc/genvmc.h" // VMC_CREATE_PFS_RESERVE

#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h> // fileXioFormat, fileXioMount, fileXioUmount, fileXioDevctl
#include <io_common.h>   // FIO_MT_RDWR

#include <hdd-ioctl.h>
#include <delaythread.h> // DelayThread for the post-ATAD settle in hddLoadModules
#include <speedregs.h>   // SPD_CAPS_DVR: the DESR DVRP capability bit

constexpr int OPL_HDD_MODE_PS2LOGO_OFFSET = 0x17F8;

#include "modules/isofs/zso.h"

extern int probed_fd;
extern u32 probed_lba;
extern u8 IOBuffer[2048];

// The single persistent data-home mount point; a named constant (never reassigned), also spelled by
// the source-scraping-test-pinned helpers below (hddMountSupportHome, hddReleaseSupportHome,
// hddDoLaunchEmber).
static const char *hddPrefix = "pfs0:";

HddSupport gHddSupport;

/*
 * DESR DVR ISO view. A DESR's dvr_hdd0:/dvr_pfsN: belongs to the DVRP and
 * is NOT the normal hdd0: HDL partition namespace. Only use read-only directory
 * operations, and never create or format a DVR partition. When the PSX DVR
 * driver has not been initialized, this path is inert on ordinary PS2 models.
 *
 * TODO (DESR hardware gate): load DVRP modules after switching to PSX mode
 * without destroying the GUI's other IOP clients. The read-only scanner below
 * works only when those namespaces are already available. Do not claim general
 * DESR boot compatibility before that initialization has been validated.
 */
#define HDD_DVR_MAX_ISOS 128
typedef struct
{
    hdl_game_info_t game; /* same menu metadata layout as other HDD PS2 rows */
    char path[224];       /* complete dvr_pfsN:/... path for -dvd */
} hdd_dvr_iso_t;
static hdd_dvr_iso_t *hddDvrGames = NULL;
static int hddDvrGameCount = 0;
static unsigned char hddDvrMounted[2] = {0, 0};
static unsigned char hddDvrDriverTried = 0;
static unsigned char hddDvrDrvLoaded = 0;
static unsigned char hddDvrDriverReady = 0;
static unsigned char hddDvrReadableDirs = 0;

/* Read the hardware capability bit, not the console name or a guessed ROMVER.
 * The DVRP exists only on Sony PSX DESR hardware; normal PS2 HDDs skip this
 * branch without loading a module, probing a partition or changing IOP state.
 */
static int hddDvrHardwarePresent(void)
{
    USE_SPD_REGS;
    return (SPD_REG16(SPD_R_REV_3) & SPD_CAPS_DVR) != 0;
}

/* Same safe module ordering used by wLaunchELF's load_ps2dvr():
 * existing DEV9/ATAD stack, then dvrdrv, then dvrfile. The bundled SDK
 * dvrfile is used by the GUI only to enumerate files; external Neutrino
 * carries pcm720's modified dvrfile plus dvrfile_fhi for the actual game.
 * No DVRP firmware flash or modification is involved.
 */
static int hddDvrEnsureDrivers(void)
{
    if (!gEnableDVR)
        return 0;
    if (hddDvrDriverReady)
        return 1;
    if (!hddDvrHardwarePresent())
        return 0;
    if (!hddLoadModulesReady()) {
        LOG("[DVR] ATA/DEV9 modules unavailable; DVR namespace not probed\n");
        return 0; // a transient ATA readiness failure can retry next refresh
    }
    if (!hddDvrDrvLoaded) {
        if (hddDvrDriverTried)
            return 0;
        hddDvrDriverTried = 1;
        if (sysLoadModuleBuffer(&dvrdrv_irx, size_dvrdrv_irx, 0, NULL) != 0) {
            LOG("[DVR] dvrdrv.irx failed to start\n");
            return 0;
        }
        hddDvrDrvLoaded = 1;
    }
    if (sysLoadModuleBuffer(&dvrfile_irx, size_dvrfile_irx, 0, NULL) != 0) {
        LOG("[DVR] dvrfile.irx failed to start\n");
        return 0;
    }
    sceCdNoticeGameStart(0, NULL);
    hddDvrDriverReady = 1;
    LOG("[DVR] DVRP filesystem drivers initialized (DESR capability detected)\n");
    return 1;
}

/* Publishing under the GUI lock follows the existing HDL/VCD list contract.
 * A refresh may free the prior array while the menu is reading its rows. */
static void hddDvrPublish(hdd_dvr_iso_t *next, int count)
{
    hdd_dvr_iso_t *old;
    host::ui().lock();
    old = hddDvrGames;
    hddDvrGames = next;
    hddDvrGameCount = count;
    free(old);
    host::ui().unlock();
}

static int hddDvrIsIsoName(const char *name)
{
    size_t len = strlen(name);
    return len > 4 && strcasecmp(name + len - 4, ".iso") == 0;
}

/* Stable fallback key for ISOs without a conventional game-ID filename. */
static void hddDvrNameToStartup(const char *name, char *out, int outSize)
{
    unsigned int hash = 2166136261u;
    const unsigned char *p;
    const char *basename = strrchr(name, '/');
    if (basename != NULL)
        basename++;
    else
        basename = name;
    int valid = strlen(basename) >= 11 && basename[4] == '_' && basename[8] == '.';
    if (valid) {
        for (int i = 0; i < 11; i++) {
            if (i == 4 || i == 8)
                continue;
            if ((i < 4 && !((basename[i] >= 'A' && basename[i] <= 'Z') || (basename[i] >= '0' && basename[i] <= '9'))) ||
                (i > 4 && (basename[i] < '0' || basename[i] > '9'))) {
                valid = 0;
                break;
            }
        }
    }
    if (valid) {
        snprintf(out, outSize, "%.*s", 11, basename);
        return;
    }
    for (p = (const unsigned char *)name; *p; p++)
        hash = (hash ^ *p) * 16777619u;
    snprintf(out, outSize, "DVR_%07X", hash & 0x0FFFFFFFu);
}

static int hddDvrCollectDir(const char *dir, int media, hdd_dvr_iso_t *out, int count)
{
    iox_dirent_t entry;
    int fd = fileXioDopen(dir);
    int n;
    if (fd < 0)
        return -1; /* unreadable is not a proven-empty directory */
    while ((n = fileXioDread(fd, &entry)) > 0) {
        entry.name[sizeof(entry.name) - 1] = '\0';
        if (!hddDvrIsIsoName(entry.name))
            continue;
        if (count >= HDD_DVR_MAX_ISOS) {
            LOG("[DVR] scan capped at %d ISO files (no partial publish)\n", HDD_DVR_MAX_ISOS);
            fileXioDclose(fd);
            return -2;
        }
        char path[sizeof(out[0].path)];
        int len = snprintf(path, sizeof(path), "%s%s%s", dir,
                           dir[strlen(dir) - 1] == '/' ? "" : "/", entry.name);
        if (len <= 0 || len >= (int)sizeof(path)) {
            fileXioDclose(fd);
            return -2; /* never launch a truncated path */
        }
        hdd_dvr_iso_t *dst = &out[count];
        memset(dst, 0, sizeof(*dst));
        snprintf(dst->path, sizeof(dst->path), "%s", path);
        size_t titleLen = strlen(entry.name) - 4;
        if (titleLen >= sizeof(dst->game.name))
            titleLen = sizeof(dst->game.name) - 1;
        memcpy(dst->game.name, entry.name, titleLen);
        dst->game.name[titleLen] = '\0';
        hddDvrNameToStartup(path, dst->game.startup, sizeof(dst->game.startup));
        dst->game.disctype = media;
        dst->game.total_size_in_kb = (u32)((((u64)entry.stat.hisize << 32) | entry.stat.size) >> 10);
        count++;
    }
    fileXioDclose(fd);
    return n < 0 ? -3 : count;
}

/* Updates only after a complete read. Never touches the HDL cache or its array. */
static void hddDvrScan(void)
{
    static const char *const roots[] = {"dvr_pfs0:", "dvr_pfs1:"};
    static const char *const subdirs[] = {"/", "/DVD", "/CD"};
    hdd_dvr_iso_t *candidate;
    int scanned = 0, count = 0, available = 0;
    unsigned char readableDirs = 0;
    int probe;
    if (!gEnableDVR) {
        hddDvrPublish(NULL, 0);
        hddDvrReadableDirs = 0;
        return; // Withdraw rows without unmounting beneath outstanding readers.
    }
    if (!hddDvrEnsureDrivers())
        return;
    probe = fileXioDopen("dvr_hdd0:");
    if (probe < 0)
        return; // a transient DVRP error must not invalidate the last-good menu
    fileXioDclose(probe);
    candidate = (hdd_dvr_iso_t *)calloc(HDD_DVR_MAX_ISOS, sizeof(*candidate));
    if (candidate == NULL)
        return; /* preserve last good list on allocation failure */

    for (int part = 0; part < 2; part++) {
        char root[32], src[40];
        int fd = fileXioDopen(roots[part]);
        if (fd < 0) {
            snprintf(src, sizeof(src), "dvr_hdd0:%s", part ? "__xdata" : "__xcontents");
            if (fileXioMount(roots[part], src, FIO_MT_RDONLY) == 0)
                hddDvrMounted[part] = 1;
        } else
            fileXioDclose(fd);
        snprintf(root, sizeof(root), "%s", roots[part]);
        for (int sub = 0; sub < 3; sub++) {
            char dir[40];
            int result;
            snprintf(dir, sizeof(dir), "%s%s", root, subdirs[sub]);
            result = hddDvrCollectDir(dir, sub == 2 ? SCECdPS2CD : SCECdPS2DVD, candidate, count);
            if (result == -2 || result == -3 ||
                (result < 0 && (hddDvrReadableDirs & (1 << (part * 3 + sub))))) {
                free(candidate);
                return; /* truncated library or failed read: preserve last-good list */
            }
            if (result >= 0) {
                readableDirs |= 1 << (part * 3 + sub);
                available++;
                count = result;
            }
            scanned++;
        }
    }
    if (available > 0) {
        hddDvrPublish(candidate, count);
        hddDvrReadableDirs = readableDirs;
        LOG("[DVR] read-only scan: %d ISO(s), %d/%d readable directories\n", count, available, scanned);
    } else
        free(candidate); /* unavailable/transient read failure: retain last-good list */
}

static int hddPs2GameCount(void)
{
    return (int)gHddSupport.hdlGames.count + hddDvrGameCount;
}

static hdd_dvr_iso_t *hddActiveDvr(int id)
{
    id -= (int)gHddSupport.hdlGames.count;
    if (hddDvrGames == NULL || id < 0 || id >= hddDvrGameCount)
        return NULL;
    return &hddDvrGames[id];
}

static void hddDvrCleanUp(int keepMounts)
{
    hddDvrPublish(NULL, 0);
    hddDvrReadableDirs = 0;
    // Neutrino resets the IOP, but DVRP owns these mounts and its file handles.
    // Its LE phase opens the image using the supplied dvr_pfsN: path. Unmounting
    // here removes that namespace before it can obtain its persistent handle.
    if (keepMounts)
        return;
    for (int i = 0; i < 2; i++) {
        if (hddDvrMounted[i]) {
            if (fileXioUmount(i ? "dvr_pfs1:" : "dvr_pfs0:") >= 0)
                hddDvrMounted[i] = 0;
            else
                LOG("[DVR] unmount failed for partition %d; retain ownership for retry\n", i);
        }
    }
}

// How long the HDD VCD launch waits for the art worker to let go before it remounts pfs0: under it.
// Milliseconds (cacheCancelPendingImageLoadsTimed sleeps via DelayThread(1000), NOT util.c's delay(),
// whose "tick" is a ~0.25 s NOP spin). Generous because an un-abortable whole-file cover read on this
// device has been measured at several seconds, and the alternative is remounting under a live reader.
constexpr int HDD_ART_QUIESCE_MS = 2000;
// How long the menu thread waits for the I/O worker to go idle before it uses pfs0:/pfs1: or the VCD list the
// worker builds. The unbounded ioBlockOps wait used here before let one request stuck on a device freeze the menu
// for good. Ticks of ioBlockOpsTimed, about a quarter second each (see LAUNCH_IO_DRAIN_TICKS in opl.cpp): ~10 s.
constexpr int HDD_IO_DRAIN_TICKS = 40;

// Holds the I/O worker for the menu thread's HDD work. 1: the worker is idle and takes no new request until
// ioBlockOps(0) (a launch leaves it held: deinit takes over). 0: it did not go idle in time; nothing is held,
// nothing was started, and the user has been told. A launch must not start with I/O still in flight.
static int hddBlockIo(void)
{
    ioBlockOpsTimed(1, HDD_IO_DRAIN_TICKS);
    if (!ioHasPendingRequests())
        return 1;
    ioBlockOps(0);
    LOG("HDD: the I/O worker did not go idle in time; nothing was started\n");
    host::ui().msgBox(_l(_STR_HDD_OPL_PARTITION_BUSY), 0, NULL);
    return 0;
}

class HddSource: public GameSource
{
public:
    HddSource()
        : GameSource(HDD_MODE, 0, MODE_FLAG_COMPAT_DMA, MENU_MIN_INACTIVE_FRAMES, HDD_MODE_UPDATE_DELAY, GameSource::OMIT_DELETE | GameSource::CAP_LAUNCH_VCD | GameSource::CAP_ART_ARCHIVE_PATH | GameSource::CAP_LAUNCH_CUE | GameSource::CAP_ROW_VIEW | GameSource::CAP_SOURCE_ID | GameSource::CAP_SAVE_CUE_SETTINGS)
    {
    }

    void init(item_list_t *itemList) override;
    int needsUpdate(item_list_t *itemList) override;
    int update(item_list_t *itemList) override;
    int count(item_list_t *itemList) override;
    int rowView(item_list_t *itemList, int id) override;
    int sourceId(item_list_t *itemList, int id) override;
    int saveCueSettings(item_list_t *itemList, int id, const char *name, config_set_t *configSet) override;
    int ps1SaveDir(item_list_t *itemList, int id, const char *name, int *ember, char *directory, int directorySize,
                   char *partition, int partitionSize) override;
    void *game(item_list_t *itemList, int id) override;
    char *name(item_list_t *itemList, int id) override;
    int nameLength(item_list_t *itemList, int id) override;
    char *startup(item_list_t *itemList, int id) override;
    void rename(item_list_t *itemList, int id, char *newName) override;
    void launchVcd(item_list_t *itemList, const char *vcdName, config_set_t *configSet) override;
    void launch(item_list_t *itemList, int id, config_set_t *configSet) override;
    config_set_t *config(item_list_t *itemList, int id) override;
    void ps1Size(item_list_t *itemList, base_game_info_t *game, config_set_t *config) override;
    int image(item_list_t *itemList, char *folder, int isRelative, char *value, char *suffix, GSTEXTURE *resultTex, short psm) override;
    int textId(item_list_t *itemList) override;
    int iconId(item_list_t *itemList) override;
    void cleanUp(item_list_t *itemList, int exception) override;
    int checkVmc(item_list_t *itemList, char *name, int createSize) override;
    void shutdown(item_list_t *itemList) override;
    char *prefix(item_list_t *itemList) override;
    int artArchivePath(item_list_t *itemList, char *out, int outSize) override;
    void launchCue(item_list_t *itemList, const char *vcdName, config_set_t *configSet) override;
};

static HddSource *hddInstance()
{
    static HddSource *instance = NULL;
    alignas(HddSource) static unsigned char storage[sizeof(HddSource)];

    if (instance == NULL)
        instance = new (storage) HddSource();
    return instance;
}

// Settled PS2FS attempts that must ALL fail before Code 222 is shown. A drive still spinning up
// answers the ATA stack well before it will answer PS2FS, so a single refusal after the settle says
// nothing -- hardware shows PFS declining a few of these and then mounting normally. Reset by
// clearPfsDiagFailure() the moment the support stack latches.
constexpr int HDD_PFS_REPORT_AFTER_FAILURES = 3;

constexpr int HDD_PROBE_READ_FAILED = (-1);
constexpr int HDD_PROBE_TABLE_UNREADABLE = (-2);
int hddDetectNonSonyFileSystem(); // answers 0 (APA), 1 (MBR/GPT) or one of the two above; defined below

// HD Pro Kit is mapping the 1st word in ROM0 seg as a main ATA controller,
// The pseudo ATA controller registers are accessed (input/ouput) by writing
// an id to the main ATA controller
#define HDPROreg_IO8   (*(volatile unsigned char *)0xBFC00000)
#define CDVDreg_STATUS (*(volatile unsigned char *)0xBF40200A)

static int hddCheckHDProKit(void)
{
    int ret = 0;

    DIntr();
    ee_kmode_enter();
    // HD Pro IO start commands sequence
    HDPROreg_IO8 = 0x72;
    CDVDreg_STATUS = 0;
    HDPROreg_IO8 = 0x34;
    CDVDreg_STATUS = 0;
    HDPROreg_IO8 = 0x61;
    CDVDreg_STATUS = 0;
    u32 res = HDPROreg_IO8;
    CDVDreg_STATUS = 0;

    // check result
    if ((res & 0xff) == 0xe7) {
        // HD Pro IO finish commands sequence
        HDPROreg_IO8 = 0xf3;
        CDVDreg_STATUS = 0;
        ret = 1;
    }
    ee_kmode_exit();
    EIntr();

    if (ret)
        LOG("HDDSUPPORT HD Pro Kit detected!\n");

    return ret;
}

static int hddCheckOPLFolder(const char *mountPoint)
{
    DIR *dir;
    char path[32];
    int n;

    n = snprintf(path, sizeof(path), "%sOPL", mountPoint);
    if (n < 0 || n >= (int)sizeof(path))
        return 0;

    dir = opendir(path);
    if (dir != NULL) {
        closedir(dir);
        return 1;
    }

    if (mkdir(path, 0777) == 0)
        return 1;

    // A competing normal-folder creation can win the race. Treat that existing folder as success,
    // but never report a usable common-home target when the directory still cannot be opened.
    dir = opendir(path);
    if (dir == NULL)
        return 0;
    closedir(dir);
    return 1;
}

static int hddPartitionMountable(const char *partition)
{
    int ret;

    // Discovery is deliberately non-creating at the APA level: fileXioMount can only
    // attach an existing partition. Never probe availability with open(..., O_CREAT),
    // because hddN: is the raw APA namespace and O_CREAT means APA partition creation.
    fileXioUmount(hddPrefix);
    ret = fileXioMount(hddPrefix, partition, FIO_MT_RDWR);
    if (ret == 0)
        fileXioUmount(hddPrefix);

    return ret == 0;
}

const char *HddSupport::pfsDiagReasonName(hdd_pfs_diag_reason_t reason) const
{
    switch (reason) {
        case HDD_PFS_DIAG_REASON_HDD_CHECK_STATUS_1:
            return "HDD_CHECK_STATUS_1_UNFORMATTED";
        case HDD_PFS_DIAG_REASON_PS2FS_LOAD_FAILURE:
            return "PS2FS_LOAD_FAILURE";
        default:
            return "NONE";
    }
}

void HddSupport::logPfsDiagState(const char *action, const char *why) const
{
    LOG("[HDD PFS DIAG] action=%s why=%s reason=%s hddCheck=%d ps2fs=%d "
        "hddModulesLoaded=%u hddSupportModulesLoaded=%u gOPLPart=\"%s\" gHDDPrefix=\"%s\"\n",
        action, why, pfsDiagReasonName(pfsDiagReason), pfsDiagHddCheckResult,
        pfsDiagPs2fsResult, modulesLoaded, supportModulesLoaded, gOPLPart,
        gHDDPrefix != NULL ? gHDDPrefix : "<null>");
}

void HddSupport::armPfsDiagFailure(hdd_pfs_diag_reason_t reason, int hddCheckResult, int ps2fsResult)
{
    pfsDiagReason = reason;
    pfsDiagHddCheckResult = hddCheckResult;
    pfsDiagPs2fsResult = ps2fsResult;
    pfsDeferredFailed = 1;
    logPfsDiagState("arm", "support-load-failure");
}

void HddSupport::clearPfsDiagFailure(const char *why)
{
    logPfsDiagState("clear", why);
    pfsDeferredFailed = 0;
    pfsSettledFailures = 0; // PFS came up: the retries that failed before it were spin-up, not fault
    pfsDiagReason = HDD_PFS_DIAG_REASON_NONE;
    pfsDiagHddCheckResult = HDD_PFS_DIAG_NOT_RUN;
    pfsDiagPs2fsResult = HDD_PFS_DIAG_NOT_RUN;
}

// Diagnostic-build only, same rule as bdmDiagBootStage*: this publishes untranslated developer text
// to the boot status line that every other caller feeds through _l(). diagBootStageActive
// additionally scopes it to the bracket opened by diagLoadModulesReady(), so even a diagnostic
// build only narrates the ATA startup it was asked to narrate.
#ifdef __OPLDIAG
void HddSupport::diagBootStageBegin(const char *stage)
{
    char status[96];

    if (!diagBootStageActive)
        return;

    snprintf(status, sizeof(status), "BEGIN %s", stage);
    LOG("%s\n", status);
    host::ui().bootStatusStickyCopy(status);
}

void HddSupport::diagBootStageEnd(const char *stage, int result)
{
    char status[96];

    if (!diagBootStageActive)
        return;

    snprintf(status, sizeof(status), "END %s result=%d", stage, result);
    LOG("%s\n", status);
    host::ui().bootStatusStickyCopy(status);
}

void HddSupport::diagBootStageEndVoid(const char *stage)
{
    char status[96];

    if (!diagBootStageActive)
        return;

    snprintf(status, sizeof(status), "END %s", stage);
    LOG("%s\n", status);
    host::ui().bootStatusStickyCopy(status);
}
#else
void HddSupport::diagBootStageBegin(const char *stage)
{
    (void)stage;
}

void HddSupport::diagBootStageEnd(const char *stage, int result)
{
    (void)stage;
    (void)result;
}

void HddSupport::diagBootStageEndVoid(const char *stage)
{
    (void)stage;
}
#endif

void HddSupport::clearRecoveredErrors(void)
{
    // Do not blank an unrelated queued notification. These are the only messages emitted by this
    // support path, and each call is made only after the underlying APA/PFS check succeeded.
    host::app().clearErrorIf(_STR_HDD_NOT_CONNECTED_ERROR);
    host::app().clearErrorIf(_STR_HDD_NOT_FORMATTED_ERROR);
    host::app().clearErrorIf(_STR_HDD_UNAVAILABLE_ERROR);
    host::app().clearErrorIf(_STR_HDD_PFS_UNAVAILABLE_ERROR);
    host::app().clearErrorIf(_STR_HDD_APA_TABLE_UNREADABLE_ERROR);
}

void HddSupport::initModulesEntry()
{
    gHddSupport.initModules();
}

void HddSupport::initModules()
{
    retryQueued = 0;
    hddLoadModules();
    hddLoadSupportModules();

    // Existing-partitions-only discovery may legitimately fail closed. Do not dereference a
    // missing data home, and do not create any folders until a PFS partition is actually mounted.
    if (gHDDPrefix == NULL) {
        LOG("HDDSUPPORT InitModules: no existing PFS data home mounted\n");
        return;
    }

    // update Themes
    char path[256];
    snprintf(path, sizeof(path), "%sTHM", gHDDPrefix);
    thmAddElements(path, "/", 1);

    snprintf(path, sizeof(path), "%sLNG", gHDDPrefix);
    lngAddLanguages(path, "/", (*hddInstance()).mode);

    // Create normal OPL folders only inside the selected mounted PFS data home. A configured
    // existing APA partition owns its root; the canonical __common fallback owns __common/OPL/.
    // Never create an APA partition to obtain a home.
    sbCreateFolders(gHDDPrefix, 0);
}

int HddSupport::loadModules()
{
    int retLoadModule = HDD_PFS_DIAG_NOT_RUN;
    int retBdmModule = HDD_PFS_DIAG_NOT_RUN;
    int retXhddModule = HDD_PFS_DIAG_NOT_RUN;
    int retStatus = HDD_LOADMODULES_STATUS_UNK;

    LOG("[HDD STARTUP DIAG] hddLoadModules entry count=%u loaded=%u\n", modulesLoadCount, modulesLoaded);

#if defined(RIPTOPLITE) && !(LITE_HAS_APA || LITE_HAS_BDMHDD)
    // A RiptOPLite build for another device carries no HDD drivers (include/riptlite.h).
    (void)retLoadModule;
    (void)retBdmModule;
    (void)retXhddModule;
    (void)retStatus;
    return HDD_LOADMODULES_STATUS_ERROR;
#endif

    // The ATA modules are resident for the lifetime of this IOP generation. A readiness
    // probe is NOT a new DEV9 owner: all HDD entry points share the one sysInitDev9()
    // reference acquired by the first successful load. A prior non-terminal HDD-page
    // shutdown may have released the logical page latch, but did not stop DEV9.
    if (modulesLoaded) {
        modulesLoadCount = 1;
        retStatus = HDD_LOADMODULES_STATUS_ALREADYLOADED;
    } else if (modulesLoadCount == 0) {
        // Increment the load count as soon as possible to prevent thread scheduling from allowing another thread to
        // call into here and try to double load modules.
        modulesLoadCount = 1;

        // DEV9 must be loaded, as HDD.IRX depends on it. Even if not required by the I/F (i.e. HDPro)
        diagBootStageBegin("HDD:DEV9");
        int dev9Ready = sysInitDev9();
        diagBootStageEndVoid("HDD:DEV9");
        if (!dev9Ready) {
            sysShutdownDev9();
            modulesLoadCount = 0;
            host::app().setError(_STR_HDD_NOT_CONNECTED_ERROR, ERROR_HDD_IF_NOT_DETECTED);
            return HDD_LOADMODULES_STATUS_ERROR;
        }

        // try to detect HD Pro Kit (not the connected HDD),
        // if detected it loads the specific ATAD module
        diagBootStageBegin("HDD:HDPRO-PROBE");
        hdProKitDetected = hddCheckHDProKit();
        diagBootStageEnd("HDD:HDPRO-PROBE", hdProKitDetected);
        if (hdProKitDetected) {
            LOG("[ATAD_HDPRO]:\n");
            diagBootStageBegin("HDD:ATAD-HDPRO");
            retLoadModule = sysLoadModuleBuffer(&hdpro_atad_irx, size_hdpro_atad_irx, 0, NULL);
            diagBootStageEnd("HDD:ATAD-HDPRO", retLoadModule);
            LOG("[XHDD]:\n");
            diagBootStageBegin("HDD:XHDD-HDPRO");
            retXhddModule = sysLoadModuleBuffer(&xhdd_irx, size_xhdd_irx, 6, (char *)"-hdpro");
            diagBootStageEnd("HDD:XHDD-HDPRO", retXhddModule);
        } else {
            LOG("[BDM]:\n");
            diagBootStageBegin("HDD:BDM");
            retBdmModule = sysLoadModuleBuffer(&bdm_irx, size_bdm_irx, 0, NULL);
            diagBootStageEnd("HDD:BDM", retBdmModule);
            LOG("[ATAD]:\n");
            diagBootStageBegin("HDD:ATAD");
            retLoadModule = sysLoadModuleBuffer(&ps2atad_irx, size_ps2atad_irx, 0, NULL);
            diagBootStageEnd("HDD:ATAD", retLoadModule);
            LOG("[XHDD]:\n");
            diagBootStageBegin("HDD:XHDD");
            retXhddModule = sysLoadModuleBuffer(&xhdd_irx, size_xhdd_irx, 0, NULL);
            diagBootStageEnd("HDD:XHDD", retXhddModule);
        }

        if (retLoadModule < 0) {
            LOG("HDD: No HardDisk Drive detected.\n");
            host::app().setError(_STR_HDD_NOT_CONNECTED_ERROR, ERROR_HDD_IF_NOT_DETECTED);
            retStatus = HDD_LOADMODULES_STATUS_ERROR;
            // Make the failure RETRYABLE. Leaving the count consumed turned one bad first probe into a
            // whole-session poison: every later call took the else branch and returned BUSYLOADING(2),
            // which the >= 0 caller tests read as SUCCESS while nothing was loaded -- so the APA page
            // sat silently empty under BOTH Auto and Manual (Vapor's report; the drive lists fine in
            // wOPL/upstream because their earliest callers run at tab entry, when the drive is ready --
            // our fork adds boot-time callers like bdmResolveBootDir's ATA escalation, seconds after
            // power-on). sysInitDev9/sysLoadModuleBuffer are safe to re-run; a later caller (e.g. the
            // HDD tab) now gets a real second attempt instead of a poisoned latch.
            //
            // Release the dev9 reference taken above before clearing the count, or the retry that this
            // line exists to permit takes a SECOND one and never gives either back. dev9 is refcounted
            // and shared with ETH/UDPBD, so an inflated count means a later teardown can never power
            // dev9 down. The UDPBD arm in bdmsupport.c already pairs its init/shutdown this way; this
            // arm did not, and rebuild-153's device-refresh bump made the retry more frequent.
            sysShutdownDev9();
            modulesLoadCount = 0;
        } else {
            retStatus = HDD_LOADMODULES_STATUS_NOERROR;
            modulesLoaded = 1;
            // Settle ~1 s after a FRESH ATA-stack load before anyone probes xhdd0: or loads ps2hdd.
            // Every working reference does this: NHDDL sleeps 1 s after ata_bd ("prevents ps2hdd from
            // hanging") and POPSLoader settles 1 s around ata_bd as well. Our earliest callers run
            // seconds after power-on (APA boot-identity config resolution), so the very first
            // ATA_DEVCTL_READ_PARTITION_SECTOR probe / ps2hdd init can otherwise race a drive that is
            // still spinning up. Runs once per load generation: the dedupe branch above never gets here.
            diagBootStageBegin("HDD:SETTLE");
            DelayThread(1000 * 1000);
            diagBootStageEndVoid("HDD:SETTLE");
        }
    } else {
        // Another caller is still loading the first ATA generation. Do not acquire
        // a reference or claim success until it publishes modulesLoaded.
        retStatus = HDD_LOADMODULES_STATUS_BUSYLOADING;
    }

    LOG("[HDD STARTUP DIAG] hddLoadModules exit count=%u loaded=%u ret=%d bdm=%d atad=%d xhdd=%d\n",
        modulesLoadCount, modulesLoaded, retStatus, retBdmModule, retLoadModule, retXhddModule);
    return retStatus;
}

int HddSupport::diagLoadModulesReady()
{
    int result;

    diagBootStageActive = 1;
    diagBootStageBegin("HDD:READY");
    LOG("[HDD STARTUP DIAG] hddLoadModulesReady entry count=%u loaded=%u\n", modulesLoadCount, modulesLoaded);
    result = hddLoadModulesReady();
    LOG("[HDD STARTUP DIAG] hddLoadModulesReady exit count=%u loaded=%u result=%d\n",
        modulesLoadCount, modulesLoaded, result);
    diagBootStageEnd("HDD:READY", result);
    diagBootStageActive = 0;

    return result;
}

// The deferred-retry/report block of the list update (moved out of HddSource::update): retry the
// support stack when the base ATA stack is resident, then toast Code 222/402 once a failure persists
// across enough settled attempts.
void HddSupport::settleSupportRetry()
{
    if (!supportModulesLoaded || gHDDPrefix == NULL) {
        // Only chase the support stack when the base modules are actually resident -- calling it
        // anyway made a failed base load toast TWICE (base failure + the doomed non-Sony probe's)
        // on the first pass (Gemini + CodeRabbit review of #249, vetted). A loaded module stack
        // with no data mount is also retryable: Step-209 deliberately separates those lifetimes.
        // WHETHER THE RETRY ACTUALLY RAN decides whether a failure is reportable. loadModules
        // stamps modulesLoadCount=1 on ENTRY -- before sysInitDev9, before the ATAD load, and
        // before the 1 s settle, all of which run on the io worker. So the guard at the top of the
        // update stops firing almost immediately, while the base stack is still coming up, and
        // hddLoadModulesReady() correctly answers BUSYLOADING -> false for that whole window.
        //
        // Without this flag the code then fell through to the toast having attempted NOTHING, and
        // announced it as "settled-update-retry-still-failed" -- which is why Code 222 appeared on
        // consoles whose APA worked perfectly a moment later. A base stack that is still loading is
        // not evidence of anything; say nothing until it is actually resident.
        int baseReady = hddLoadModulesReady();
        if (baseReady)
            hddLoadSupportModules();
        // Deferred Code 222: early boot probes never toast; a settled retry that really ran may.
        if (supportModulesLoaded) {
            clearPfsDiagFailure("update-retry-loaded-support");
            supportErrToasted = 0;
            clearRecoveredErrors();
        } else if (baseReady && pfsDeferredFailed && !supportErrToasted) {
            // ONE FAILED ATTEMPT IS NOT EVIDENCE OF A DEAD DRIVE. Gating on baseReady stopped us
            // reporting a retry that never ran, but it still reported the FIRST settled retry that
            // failed -- and hardware says PFS can decline several of those and then mount fine, so
            // the box appeared on consoles whose APA worked seconds later. The 1 s post-ATAD settle
            // is a floor, not a guarantee: a drive that is still spinning up answers the ATA stack
            // long before it will answer PS2FS.
            //
            // So require the failure to PERSIST across a few settled attempts. Each pass through
            // here is a genuine retry (hddLoadSupportModules ran and did not latch), and the success
            // arm above resets the count, so this only fires when PFS has really refused to come up.
            if (++pfsSettledFailures >= HDD_PFS_REPORT_AFTER_FAILURES) {
                if (pfsDiagReason == HDD_PFS_DIAG_REASON_HDD_CHECK_STATUS_1) {
                    // ps2hdd itself rejected the APA table (apaGetFormat), and its status is latched
                    // for the session. That is not a PFS problem, and "PFS support unavailable" hid
                    // the one thing that matters: the drive is there and must not be formatted.
                    logPfsDiagState("emit-code-402", "settled-retries-exhausted");
                    host::app().setError(_STR_HDD_APA_TABLE_UNREADABLE_ERROR, ERROR_HDD_APA_TABLE_UNREADABLE);
                } else {
                    logPfsDiagState("emit-code-222", "settled-retries-exhausted");
                    host::app().setErrorDetail(_STR_HDD_PFS_UNAVAILABLE_ERROR, ERROR_HDD_MODULE_PFS_FAILURE,
                                               pfsDiagReasonName(pfsDiagReason));
                }
                supportErrToasted = 1;
            } else {
                logPfsDiagState("defer-code-222", "settled-retry-failed-below-threshold");
            }
        }
    } else {
        // Successful path also clears any prior deferred failure.
        if (pfsDeferredFailed) {
            clearPfsDiagFailure("update-found-support-already-ready");
            supportErrToasted = 0;
            clearRecoveredErrors();
        }
    }
}

// Validate an APA header without ps2hdd: the "APA" magic plus the header checksum, per ps2sdk
// apaCheckSum. The non-GPT driver sums all 255 words after the checksum (the whole 1 KB header);
// GPT-capable formatters seal the __mbr over the first sector only (127 words). Accept either, so
// this probe never calls a validly sealed table unreadable. (Disks that actually carry a GPT header
// at LBA 1 are classified as GPT before this is consulted.)
static int hddApaHeaderValid(const u8 *pSectorData)
{
    const u32 *pWords = (const u32 *)pSectorData;
    u32 sum = 0;
    int i;

    if (memcmp(pSectorData + 4, "APA", 3) != 0)
        return 0;

    for (i = 1; i < 128; i++)
        sum += pWords[i];
    if (sum == pWords[0])
        return 1;

    for (i = 128; i < 256; i++)
        sum += pWords[i];

    return sum == pWords[0];
}

// Returns 0 for APA, 1 for MBR/GPT, HDD_PROBE_READ_FAILED when the drive did not answer, and
// HDD_PROBE_TABLE_UNREADABLE when it answered but LBA 0-1 hold no valid APA header and no MBR/GPT
// either. The last one is exactly what a damaged APA table looks like: the drive is there, every
// game may still be on it, and the one thing the user must not do is format it.
int hddDetectNonSonyFileSystem()
{
    int result = HDD_PROBE_READ_FAILED;
    // Allocate memory for storing data for the first two sectors.
    u8 *pSectorData = (u8 *)malloc(512 * 2);
    if (pSectorData == NULL) {
        LOG("hddDetectNonSonyFileSystem: failed to allocate scratch memory\n");
        return HDD_PROBE_READ_FAILED;
    }

    // Trying to load the APA/PFS irx modules when a non-sony formatted HDD is connected (ie: MBR/GPT  w/ exFAT) runs
    // the risk of corrupting the HDD. To avoid that get the first two sectors and perform some sanity checks. If
    // we reasonably suspect the disk is not APA formatted bail out from loading the sony fs irx modules.
    result = fileXioDevctl("xhdd0:", ATA_DEVCTL_READ_PARTITION_SECTOR, NULL, 0, pSectorData, 512 * 2);
    if (result < 0) {
        LOG("hddDetectNonSonyFileSystem: failed to read data from hdd %d\n", result);
        free(pSectorData);
        return HDD_PROBE_READ_FAILED;
    }

    // Check for a valid APA header FIRST, and only treat MBR/GPT evidence as decisive when no valid
    // APA header exists. The MBR test used to win: but a modern formatter (ps2sdk's GPT-capable
    // ps2hdd, PC-side POPS/HDL partition tools) legitimately stamps a protective/residual 0x55AA at
    // bytes 510-511 of the __mbr header while the sector is STILL a fully valid, checksummed APA
    // header. Such a drive was misclassified as MBR and ps2hdd never loaded -- silently (that branch
    // raises no error by design), leaving the APA page empty with zero HDL/PFS content while ATA
    // itself worked fine. The checksummed APA magic is far stronger evidence than two signature
    // bytes; a genuine exFAT/MBR/GPT drive has no valid APA header and still bails below.
    //
    // One exception comes first: a GPT header at LBA 1. That is a GPT/APA hybrid, laid out for a
    // GPT-capable APA driver (error records at LBA 34, GPT entries over LBA 2-33). The APA driver
    // this loader embeds is not built with GPT support and rejects such a table, so loading it would
    // only earn a false "table cannot be read" (402) on a healthy disk. Treat it like any GPT disk:
    // silent, APA stack never loaded, the BDM side free to mount its GPT volumes.
    if (strncmp((const char *)&pSectorData[0x200], "EFI PART", 8) == 0) {
        LOG("hddDetectNonSonyFileSystem: found GPT partition data (GPT/APA hybrids are not supported)\n");
        result = 1;
    } else if (memcmp((const char *)&pSectorData[4], "APA", 3) == 0) {
        if (hddApaHeaderValid(pSectorData)) {
            // Found APA partition type.
            LOG("hddDetectNonSonyFileSystem: found APA partition data\n");
            result = 0;
        } else {
            // APA magic with a BAD checksum: fail closed. Do not let an accompanying 0x55AA
            // reclassify a possibly-corrupt APA drive as safe-to-ignore MBR media either.
            LOG("hddDetectNonSonyFileSystem: APA magic present but header checksum invalid\n");
            result = HDD_PROBE_TABLE_UNREADABLE;
        }
    } else if (pSectorData[0x1FE] == 0x55 && pSectorData[0x1FF] == 0xAA) {
        // Found MBR partition type.
        LOG("hddDetectNonSonyFileSystem: found MBR partition data\n");
        result = 1;
    } else {
        // Even though we didn't find evidence of non-APA partition data, if we load the APA irx module
        // it will write to the drive and potentially corrupt any data that might be there.
        LOG("hddDetectNonSonyFileSystem: partition data not recognized\n");
        result = HDD_PROBE_TABLE_UNREADABLE;
    }

    // Cleanup and return.
    free(pSectorData);
    return result;
}

// First sector past the APA reserved area (__mbr, partition table, error records, journal). Same bound
// as the atad BDM write fence: no FAT/exFAT volume on a hybrid disk can start below it.
#define HDD_APA_RESERVED_SECTORS 0x40000

// An "APA-Jail" style hybrid (PSBBN Definitive and similar): sector 0 is a valid, checksummed APA header
// AND a DOS MBR whose table carries a FAT/exFAT partition beyond the APA reserved area. Official OPL's
// probe sees the MBR first and treats such a disk purely as BDM/exFAT, which is where its own settings,
// games, CFG and ART live; the APA side holds only launchers. A residual 0x55AA on a plain APA disk
// (GPT-capable formatters) carries no such entry and stays plain APA.
//
// Read-only: the same two-sector xhdd0: read as hddDetectNonSonyFileSystem, no ps2hdd. The caller must
// already have the ATA stack loaded (hddLoadModules).
int hddIsApaMbrHybrid(void)
{
    int hybrid = 0;
    u8 *pSectorData = (u8 *)malloc(512 * 2);

    if (pSectorData == NULL)
        return 0;

    if (fileXioDevctl("xhdd0:", ATA_DEVCTL_READ_PARTITION_SECTOR, NULL, 0, pSectorData, 512 * 2) >= 0 &&
        memcmp(pSectorData + 4, "APA", 3) == 0 && hddApaHeaderValid(pSectorData) &&
        pSectorData[0x1FE] == 0x55 && pSectorData[0x1FF] == 0xAA) {
        for (int i = 0; i < 4 && !hybrid; i++) {
            const u8 *entry = pSectorData + 0x1BE + i * 16;
            u32 start = entry[8] | (entry[9] << 8) | (entry[10] << 16) | ((u32)entry[11] << 24);
            u32 count = entry[12] | (entry[13] << 8) | (entry[14] << 16) | ((u32)entry[15] << 24);

            if (count == 0 || start < HDD_APA_RESERVED_SECTORS)
                continue;

            switch (entry[4]) {
                case 0x01: // FAT12
                case 0x04: // FAT16 < 32 MB
                case 0x06: // FAT16
                case 0x07: // exFAT (shared with NTFS)
                case 0x0B: // FAT32 CHS
                case 0x0C: // FAT32 LBA
                case 0x0E: // FAT16 LBA
                    hybrid = 1;
                    break;
                default:
                    break;
            }
        }
    }

    free(pSectorData);
    if (hybrid)
        LOG("HDD: APA+MBR hybrid disk (FAT/exFAT partition beside APA)\n");
    return hybrid;
}

// Bring up only the APA/PFS support needed for a read-only pfs1: probe. This intentionally does
// not discover, mount, or create the persistent pfs0: OPL data home: Settings uses it to validate
// an already-existing selector target without changing the live data-home state.
int HddSupport::loadCoreSupportModules()
{
    static char hddarg[] = "-o"
                           "\0"
                           "4"
                           "\0"
                           "-n"
                           "\0"
                           "20";
    // No leading "\0": LOADFILE already supplies argv[0] ("LBbyEE") for buffer loads, so the first
    // string here is argv[1]. PFS stops parsing at the first token that doesn't start with '-', so a
    // leading empty string silently discarded EVERY option below (upstream OPL carries the same dead
    // byte) -- leaving PFS at its defaults (-m 1, -o 2, -n 8) and making the pfs1: scan mount fail.
    static char pfsarg[] = "-m" // max mounts: keep pfs0: on OPL data while pfs1: scans POPS partitions
                           "\0"
                           "2"
                           "\0"
                           "-o" // max open
                           "\0"
                           "10" // Default value: 2
                           "\0"
                           "-n" // Number of buffers
                           "\0"
                           "40"; // Default value: 8 | Max value: 127
    int ret;
    int nonSony;

    LOG("HDDSUPPORT LoadSupportModules\n");

#if defined(RIPTOPLITE) && !(LITE_HAS_APA || LITE_HAS_BDMHDD)
    // A RiptOPLite build for another device carries no HDD drivers (include/riptlite.h). Without this,
    // a settings or boot-home path reaching the APA support stack probes a drive it cannot read and
    // shows "HDD not detected".
    return 0;
#endif

    // ALREADY PROVEN -- do not re-litigate it. The non-Sony probe below exists to avoid loading APA
    // modules onto a non-APA drive, which is a one-time question: if supportModulesLoaded is set
    // then ps2hdd and PS2FS are up, and that cannot have happened on a drive this probe would
    // reject. Re-running it on every call re-asks a settled question against a live drive, and
    // hddDetectNonSonyFileSystem() answers -1 on a transient devctl error (busy bus, drive mid-seek)
    // as well as >0 on a coexisting exFAT/MBR signature. Either one made this return 0 while APA was
    // demonstrably working -- which is how the APA data-home selector came to report failure on a
    // console that was browsing HDD games at the time.
    //
    // Placed above the probe, not merged into the existing !supportModulesLoaded guard below,
    // because that guard only covers the module loads -- the probe already ran by the time it is
    // reached.
    if (supportModulesLoaded)
        return 1;

    // Check if the drive contains MBR/GPT partition data before we load the APA/PFS modules. If the drive is not
    // APA then loading the APA irx modules can corrupt the drive as it will try to write APA partition data.
    nonSony = hddDetectNonSonyFileSystem();
    if (nonSony != 0) {
        // Drive is MBR/GPT style, or unknown, bail out or risk corrupting the drive.
        LOG("HDDSUPPORT LoadSupportModules bailing out early (%d)...\n", nonSony);
        // A PROBE FAILURE (-1: the xhdd0: partition-sector devctl errored -- drive not ready, module
        // missing, transient bus fault) was completely SILENT: no error box, no list, an APA page that
        // just looks like a dead drive for the whole session. Surface it. The 1 (genuine MBR/GPT/exFAT)
        // branch stays silent on purpose -- that is the NORMAL coexistence case for BDM-HDD users and
        // must not toast at every boot.
        //
        // A drive that ANSWERED but carries no recognizable table gets its own message. "Not detected"
        // is false there, and it is the wording that sends people to delete configs, re-run tools and
        // eventually reformat a disk whose games are all still on it.
        if (nonSony == HDD_PROBE_TABLE_UNREADABLE && !supportErrToasted) {
            host::app().setError(_STR_HDD_APA_TABLE_UNREADABLE_ERROR, ERROR_HDD_APA_TABLE_UNREADABLE);
            supportErrToasted = 1;
        } else if (nonSony < 0 && !supportErrToasted) {
            host::app().setError(_STR_HDD_NOT_CONNECTED_ERROR, ERROR_HDD_NOT_DETECTED);
            supportErrToasted = 1;
        } else if (nonSony > 0) {
            // A recognized MBR/GPT/exFAT disk is normal BDM territory, not an APA formatting
            // failure. It also proves a prior transient APA probe error is stale.
            supportErrToasted = 0;
            clearRecoveredErrors();
        }
        return 0;
    }

    if (!supportModulesLoaded) {
        LOG("[HDD]:\n");
        ret = sysLoadModuleBuffer(&ps2hdd_irx, size_ps2hdd_irx, sizeof(hddarg), hddarg);
        if (ret < 0) {
            LOG("HDD: No HardDisk Drive detected.\n");
            if (!supportErrToasted) {
                host::app().setError(_STR_HDD_NOT_CONNECTED_ERROR, ERROR_HDD_MODULE_HDD_FAILURE);
                supportErrToasted = 1;
            }
            return 0;
        }

        // hddCheck distinguishes a connected formatted APA disk (0), a genuinely unformatted one
        // (1), an unusable drive (2), and no usable drive (<0). Only status 1 earns the specific
        // "not formatted" wording; a PFS module/load or selected-data-home problem is not proof of
        // that condition.
        ret = hddCheck();
        if (ret < 0) {
            LOG("HDD: No HardDisk Drive detected.\n");
            if (!supportErrToasted) {
                host::app().setError(_STR_HDD_NOT_CONNECTED_ERROR, ERROR_HDD_NOT_DETECTED);
                supportErrToasted = 1;
            }
            return 0;
        }
        if (ret == 1) {
            LOG("HDD: APA status reports an unformatted drive.\n");
            supportErrToasted = 0;
            armPfsDiagFailure(HDD_PFS_DIAG_REASON_HDD_CHECK_STATUS_1, ret, HDD_PFS_DIAG_NOT_RUN);
            return 0;
        }
        if (ret == 2) {
            LOG("HDD: APA status reports an unavailable drive.\n");
            if (!supportErrToasted) {
                host::app().setError(_STR_HDD_UNAVAILABLE_ERROR, ERROR_HDD_NOT_DETECTED);
                supportErrToasted = 1;
            }
            return 0;
        }

        LOG("[PS2FS]:\n");
        ret = sysLoadModuleBuffer(&ps2fs_irx, size_ps2fs_irx, sizeof(pfsarg), pfsarg);
        if (ret < 0) {
            LOG("HDD: PFS support module failed to load.\n");
            supportErrToasted = 0;
            armPfsDiagFailure(HDD_PFS_DIAG_REASON_PS2FS_LOAD_FAILURE, 0, ret);
            return 0;
        }

        supportModulesLoaded = 1;
        clearPfsDiagFailure("core-support-load-succeeded");
        supportErrToasted = 0;
        clearRecoveredErrors();
        LOG("HDDSUPPORT modules loaded\n");
    }

    return 1;
}

void HddSupport::findOplPartition()
{
    config_set_t *config;
    char name[64] = {0};
    char candidate[sizeof(gOPLPart)];
    const char *label;

    /* ORDER OF PREFERENCE, and the middle two are deliberately swapped from what this used to do:
     *
     *   1. an explicit conf_hdd.cfg selection  -- a stated choice outranks any default
     *   2. an existing +OPL partition          -- PREFERRED default
     *   3. __common                            -- fallback
     *   4. nothing: fail closed
     *
     * +OPL used to sit at 3 and __common at 2, so a drive that has both silently landed on __common
     * and the only route to +OPL was the Settings row -- which is exactly the path that has been
     * failing. Preferring the partition the user actually created means the common case needs no
     * setting at all.
     *
     * Discovery still never manufactures a partition, resizes one, or writes raw hdd0: metadata.
     * Every branch below only MOUNTS something that already exists, and the last one gives up
     * rather than create anything. */
    int commonAvailable = 0;

    oplHomeAutoPlus = 0;
    fileXioUmount(hddPrefix);
    if (fileXioMount(hddPrefix, "hdd0:__common", FIO_MT_RDONLY) == 0) {
        config = configAlloc(0, NULL, "pfs0:OPL/conf_hdd.cfg");
        if (config != NULL) {
            if (configRead(config))
                configGetStrCopy(config, "hdd_partition", name, sizeof(name));
            configFree(config);
        }
        fileXioUmount(hddPrefix);

        if (name[0] != '\0') {
            // The historical value is a bare APA ID (for example +OPL). Accept an hdd0:
            // spelling too, but never silently redirect this drive's owner to hdd1.
            if (!strncmp(name, "hdd0:", 5))
                label = name + 5;
            else if (!strncmp(name, "hdd", 3))
                label = NULL;
            else
                label = name;

            // conf_hdd.cfg names one APA partition label, not a raw hdd device or a PFS path.
            // Reject delimiters and an empty/oversized label before passing anything to the mount
            // RPC, so an invalid redirect can only select the documented __common fallback.
            if (label == NULL || label[0] == '\0' || strlen(label) > APA_IDMAX ||
                strpbrk(label, ":/\\") != NULL)
                candidate[0] = '\0';
            else
                snprintf(candidate, sizeof(candidate), "hdd0:%s", label);

            if (candidate[0] != '\0' && hddPartitionMountable(candidate)) {
                snprintf(gOPLPart, sizeof(gOPLPart), "%s", candidate);
                LOG("HDD: using configured existing data partition %s\n", gOPLPart);
                return;
            }
            LOG("HDD: configured data partition %s is unavailable; ignoring it\n", name);
        }

        // __common mounted but named nothing usable. Record that it is available and keep going --
        // +OPL is preferred below when it exists. The successful mount above is already all the
        // proof this needs; do not remount merely to rediscover the same topology.
        commonAvailable = 1;
    }

    // PREFERRED DEFAULT: an existing +OPL. It owns its PFS root directly, so the mounted data
    // prefix is pfs0:. Still an automatic effective choice, not a request to write conf_hdd.cfg or
    // to create an APA partition -- taken only when the partition is already there and mountable.
    if (hddPartitionMountable("hdd0:+OPL")) {
        snprintf(gOPLPart, sizeof(gOPLPart), "hdd0:+OPL");
        oplHomeAutoPlus = 1;
        LOG("HDD: using existing +OPL data home (preferred over __common)\n");
        return;
    }

    // Fallback: the canonical __common/OPL/ layout, already proven mountable above.
    if (commonAvailable) {
        snprintf(gOPLPart, sizeof(gOPLPart), "hdd0:__common");
        LOG("HDD: no +OPL partition; using canonical __common/OPL/ fallback\n");
        return;
    }

    // Nothing suitable exists. Leave the data partition unresolved and fail closed.
    gOPLPart[0] = '\0';
    LOG("HDD: no existing PFS data partition is available; refusing to create one\n");
}

int HddSupport::getLiveOplHomeSelection()
{
    if (strcmp(gOPLPart, "hdd0:+OPL") == 0)
        return HDD_OPL_HOME_PLUS;
    if (strcmp(gOPLPart, "hdd0:__common") == 0)
        return HDD_OPL_HOME_COMMON;
    return -1;
}

int HddSupport::getOplHomeSelection()
{
    if (oplHomePending >= 0)
        return oplHomePending;
    if (oplHomeCommitted >= 0)
        return oplHomeCommitted;

    int live = getLiveOplHomeSelection();
    return live >= 0 ? live : HDD_OPL_HOME_COMMON;
}

int HddSupport::resolveLiveOplDataPath(const char *relativePath, char *out, int outSize)
{
    int fd;
    const char *rel = relativePath;

    if (out == NULL || outSize <= 0 || rel == NULL)
        return 0;
    out[0] = '\0';

    if (!modulesLoaded && !hddLoadModulesReady())
        return 0;
    hddLoadSupportModules();
    if (gHDDPrefix == NULL)
        return 0;

    while (*rel == '/' || *rel == '\\')
        rel++;

    if (snprintf(out, outSize, "%s%s", gHDDPrefix, rel) >= outSize) {
        out[0] = '\0';
        return 0;
    }
    fd = open(out, O_RDONLY);
    if (fd >= 0) {
        close(fd);
        return 1;
    }

    // __common uses pfs0:OPL/ as OPL's data-home prefix, but legacy core installs may live at
    // that same already-mounted partition's root. This is still the live pfs0: mount; no APA
    // partition is selected, remounted, or guessed here.
    if (strcmp(gHDDPrefix, "pfs0:") != 0) {
        if (snprintf(out, outSize, "pfs0:/%s", rel) >= outSize) {
            out[0] = '\0';
            return 0;
        }
        fd = open(out, O_RDONLY);
        if (fd >= 0) {
            close(fd);
            return 1;
        }
    }

    out[0] = '\0';
    return 0;
}

int HddSupport::oplHomeSelectionNeedsTargetSave()
{
    int selection = getOplHomeSelection();

    if (oplHomePending < 0 && oplHomeCommitted < 0)
        return 0;

    return selection == HDD_OPL_HOME_PLUS ? strcmp(gOPLPart, "hdd0:+OPL") != 0 : strcmp(gOPLPart, "hdd0:__common") != 0;
}

// Settings probes use pfs1:, never pfs0:. The latter is the persistent OPL data-home mount and
// remounting it under live readers is both unsafe and unnecessary just to prove an APA partition
// already exists.
static int hddPartitionMountableAt(const char *mountPoint, const char *partition, int flags)
{
    int ret;

    fileXioUmount(mountPoint);
    ret = fileXioMount(mountPoint, partition, flags);
    if (ret == 0)
        fileXioUmount(mountPoint);

    return ret == 0;
}

int HddSupport::mountSelectedOplHome(char *prefix, int prefixLen)
{
    const char *partition;
    const char *selectedPrefix;
    int selection;
    int n;

    if (prefix == NULL || prefixLen <= 0)
        return 0;
    prefix[0] = '\0';

    selection = getOplHomeSelection();
    if (oplHomePending < 0 && oplHomeCommitted < 0)
        return 0;
    if (!modulesLoaded || !loadCoreSupportModules())
        return 0;

    partition = selection == HDD_OPL_HOME_PLUS ? "hdd0:+OPL" : "hdd0:__common";
    fileXioUmount("pfs1:");
    if (fileXioMount("pfs1:", partition, FIO_MT_RDWR) < 0)
        return 0;

    if (selection == HDD_OPL_HOME_COMMON) {
        if (!hddCheckOPLFolder("pfs1:")) {
            fileXioUmount("pfs1:");
            return 0;
        }
        selectedPrefix = "pfs1:OPL/";
    } else {
        selectedPrefix = "pfs1:";
    }

    n = snprintf(prefix, prefixLen, "%s", selectedPrefix);
    if (n < 0 || n >= prefixLen) {
        fileXioUmount("pfs1:");
        prefix[0] = '\0';
        return 0;
    }

    return 1;
}

int HddSupport::commitOplHomeSelection()
{
    config_set_t *config = NULL;
    const char *path = "pfs1:OPL/conf_hdd.cfg";
    int fd;
    int exists;
    int result = 0;

    if (oplHomePending < 0)
        return 1;

    // An automatic +OPL home has no __common control file. The active pfs0: mount proves the
    // staged effective choice, so commit it as a fileless no-op without probing or writing
    // __common. This preserves the no-__common topology across ordinary Settings saves.
    if (!modulesLoaded)
        return 0;
    if (!loadCoreSupportModules())
        return 0;
    if (oplHomePending == HDD_OPL_HOME_PLUS && oplHomeAutoPlus &&
        !strcmp(gOPLPart, "hdd0:+OPL") && gHDDPrefix != NULL) {
        oplHomeCommitted = oplHomePending;
        oplHomePending = -1;
        return 1;
    }

    // Re-prove the common owner at commit time. No raw APA operation, partition creation, or pfs0:
    // remount is involved; this is only a bounded pfs1: read/write mount of an existing partition.
    if (!hddPartitionMountableAt("pfs1:", "hdd0:__common", FIO_MT_RDWR))
        return 0;

    if (fileXioMount("pfs1:", "hdd0:__common", FIO_MT_RDWR) < 0)
        return 0;

    fd = open(path, O_RDONLY);
    exists = fd >= 0;
    if (fd >= 0)
        close(fd);

    // A missing selector already means __common/OPL/. Keep that default fileless; only an
    // explicit +OPL selection needs to materialize conf_hdd.cfg.
    if (!exists && oplHomePending == HDD_OPL_HOME_COMMON)
        result = 1;
    else
        config = configAlloc(0, NULL, (char *)path);
    if (config != NULL) {
        // A present-but-unreadable file is user data, not an invitation to replace it with a new
        // selector. A missing file is the normal common-home default and can be born only for an
        // explicit +OPL choice.
        if (!exists || configRead(config)) {
            if (oplHomePending == HDD_OPL_HOME_PLUS)
                configSetStr(config, "hdd_partition", "+OPL");
            else
                configRemoveKey(config, "hdd_partition");

            result = configWrite(config) > 0;
        }
        configFree(config);
    }

    fileXioUmount("pfs1:");
    if (result) {
        oplHomeCommitted = oplHomePending;
        oplHomePending = -1;
    }
    return result;
}

// createCommonHome: make __common/OPL/ when __common is the data partition and the folder is missing.
// Right when OPL will USE that home (the APA page, an APA settings save); wrong for a mere look.
static void hddMountSupportHome(int createCommonHome)
{
    int ret;

    if (!gHddSupport.loadCoreSupportModules())
        return;

    // The modules and the persistent pfs0: data mount have separate lifetimes. If an
    // existing partition was temporarily unavailable, keep the modules loaded and retry
    // discovery/mount on a later call instead of poisoning the session or reloading IRXes.
    if (gHDDPrefix != NULL)
        return;

    if (gOPLPart[0] == '\0')
        gHddSupport.findOplPartition();

    if (gOPLPart[0] == '\0') {
        // HDL/VCD enumeration can still work without a persistent OPL data home. A missing or
        // stale redirect is not evidence that the APA disk is unformatted, so retry discovery
        // later without poisoning the user with a false formatting warning.
        gHddSupport.supportErrToasted = 0;
        return;
    }

    fileXioUmount(hddPrefix);
    ret = fileXioMount(hddPrefix, gOPLPart, FIO_MT_RDWR);

    // A configured data partition may disappear or cease to mount. Never respond by
    // creating/reformatting APA metadata. An automatic +OPL home was chosen because __common
    // was unavailable, so fail closed rather than probing it again. An explicit redirect keeps
    // the established existing-__common fallback.
    if (ret < 0 && strcmp(gOPLPart, "hdd0:__common") != 0 && !gHddSupport.oplHomeAutoPlus) {
        LOG("HDD: could not mount %s (%d); trying existing __common/OPL/ fallback\n", gOPLPart, ret);
        fileXioUmount(hddPrefix);
        ret = fileXioMount(hddPrefix, "hdd0:__common", FIO_MT_RDWR);
        if (ret == 0)
            snprintf(gOPLPart, sizeof(gOPLPart), "hdd0:__common");
    }

    if (ret < 0) {
        LOG("HDD: no existing PFS data partition could be mounted (%d); no partition was created\n", ret);
        // Force the next call to rediscover. This does not unload/reload the APA/PFS modules.
        gOPLPart[0] = '\0';
        gHDDPrefix = NULL;
        gHddSupport.supportErrToasted = 0;
        return;
    }

    gHddSupport.supportErrToasted = 0;
    gHddSupport.clearRecoveredErrors();
    if (!strcmp(gOPLPart, "hdd0:__common")) {
        if (createCommonHome)
            (void)hddCheckOPLFolder(hddPrefix);
        gHDDPrefix = (char *)"pfs0:OPL/";
    } else {
        gHDDPrefix = (char *)"pfs0:";
    }

    // A prior list pass may have parked relative HDD artwork as unavailable while no persistent
    // PFS home existed. Re-arm those misses exactly when the home becomes usable again. The listings go
    // first: a remount follows the NBD server, which let a PC write the drive, and an old listing would
    // answer "not there" for the covers and music it copied.
    artIndexInvalidateDevice("pfs");
    cacheInvalidateFailMemo();
}

void hddLoadSupportModules(void)
{
    hddMountSupportHome(1);
}

// The APA+exFAT hybrid boot (resolveApaBootHome) only needs to know whether older RiptOPL settings or a
// Custom Settings Path redirect sit in the APA home before it homes on exFAT. Mounting through
// hddLoadSupportModules for that created __common/OPL/ on every first run of a PSBBN "APA-Jail" disk,
// where APA holds only the launchers (CosmicScale, 2026-09-25).
void hddInspectSupportHome(void)
{
    hddMountSupportHome(0);
}

void hddReleaseSupportHome(void)
{
    if (gHDDPrefix == NULL)
        return;

    fileXioUmount(hddPrefix);
    gHDDPrefix = NULL;
    gOPLPart[0] = '\0';
    gHddSupport.oplHomeAutoPlus = 0;
}

// Ember reads everything, its Exit Game `exit path:` included, through the storage drivers it
// inherits, and loads none of its own. An APA+exFAT hybrid that homes on exFAT never loads ps2hdd
// or PS2FS (resolveApaBootHome), so an exit path back to RiptOPL on APA could not be read and
// Ember fell back to the browser, where OSDMenu MBR's HDD check can stop with its fsck error
// (PSBBN-Definitive-Project#771). Only when that exit path is on APA; modules only, no mount.
void hddPrepareEmberHandoff(const char *emberElf)
{
#if LITE_HAS_APA || LITE_HAS_BDMHDD
    if (gHddSupport.supportModulesLoaded || !cueEmberExitPathIsApa(emberElf))
        return;
    if (hddModulesAreLoaded() || hddLoadModulesReady())
        gHddSupport.loadCoreSupportModules();
#endif
}

void HddSource::init(item_list_t *itemList)
{
    LOG("HDDSUPPORT Init\n");
    gHddSupport.forceUpdate = 0;  // Use cache at initial startup.
    gHddSupport.hdlListBuilt = 0;
    gHddSupport.vcdForceScan = 0; // ... for the PS1 list (vcdgames.bin) as well
    (*hddInstance()).delay = gArtDelay;
    ioPutRequest(IO_CUSTOM_SIMPLEACTION, reinterpret_cast<void *>(&HddSupport::initModulesEntry));
    (*hddInstance()).enabled = 1;
}

item_list_t *hddGetObject(int initOnly)
{
    if (initOnly && !(*hddInstance()).enabled)
        return NULL;
    return &(*hddInstance());
}

// forward declaration
static int hddLoadGameListCache(hdl_games_list_t *cache);
static int hddUpdateGameListCache(hdl_games_list_t *cache, hdl_games_list_t *game_list);

// The list latches are written by the IO worker and cleared by Refresh on the UI thread with no lock
// (the UI thread runs input outside guiLock, and a lock here would have to be taken by every caller).
// Every latch store is therefore followed by a second generation check: Refresh bumps the generation
// BEFORE it clears the latch, so either the worker sees the new generation and undoes its store, or
// Refresh's clear lands after the store. Either way a Refresh is never lost. invalidateVcdCache below
// keeps the same order (generation first).
static void hddLatchHdlList(unsigned int genAtEntry)
{
    if (genAtEntry != gHddSupport.hdlRescanGen)
        return;
    gHddSupport.hdlListBuilt = 1;
    if (genAtEntry != gHddSupport.hdlRescanGen)
        gHddSupport.hdlListBuilt = 0;
}

void HddSupport::invalidateVcdCache()
{
    vcdCacheGen++;
    vcdForceScan = 1; // the saved vcdgames.bin is stale too: the next build must walk the drive
    vcdListBuilt = 0;
}

// An __.EMBER partition holds an EMBER folder, or is that folder itself: then its root has no slash (see
// cueEmberFolder). Asks the mounted partition; one that cannot be read keeps the usual layout.
static const char *hddEmberRoot(int live)
{
    iox_stat_t st;
    const int bare = fileXioGetStat(live ? "pfs0:/EMBER" : "pfs1:/EMBER", &st) == -ENOENT;
    return live ? (bare ? "pfs0:" : "pfs0:/") : (bare ? "pfs1:" : "pfs1:/");
}

// ---- vcdgames.bin: persistent HDD PS1 list cache --------------------------------------------------
// The PS1 twin of games.bin. A cold PS1 list walks the whole APA table (one seek per partition
// header across the disk) and mounts every POPS/Ember container, which on a big drive takes many
// seconds on the first L3 or on every boot with the combined list. Like games.bin it is used for the
// first build of a session only; Refresh (and anything else that invalidates) rescans and rewrites it.
// Layout: header, then count records of {base_game_info_t, owning partition label}. The header pins
// the record size and the scan-time filters, so a build with a different struct or settings ignores it.
#define HDD_VCD_CACHE_MAGIC 0x32435652u // "RVC2": RVC1 lacks the games of a partition that is the Ember folder itself

typedef struct
{
    u32 magic;
    u32 recSize;
    u32 count;
    u8 firstDiscOnly;
    u8 showPpPops;
    u8 ps1Duplicates;
    u8 pad;
} hdd_vcd_cache_hdr_t;

static void hddVcdCacheFilters(hdd_vcd_cache_hdr_t *h, int ps1Duplicates)
{
    h->firstDiscOnly = (u8)gVcdFirstDiscOnly;
    h->showPpPops = (u8)gVcdShowPpPops;
    h->ps1Duplicates = (u8)ps1Duplicates;
    h->pad = 0;
}

static constexpr u32 hddVcdCacheRecSize()
{
    return (u32)(sizeof(base_game_info_t) + APA_IDMAX + 1);
}

static void hddVcdCachePath(char *out, int outSize)
{
    snprintf(out, outSize, "%svcdgames.bin", gHDDPrefix);
}

// Returns 0 and publishes the saved list, or nonzero (nothing published) when there is no usable cache.
int HddSupport::loadVcdListCache(unsigned int genAtEntry)
{
    char filename[256];
    hdd_vcd_cache_hdr_t hdr, want;

    if (!gHDDGameListCache || gHDDPrefix == NULL)
        return 1;

    hddVcdCachePath(filename, sizeof(filename));
    FILE *file = fopen(filename, "rb");
    if (file == NULL)
        return ENOENT;

    hddVcdCacheFilters(&want, gPs1Duplicates); // the live setting
    if (fread(&hdr, sizeof(hdr), 1, file) != 1 || hdr.magic != HDD_VCD_CACHE_MAGIC || hdr.recSize != hddVcdCacheRecSize() ||
        hdr.firstDiscOnly != want.firstDiscOnly || hdr.showPpPops != want.showPpPops || hdr.ps1Duplicates != want.ps1Duplicates ||
        hdr.count == 0 || hdr.count > 0x10000) {
        fclose(file);
        LOG("HDD VCD cache: absent/stale header; rescanning\n");
        return EINVAL; // a count of 0 is never trusted either: an empty list is cheap to re-prove
    }

    int count = (int)hdr.count;
    base_game_info_t *games = static_cast<base_game_info_t *>(memalign(64, count * sizeof(base_game_info_t)));
    char(*parts)[APA_IDMAX + 1] = static_cast<char(*)[APA_IDMAX + 1]>(malloc(count * sizeof(*parts)));
    int ok = games != NULL && parts != NULL;
    for (int i = 0; ok && i < count; i++) {
        ok = fread(&games[i], sizeof(base_game_info_t), 1, file) == 1 && fread(parts[i], APA_IDMAX + 1, 1, file) == 1;
        if (ok) {
            games[i].name[ISO_GAME_NAME_MAX] = '\0';
            games[i].startup[GAME_STARTUP_MAX] = '\0';
            games[i].ps1SizeKnown = 0; // legacy snapshots used this byte as padding
            games[i].extension[ISO_GAME_EXTENSION_MAX] = '\0';
            parts[i][APA_IDMAX] = '\0';
        }
    }
    fclose(file);
    if (!ok) {
        free(games);
        free(parts);
        LOG("HDD VCD cache: read failed; rescanning\n");
        return EIO;
    }

    // Latch only if no invalidation (Refresh, rename, filter change) arrived while the file was read,
    // exactly as buildVcdGameList does; otherwise the rows still show but the next update rescans.
    publishVcdGameList(games, parts, count, genAtEntry == vcdCacheGen);
    if (genAtEntry != vcdCacheGen)
        vcdListBuilt = 0; // an invalidation landed between the check and the latch: see vcdCacheGen
    LOG("HDD VCD cache: %d PS1 game(s) loaded from %s\n", count, filename);
    return 0;
}

// Written after every complete scan (scans only run on the first-ever build or an explicit refresh).
static void hddSaveVcdListCache(const base_game_info_t *games, const char (*parts)[APA_IDMAX + 1], int count, int ps1Duplicates)
{
    char filename[256];
    hdd_vcd_cache_hdr_t hdr;

    if (!gHDDGameListCache || gHDDPrefix == NULL)
        return;

    hddVcdCachePath(filename, sizeof(filename));
    if (count <= 0 || games == NULL || parts == NULL) {
        remove(filename); // nothing to cache: drop any stale list rather than keep serving it
        return;
    }

    hdr.magic = HDD_VCD_CACHE_MAGIC;
    hdr.recSize = hddVcdCacheRecSize();
    hdr.count = (u32)count;
    hddVcdCacheFilters(&hdr, ps1Duplicates); // the value the rows were deduplicated with

    FILE *file = fopen(filename, "wb");
    if (file == NULL) {
        LOG("HDD VCD cache: cannot write %s\n", filename);
        return;
    }
    int ok = fwrite(&hdr, sizeof(hdr), 1, file) == 1;
    for (int i = 0; ok && i < count; i++)
        ok = fwrite(&games[i], sizeof(base_game_info_t), 1, file) == 1 && fwrite(parts[i], APA_IDMAX + 1, 1, file) == 1;
    fclose(file);
    if (!ok) {
        remove(filename); // never leave a short file behind; the header count would not match it
        LOG("HDD VCD cache: write failed\n");
        return;
    }
    LOG("HDD VCD cache: %d PS1 game(s) saved\n", count);
}

void HddSupport::publishVcdGameList(base_game_info_t *games, char (*parts)[APA_IDMAX + 1], int count, int built)
{
    base_game_info_t *oldGames;
    char(*oldParts)[APA_IDMAX + 1];

    // Use the partition identity for both live scans and restored snapshots.
    for (int i = 0; i < count; ++i) {
        char partition[64];
        if (parts[i][0] != '\0' && snprintf(partition, sizeof(partition), "hdd0:%s", parts[i]) < (int)sizeof(partition))
            gVcdSupport.noteScanDir(games[i].name, partition, cueIsCueEntry(&games[i]) ? PS1_ROW_CUE : PS1_ROW_VCD);
    }
    host::ui().lock();
    oldGames = vcdGames;
    oldParts = vcdParts;
    vcdGames = games;
    vcdParts = parts;
    vcdGameCount = count;
    vcdListBuilt = built;
    free(oldGames);
    free(oldParts);
    host::ui().unlock();
}

void HddSupport::freeVcdGameList()
{
    publishVcdGameList(NULL, NULL, 0, 0);
}

void HddSupport::publishHdlGameList(hdl_games_list_t *replacement)
{
    hdl_games_list_t old;

    if (replacement == NULL)
        return;

    host::ui().lock();
    old = hdlGames;
    hdlGames = *replacement;
    replacement->games = NULL;
    replacement->count = 0;
    hddFreeHDLGamelist(&old);
    host::ui().unlock();
}

// Build the HDD VCD game list from both supported APA/PFS shapes. Exact __.POPS / __.POPS0..9
// containers are always mounted and contribute every root *.VCD. PP.<DISC-ID>.POPS.<NAME> one-game
// installs (vcdPopsPartitionTitleOffset) contribute one entry each from the APA table alone, ZERO
// mounts, gated by the enumeration-only gVcdShowPpPops setting. Every other PP.*/__.* label is
// IGNORED with no mount and no probe: the literal ".POPS." marker is what separates a POPS
// partition from an ordinary ID-labelled HDDOSD/HDL one (e.g. PP.SLUS-21025.01.BATTLEFIELD_2_H),
// so a drive full of app/game partitions no longer pays a PFS mount/probe/umount cycle per label.
// Mounts use the dedicated pfs1: scan slot; pfs0: stays on the OPL data partition throughout.
int HddSupport::buildVcdGameList()
{
    hdd_pops_list_t parts;
    base_game_info_t *newGames = NULL;
    char(*newParts)[APA_IDMAX + 1] = NULL;
    int total = 0;
    const int maxEntries = (int)((~0u >> 1) / sizeof(base_game_info_t));
    int scanIncomplete = 0;
    unsigned int genAtEntry = vcdCacheGen; // re-latch below only if no invalidation raced this build
    // The dedupe and the vcdgames.bin header must agree even if the setting changes mid-build.
    int ps1Duplicates = gPs1Duplicates;

    // Best-effort cleanup from an interrupted prior scan. This never touches pfs0:, which remains the
    // live OPL data mount used by both PS2 and VCD config/art lookups.
    fileXioUmount("pfs1:");

    // ONE APA walk for both phases: the Ember list is collected here too and consumed below.
    hdd_pops_list_t emberParts;
    int partCount = hddGetPs1PartitionLists(&parts, &emberParts);
    if (partCount < 0) {
        // TRANSACTIONAL LIST OWNERSHIP: a failed APA table walk is not an empty VCD library. Keep the
        // last-good arrays exactly as they are and leave the cache unlatched so a later explicit
        // refresh can retry.
        LOG("HDD VCD: APA partition enumeration failed (%d); preserving %d last-good game(s)\n", partCount, vcdGameCount);
        vcdListBuilt = 0;
        return vcdGameCount;
    }
    // Zero POPSTARTER candidates is authoritative only for the POPS half of this combined PS1
    // library. Do not publish an empty list yet: an Ember-only drive may still have __.EMBER or
    // __.EMBER0..9 containers, which are collected by the second phase below.

    for (int p = 0; p < parts.count; p++) {
        char mountSrc[64];
        snprintf(mountSrc, sizeof(mountSrc), "hdd0:%s", parts.names[p]);

        // PP.<DISC-ID>.POPS.<name> one-game install: strict label match from the APA table alone,
        // ZERO mounts. Display the title past the ".POPS." marker and retain the FULL label for
        // launch. Enumeration-only setting: launch semantics are untouched either way.
        int titleOfs = vcdPopsPartitionTitleOffset(parts.names[p]);
        if (titleOfs > 0) {
            if (!gVcdShowPpPops)
                continue;

            if (total >= maxEntries) {
                scanIncomplete = 1;
                break;
            }
            base_game_info_t *grownGames = static_cast<base_game_info_t *>(realloc(newGames, (total + 1) * sizeof(base_game_info_t)));
            if (grownGames == NULL) {
                scanIncomplete = 1;
                break;
            }
            newGames = grownGames;
            char(*grownParts)[APA_IDMAX + 1] = static_cast<char(*)[APA_IDMAX + 1]>(realloc(newParts, (total + 1) * sizeof(*newParts)));
            if (grownParts == NULL) {
                scanIncomplete = 1;
                break;
            }
            newParts = grownParts;

            base_game_info_t *g = &newGames[total];
            memset(g, 0, sizeof(base_game_info_t));
            // The title past ".POPS." is the display name AND the launch key (findVcdByName and
            // the Favourites entry point both resolve by name), so it must stay unique: two region
            // variants like PP.SCUS-....POPS.Game / PP.SCPS-....POPS.Game would otherwise both be
            // "Game" and always launch the first partition. On a collision fall back to the full
            // partition label, which is unique by construction. Check every entry collected so far,
            // pooled-container VCDs included.
            const char *title = parts.names[p] + titleOfs;
            int nameTaken = 0;
            for (int i = 0; i < total; i++) {
                if (strcmp(newGames[i].name, title) == 0) {
                    nameTaken = 1;
                    break;
                }
            }
            snprintf(g->name, sizeof(g->name), "%s", nameTaken ? parts.names[p] : title);
            snprintf(g->startup, sizeof(g->startup), "%s", g->name); // keep VCD identity = name
            snprintf(g->extension, sizeof(g->extension), ".VCD");
            g->parts = 1;
            g->format = GAME_FORMAT_ISO;                                    // VCD flag gates launch
            snprintf(newParts[total], APA_IDMAX + 1, "%s", parts.names[p]); // case-preserved label
            total++;
            continue;
        }

        // A loose PP.*/__.* label without the strict ".POPS." marker (app/HDL-style partitions,
        // ID-less labels like PP.CASTLEVANIA) is not VCD content: skip with zero I/O. Only the
        // exact __.POPS[0-9]? pooled containers below are mounted. hddIsPopsPartitionGame excludes
        // those containers by construction, so what remains IS a container.
        if (hddIsPopsPartitionGame(parts.names[p]))
            continue;

        // __.POPS[0-9]? pooled container: mount and scan its root for *.VCD entries.
        if (fileXioMount("pfs1:", mountSrc, FIO_MT_RDONLY) < 0) {
            scanIncomplete = 1;
            continue;
        }

        vcd_entry_t *vcds = NULL;
        int n = vcdScanDirRoot("pfs1:/", &vcds);
        fileXioUmount("pfs1:");
        if (n < 0) {
            free(vcds);
            scanIncomplete = 1;
            continue;
        }
        if (n == 0) {
            free(vcds);
            continue;
        }

        if (n > maxEntries - total) {
            free(vcds);
            scanIncomplete = 1;
            break;
        }
        base_game_info_t *grownGames = static_cast<base_game_info_t *>(realloc(newGames, (total + n) * sizeof(base_game_info_t)));
        if (grownGames == NULL) {
            free(vcds);
            scanIncomplete = 1;
            break;
        }
        newGames = grownGames;
        char(*grownParts)[APA_IDMAX + 1] = static_cast<char(*)[APA_IDMAX + 1]>(realloc(newParts, (total + n) * sizeof(*newParts)));
        if (grownParts == NULL) {
            free(vcds);
            scanIncomplete = 1;
            break;
        }
        newParts = grownParts;

        int kept = 0;
        for (int i = 0; i < n; i++) {
            if (gVcdFirstDiscOnly && vcdIsHiddenDisc(vcds[i].name))
                continue;
            base_game_info_t *g = &newGames[total + kept];
            memset(g, 0, sizeof(base_game_info_t));
            snprintf(g->name, sizeof(g->name), "%s", vcds[i].name);
            snprintf(g->startup, sizeof(g->startup), "%s", vcds[i].name);
            snprintf(g->extension, sizeof(g->extension), ".VCD");
            g->parts = 1;
            g->format = GAME_FORMAT_ISO;
            g->sizeMB = vcds[i].sizeMB; // #Size: measured by the scan while the container was mounted
            snprintf(newParts[total + kept], APA_IDMAX + 1, "%s", parts.names[p]);
            kept++;
        }
        free(vcds);
        total += kept;
    }

    hddFreePopsPartitionList(&parts);

    int vcdRows = total; // rows before here are VCD (and PP one-game) rows; Ember rows follow

    // ---- second phase: EMBER --------------------------------------------------------------------
    // ONE list, BOTH cores -- the APA restatement of what ps1FillGameList does for every other
    // device. The rows land in the SAME arrays, so the PS1 view, Favourites resolution, art lookup
    // and the sort all keep working with no idea that two different emulators are involved. What
    // tells them apart is the row's extension, exactly as on USB and SMB.
    int emberCount = emberParts.count; // filled by the shared walk above, which succeeded
    if (emberCount < 0) {
        // A failed walk is not an empty Ember library, and it must not blank the VCD rows already
        // collected above either. Mark the refresh incomplete and let the transaction below decide.
        LOG("HDD EMBER: APA partition enumeration failed (%d)\n", emberCount);
        scanIncomplete = 1;
    } else {
        for (int p = 0; p < emberParts.count; p++) {
            char mountSrc[64];
            snprintf(mountSrc, sizeof(mountSrc), "hdd0:%s", emberParts.names[p]);

            if (fileXioMount("pfs1:", mountSrc, FIO_MT_RDONLY) < 0) {
                scanIncomplete = 1;
                continue;
            }

            // cueScanDir lists games regardless of core availability; it probes the core only
            // to distinguish ambiguous legacy-driver directory-open failures.
            cue_entry_t *cues = NULL;
            const char *root = hddEmberRoot(false);
            int n = cueScanDir(root, &cues);
            fileXioUmount("pfs1:");
            if (n < 0) {
                free(cues);
                scanIncomplete = 1;
                continue;
            }
            if (n == 0) {
                free(cues);
                continue;
            }

            if (n > maxEntries - total) {
                free(cues);
                scanIncomplete = 1;
                break;
            }
            base_game_info_t *grownGames = static_cast<base_game_info_t *>(realloc(newGames, (total + n) * sizeof(base_game_info_t)));
            if (grownGames == NULL) {
                free(cues);
                scanIncomplete = 1;
                break;
            }
            newGames = grownGames;
            char(*grownParts)[APA_IDMAX + 1] = static_cast<char(*)[APA_IDMAX + 1]>(realloc(newParts, (total + n) * sizeof(*newParts)));
            if (grownParts == NULL) {
                free(cues);
                scanIncomplete = 1;
                break;
            }
            newParts = grownParts;

            int kept = 0;
            for (int i = 0; i < n; i++) {
                // Names are resolved back to a partition by findVcdByName, which matches on name
                // alone. An Ember folder that collides with a VCD title (or with an Ember folder on
                // another partition) would otherwise always launch whichever came first, so drop
                // the duplicate rather than list a row that launches someone else's game.
                int taken = 0;
                for (int j = 0; j < total + kept; j++) {
                    if (strcmp(newGames[j].name, cues[i].name) == 0) {
                        taken = 1;
                        break;
                    }
                }
                if (taken) {
                    LOG("HDD EMBER: '%s' on %s shadowed by an earlier row; skipped\n", cues[i].name, emberParts.names[p]);
                    continue;
                }

                base_game_info_t *g = &newGames[total + kept];
                memset(g, 0, sizeof(base_game_info_t));
                // IDENTITY IS THE FOLDER NAME, unchanged: it is Ember's launch argument, and art,
                // per-game config and Favourites all key off it. ART/<folder name>_COV.png resolves
                // through the ordinary hddGetImage path with no special case.
                snprintf(g->name, sizeof(g->name), "%s", cues[i].name);
                snprintf(g->startup, sizeof(g->startup), "%s", cues[i].name);
                snprintf(g->extension, sizeof(g->extension), "%s", CUE_ROW_EXTENSION);
                g->vcdFolder = !strcmp(root, "pfs1:");
                g->parts = 1;
                g->format = GAME_FORMAT_ISO; // harmless; the row's extension gates the launch path
                g->media = cues[i].image; // The selected Info row resolves size and unknown format.
                snprintf(newParts[total + kept], APA_IDMAX + 1, "%s", emberParts.names[p]);
                kept++;
            }
            free(cues);
            total += kept;
        }
        hddFreePopsPartitionList(&emberParts);
    }

    fileXioUmount("pfs1:");

    // If a refresh could not inspect every candidate, a non-empty last-good list has more authority
    // than a newly-built partial one. This is the VCD twin of the transactional HDL refresh below.
    if (scanIncomplete && vcdGameCount > 0) {
        free(newGames);
        free(newParts);
        vcdListBuilt = 0;
        LOG("HDD VCD: incomplete refresh; preserving %d last-good game(s)\n", vcdGameCount);
        return vcdGameCount;
    }

    // A first-ever incomplete scan may still expose the entries it proved readable, but it is never
    // latched as complete. A fully successful zero/nonzero scan is latched unless invalidated mid-run.
    // Interface > PS1 Duplicates, as on every other device. The partition array moves with its rows.
    // (An Ember folder named exactly like a VCD is already skipped above: launches resolve by name.)
    const int filtered = ps1DropTwins(newGames, newParts, sizeof(*newParts), vcdRows, total - vcdRows, ps1Duplicates);
    if (filtered < 0)
        scanIncomplete = 1;
    else
        total = filtered;
    int complete = !scanIncomplete && (genAtEntry == vcdCacheGen);
    if (complete)
        hddSaveVcdListCache(newGames, newParts, total, ps1Duplicates); // before publish: the arrays are still ours
    publishVcdGameList(newGames, newParts, total, complete);
    if (genAtEntry != vcdCacheGen)
        vcdListBuilt = 0; // invalidated during the save or the publish: keep the rows, rescan next time
    return total;
}

int HddSource::needsUpdate(item_list_t *itemList)
{ /* Auto refresh is disabled by setting HDD_MODE_UPDATE_DELAY to MENU_UPD_DELAY_NOUPDATE, within hddsupport.h.
       Hence any update request would be issued by the user, which should be taken as an explicit request to re-scan the HDD. */
    if (host::library().consumeDirty(itemList->mode))
        return 1; // L3 toggle / default-view change -> rebuild the submenu (the ARRAY may be cached)
    if (host::library().listViewActive(itemList) == LIB_VIEW_PS1)
        // The locked-to-VCD startup path also receives the normal initial deferred update, but no
        // toggle dirtied the view first. Build once when the VCD backing list does not exist yet.
        // A manual HDD/VCD refresh invalidates this latch before posting the same deferred update.
        return !gHddSupport.vcdListBuilt;
    return 1;
}

int HddSource::update(item_list_t *itemList)
{
    int view = host::library().listViewActive(itemList);
    // GUI thread must never block on the 1 s ATA settle (hddLoadModules DelayThread).
    // If the base ATA stack has never completed (modulesLoadCount == 0), defer and
    // ensure a deduplicated IO-worker retry is queued. hddLoadModules resets the count
    // to 0 on failure for retryability, and the one-shot initModules queue may already be
    // consumed, so without this the stack would strand permanently.
    if (gHddSupport.modulesLoadCount == 0) {
        if (!gHddSupport.retryQueued) {
            if (ioPutRequest(IO_CUSTOM_SIMPLEACTION, reinterpret_cast<void *>(&HddSupport::initModulesEntry)) == IO_OK)
                gHddSupport.retryQueued = 1;
        }
        return 0;
    }

    // Self-heal (wLaunchELF-R3Z3N parity: latch only on success, retry per use): a boot-time first
    // touch that raced drive spin-up used to leave the APA page EMPTY for the whole session -- the
    // one-shot initModules bring-up never retried, and nothing else reloads the support stack. Both
    // calls are idempotent (hddLoadModules dedupes via ALREADYLOADED and its failed count is retryable
    // post-#241; hddLoadSupportModules no-ops once supportModulesLoaded), so tab entry / refresh
    // becomes a real second attempt. Runs on the IO worker like the original init.
    gHddSupport.settleSupportRetry();

    // Game discovery and the persistent config/art PFS home are separate lifetimes. HDL games
    // live in the APA table and HDD VCDs live in existing POPS partitions; neither requires the
    // long-lived pfs0: data home. Step 211 accidentally returned an empty page whenever that home
    // was unavailable even though the APA/PFS support modules were healthy. Require only the support
    // stack here; config/art accessors below remain NULL-safe and fail closed independently.
    // The combined support latch includes PS2FS/PFS readiness, but the PS2 list itself is an
    // APA-table read and must not disappear merely because the persistent PFS side is still settling.
    // Retry above, then let each read-only scanner prove what is actually available. HDL enumeration
    // fails harmlessly if hdd0: is not ready; the VCD builder likewise skips mounts it cannot open.
    if (!gHddSupport.supportModulesLoaded)
        LOG("HDDSUPPORT UpdateGameList: PFS support incomplete; attempting read-only APA enumeration anyway\n");

    if (view == LIB_VIEW_PS1 || view == LIB_VIEW_MIXED) {
        // Reuse the session's built list on view flips; buildVcdGameList runs only when never
        // built, invalidated (first-disc-only change), or freed by teardown (freeVcdGameList).
        // A build the session has not forced (first entry, or a rebuild after teardown) tries the
        // saved vcdgames.bin first, as the PS2 list does with games.bin.
        if (!gHddSupport.vcdListBuilt) {
            unsigned int gen = gHddSupport.vcdCacheGen;
            if (gHddSupport.vcdForceScan || gHddSupport.loadVcdListCache(gen) != 0)
                gHddSupport.buildVcdGameList();
            // Consumed only by a build that completed and latched with no invalidation racing it. A
            // Refresh whose scan failed keeps it set, so the next update retries the scan instead of
            // loading the stale vcdgames.bin the Refresh was meant to replace.
            if (gHddSupport.vcdListBuilt && gen == gHddSupport.vcdCacheGen) {
                gHddSupport.vcdForceScan = 0;
                if (gen != gHddSupport.vcdCacheGen)
                    gHddSupport.vcdForceScan = 1; // an invalidation landed between the check and the clear
            }
        }
        if (view == LIB_VIEW_PS1)
            return gHddSupport.vcdGameCount;
    }

    // An L3 flip back (or a Mixed list rebuild) while the PS2 list is already live: reuse it. Only
    // Refresh (hddRequestHdlRescan) or a teardown sends this update back to games.bin / the APA walk.
    if (gHddSupport.hdlListBuilt) {
        hddDvrScan();
        return view == LIB_VIEW_MIXED ? hddPs2GameCount() + gHddSupport.vcdGameCount : hddPs2GameCount();
    }

    unsigned int hdlGen = gHddSupport.hdlRescanGen; // see hdlRescanGen: latch below only if no Refresh raced
    hdl_games_list_t cachedGames = {0};
    hdl_games_list_t hddGamesNew = {0};
    int cacheRet, scanRet = 0;

    // TRANSACTIONAL REFRESH. gHddSupport.hdlGames is the LIVE backing array used by the menu. The old path
    // passed it directly to hddLoadGameListCache(), whose first action is hddFreeHDLGamelist(): a
    // missing/corrupt games.bin therefore destroyed a perfectly good live list BEFORE the fallback
    // APA scan had proved it could replace it. If that scan failed, VCD -> HDL returned to a blank
    // PS2 page even though the previous HDL list had been valid. Build cache/live candidates off to
    // the side and publish only a successful replacement.
    cacheRet = hddLoadGameListCache(&cachedGames);

    // Force a live APA scan when the cache is absent/bad, a prior build requested a refresh, or the
    // cache is empty. Otherwise the initial boot may use the valid games.bin exactly as before.
    if (cacheRet == 0 && !gHddSupport.forceUpdate && cachedGames.count > 0) {
        gHddSupport.publishHdlGameList(&cachedGames);
        hddLatchHdlList(hdlGen);
    } else {
        scanRet = hddGetHDLGamelist(&hddGamesNew);
        if (scanRet == 0) {
            hddUpdateGameListCache(&cachedGames, &hddGamesNew);
            gHddSupport.publishHdlGameList(&hddGamesNew);
            hddLatchHdlList(hdlGen);
        } else {
            // Keep the last-good live list. On a first entry with no live list yet, a valid cache is
            // still a safer fallback than turning a transient scan failure into an empty page.
            if (gHddSupport.hdlGames.count == 0 && cachedGames.count > 0)
                gHddSupport.publishHdlGameList(&cachedGames);
            LOG("HDDSUPPORT HDL refresh failed (%d); preserving %u last-good game(s)\n", scanRet, gHddSupport.hdlGames.count);
        }
    }

    hddFreeHDLGamelist(&cachedGames);
    hddFreeHDLGamelist(&hddGamesNew);
    gHddSupport.forceUpdate = 1; // Subsequent refresh operations will cause the HDD to be scanned.
    // Independent read-only DVR namespace; never part of the HDL games.bin cache.
    hddDvrScan();

    return view == LIB_VIEW_MIXED ? hddPs2GameCount() + gHddSupport.vcdGameCount : hddPs2GameCount();
}

int HddSource::count(item_list_t *itemList)
{
    int view = host::library().listViewActive(itemList);
    return view == LIB_VIEW_MIXED ? hddPs2GameCount() + gHddSupport.vcdGameCount :
           view == LIB_VIEW_PS1   ? gHddSupport.vcdGameCount :
                                    hddPs2GameCount();
}

int HddSource::rowView(item_list_t *itemList, int id)
{
    int view = host::library().listViewActive(itemList);
    if (view == LIB_VIEW_MIXED)
        return id >= 0 && id < hddPs2GameCount() ? LIB_VIEW_ISO : LIB_VIEW_PS1;
    return view;
}

int HddSource::sourceId(item_list_t *itemList, int id)
{
    return host::library().listViewActive(itemList) == LIB_VIEW_MIXED && id >= hddPs2GameCount() ? id - hddPs2GameCount() : id;
}

// Split-store resolvers, mirroring mmceActiveGame. L3 stages its destination until
// the old submenu is cleared, but either backing array can still be NULL/shorter when never scanned,
// partially refreshed, or torn down. Resolve every id through these: an out-of-range id returns a
// static empty entry so a stale read is safe empty data and launch/delete/rename early-return on the
// sentinel. HDD needs TWO resolvers -- ISO is hdl_game_info_t, VCD is base_game_info_t.
base_game_info_t *HddSupport::activeVcd(int id)
{
    if (vcdGames == NULL || id < 0 || id >= vcdGameCount)
        return &emptyVcd;
    return &vcdGames[id];
}
hdl_game_info_t *HddSupport::activeHdl(int id)
{
    if (hdlGames.games == NULL || id < 0 || id >= (int)hdlGames.count)
        return &emptyHdl;
    return &hdlGames.games[id];
}

void *HddSource::game(item_list_t *itemList, int id)
{
    int ps1 = rowView(itemList, id) == LIB_VIEW_PS1;
    id = sourceId(itemList, id);
    hdd_dvr_iso_t *dvr = ps1 ? NULL : hddActiveDvr(id);
    return ps1 ? (void *)gHddSupport.activeVcd(id) : dvr ? (void *)&dvr->game :
                                                           (void *)gHddSupport.activeHdl(id);
}

#ifdef RETROACHIEVEMENTS
const hdl_game_info_t *hddRaHdlGame(item_list_t *itemList, int id)
{
    HddSource *source = hddInstance();
    if (source->rowView(itemList, id) == LIB_VIEW_PS1)
        return NULL;
    id = source->sourceId(itemList, id);
    if (id < 0 || id >= (int)gHddSupport.hdlGames.count)
        return NULL;
    return gHddSupport.activeHdl(id);
}
#endif

char *HddSource::name(item_list_t *itemList, int id)
{
    int ps1 = rowView(itemList, id) == LIB_VIEW_PS1;
    id = sourceId(itemList, id);
    hdd_dvr_iso_t *dvr = ps1 ? NULL : hddActiveDvr(id);
    return ps1 ? gHddSupport.activeVcd(id)->name : dvr ? dvr->game.name :
                                                         gHddSupport.activeHdl(id)->name;
}

int HddSource::nameLength(item_list_t *itemList, int id)
{
    return rowView(itemList, id) == LIB_VIEW_PS1 ? VCD_NAME_MAX : (HDL_GAME_NAME_MAX + 1);
}

char *HddSource::startup(item_list_t *itemList, int id)
{
    // VCD (PS1) view keys per-game CFG/art off the VCD filename (game->name), not a disc id.
    int ps1 = rowView(itemList, id) == LIB_VIEW_PS1;
    id = sourceId(itemList, id);
    hdd_dvr_iso_t *dvr = ps1 ? NULL : hddActiveDvr(id);
    return ps1 ? gHddSupport.activeVcd(id)->name : dvr ? dvr->game.startup :
                                                         gHddSupport.activeHdl(id)->startup;
}

void HddSupport::renameVcd(int id, const char *newName)
{
    char oldName[VCD_NAME_MAX];
    char part[APA_IDMAX + 1];
    int renamed = 0, isEmber = 0, isApaLabel = 0;

    // The loader writes only inside PFS partitions, never to the APA table: a loose VCD or an Ember
    // folder is renamed within its partition, but a one-game PP.* install IS its partition label.
    // The list builder owns pfs1: and the backing arrays on the IO worker. Block it before copying
    // the selected storage identity and before temporarily mounting a pooled POPS partition RW.
    if (!hddBlockIo())
        return;
    if (vcdGames != NULL && vcdParts != NULL && id >= 0 && id < vcdGameCount) {
        snprintf(oldName, sizeof(oldName), "%s", vcdGames[id].name);
        snprintf(part, sizeof(part), "%s", vcdParts[id]);
        isEmber = cueIsCueEntry(&vcdGames[id]);

        if (isEmber) {
            // An Ember title IS its folder, on the partition the scan recorded. Mount that partition
            // RW on the scan slot, exactly as the pooled-VCD branch below does for a loose file.
            char mountSrc[APA_IDMAX + 6];

            snprintf(mountSrc, sizeof(mountSrc), "hdd0:%s", part);
            fileXioUmount("pfs1:");
            if (fileXioMount("pfs1:", mountSrc, FIO_MT_RDWR) == 0) {
                renamed = (cueRenameGame(hddEmberRoot(false), oldName, newName) == 0);
                fileXioUmount("pfs1:");
            }
        } else if (vcdPopsPartitionTitleOffset(part) > 0) {
            // One-game PP.* POPS installs boot from their partition label, so only an APA header
            // write could rename them. Say so instead of doing it.
            isApaLabel = 1;
        } else {
            char mountSrc[APA_IDMAX + 6];

            snprintf(mountSrc, sizeof(mountSrc), "hdd0:%s", part);
            fileXioUmount("pfs1:");
            if (fileXioMount("pfs1:", mountSrc, FIO_MT_RDWR) == 0) {
                renamed = (vcdRenameFileInDir("pfs1:/", oldName, newName) == 0);
                fileXioUmount("pfs1:");
            }
        }
    }
    ioBlockOps(0);

    if (isApaLabel)
        host::ui().msgBox(_l(_STR_HDD_PARTITION_RENAME_UNSUPPORTED), 0, NULL);

    if (renamed) {
        vcdInvalidateGameIds();
        invalidateVcdCache();
    }
}

void HddSource::rename(item_list_t *itemList, int id, char *newName)
{
    // PS1 titles only. An HDL game's name lives in its partition's HDL header, outside any PFS
    // filesystem, and the loader never writes there (the game menu offers no Rename on this page).
    if (rowView(itemList, id) == LIB_VIEW_PS1)
        gHddSupport.renameVcd(sourceId(itemList, id), newName);
}

int HddSupport::findVcdByName(const char *vcdName)
{
    for (int i = 0; i < vcdGameCount; i++) {
        if (strcmp(vcdGames[i].name, vcdName) == 0)
            return i;
    }
    return -1;
}

// Put pfs0: back on the OPL data partition after a launch attempt borrowed the slot. A list-only
// APA session may legitimately have no persistent data home, in which case there is nothing truthful
// to remount and an empty gOPLPart must never be passed to fileXioMount.
static void hddRestoreDataHome(void)
{
    fileXioUmount(hddPrefix);
    if (gOPLPart[0] != '\0' && fileXioMount(hddPrefix, gOPLPart, FIO_MT_RDWR) < 0) {
        // Never leave a non-NULL prefix advertising an unmounted pfs0:.
        gHDDPrefix = NULL;
        gOPLPart[0] = '\0';
    }
}

// Resolve POPSTARTER.ELF for an HDD VCD launch from hdd0:__common/POPS/ only. APA VCD data can live
// in its normal __.POPS / PP.* partitions and OPL data can be redirected elsewhere, but loose
// POPS/POPSTARTER support payloads are always owned by __common. On success returns 1 with
// elfOut = "pfs0:/POPS/POPSTARTER.ELF"
// and LEAVES pfs0: mounted on that partition so the caller can load the ELF from it; on failure returns 0
// with pfs0: restored to the OPL data partition. The CALLER must quiesce the art + IO workers first --
// this remounts the single pfs0: slot, and umounting it under a live cover read is the HDD-freeze hazard.
static int hddResolveHddPopstarter(char *elfOut, int elfLen)
{
    fileXioUmount(hddPrefix);
    if (fileXioMount(hddPrefix, "hdd0:__common", FIO_MT_RDONLY) == 0) {
        int fd = open("pfs0:/POPS/POPSTARTER.ELF", O_RDONLY);
        if (fd >= 0) {
            close(fd);
            snprintf(elfOut, elfLen, "pfs0:/POPS/POPSTARTER.ELF");
            return 1; // keep pfs0: on __common for the ELF load
        }
    }

    // Not found: restore the default OPL data-partition mount. The restore is part of the
    // persistent-home invariant -- never leave a non-NULL prefix advertising an unmounted pfs0:
    // after POPSTARTER discovery borrowed the slot.
    hddRestoreDataHome();
    return 0;
}

// RIPPS2 build 89 (RIPPOPS, akilluminati47): __common/POPS/ is where an HDD user's own POPS files are, and
// a PS1 game on USB or MMCE can take them from there. Same mounts as the BDMA equip below.
int hddVisitCommonPops(int (*visit)(const char *folder, void *arg), void *arg)
{
    int result;

    if (!hddModulesAreLoaded())
        return 0;
    if (gHDDPrefix != NULL && hddGetLiveOplHomeSelection() == HDD_OPL_HOME_COMMON)
        return visit("pfs0:/POPS/", arg);
    if (fileXioMount("pfs1:", "hdd0:__common", FIO_MT_RDONLY) != 0)
        return 0;
    result = visit("pfs1:/POPS/", arg);
    fileXioUmount("pfs1:");
    return result;
}

int hddEquipPopstarterBdmaFromCommon(int mode, char *diag, int diagSize)
{
    if (!hddLoadModulesReady())
        return -4;
    if (gHDDPrefix != NULL && hddGetLiveOplHomeSelection() == HDD_OPL_HOME_COMMON)
        return vcdEquipBdmaFromPops("pfs0:/POPS/", mode, diag, diagSize);
    // Never steal an in-use scratch mount. Mounting an already-open partition
    // fails; the live __common data-home case above needs no second mount.
    if (fileXioMount("pfs1:", "hdd0:__common", FIO_MT_RDONLY) != 0)
        return -4;
    int result = vcdEquipBdmaFromPops("pfs1:/POPS/", mode, diag, diagSize);
    fileXioUmount("pfs1:");
    return result;
}

// Hand an APA/PFS Ember title off with pfs0: STILL MOUNTED on the partition that holds it.
//
// This is the one launch in OPL where the mount is not a means of finding an ELF but the thing the
// child actually runs on: Ember does not reset the IOP (sysLoadELFKeepIOP), so the ps2fs driver, the
// pfs0: mount and the descriptors under it are all inherited live, and every read Ember makes from
// here on goes through them. Both the core and the game data are on this one partition, which is why
// a single mount is enough where POPSTARTER needs a partition passed out of band.
//
// Three consequences, all load-bearing:
//   RDWR, not RDONLY. Ember writes memory cards and settings.txt through this mount. The POPSTARTER
//   resolver mounts read-only because its mount dies at the IOP reset moments later; this one has to
//   survive and stay writable.
//   WRITE-THROUGH as well (HDD_PFS_MT_WRITETHROUGH). FIO_MT_RDWR is 0x00: writable, but PFS keeps every
//   write in its RAM cache until an unmount or a sync -- it commits on close/write/ioctl ONLY when the
//   mount flags carry 0x02 (ps2sdk libpfs PFS_FIO_ATTR_WRITEABLE; pfs_fio.c pfsFioCloseFileSlot,
//   pfsFioWrite, openFile, fileTransferRemainder, pfsFioChstat; pfs_fioctl.c). Ember closes its files
//   but never syncs or unmounts, and PS1 play ends in a reset or power-off, so its memory cards (and
//   the settings.txt written below) lived only in that cache: the game said "saved", and after a
//   restart there was no .vmc at all (weaver8185, Gageformer/Ember#69).
//   UNMOUNT_EXCEPTION keeps hddCleanUp from unmounting pfs0:.
//   KEEPIOP_EXCEPTION keeps it from issuing PDIOC_CLOSEALL, which would drop every pfs descriptor in
//   the IOP -- harmless before an IOP reset, fatal before a handoff that does not reset.
#define HDD_PFS_MT_WRITETHROUGH 0x02 // ps2sdk libpfs PFS_FIO_ATTR_WRITEABLE: commit on every write/close

// A missing Ember file is named by its partition, not by pfs0: -- an internal mount point the user
// never sees: "hdd0:__.EMBER/EMBER/ember.elf". pfsPath is what the resolver tried ("pfs0:/EMBER/...").
static void hddShowEmberMissing(int msgId, const char *mountSrc, const char *pfsPath)
{
    char shown[APA_IDMAX + 6 + 288];
    const char *rest = strchr(pfsPath, ':');

    snprintf(shown, sizeof(shown), "%s%s", mountSrc, rest != NULL ? rest + 1 : pfsPath);
    host::ui().missingFile(_l(msgId), shown);
}

static void hddDoLaunchEmber(item_list_t *itemList, const char *name, const char *part, config_set_t *configSet)
{
    char emberElf[256], biosPath[288], mountSrc[APA_IDMAX + 6];
    char launchName[CUE_NAME_MAX];

    if (name == NULL || name[0] == '\0' || part == NULL || part[0] == '\0')
        return;

    // Refuse what Ember itself would refuse, while a dialog can still be drawn and before anything
    // has been torn down. Same order as every other device's Ember leg.
    if (!cueNameLaunchable(name)) {
        host::ui().msgBox(_l(_STR_EMBER_BAD_NAME), 0, NULL);
        return;
    }

    // There is exactly ONE pfs0: slot and the remount below is destructive to any HDD art read still
    // in flight, so quiesce first -- the same discipline, and the same reason, as the VCD leg.
    cacheAbortMmceImageLoadsTimed(HDD_ART_QUIESCE_MS);
    if (!cacheCancelPendingImageLoadsTimed(HDD_ART_QUIESCE_MS)) {
        LOG("HDD EMBER: art did not quiesce; refusing the pfs0: remount\n");
        host::ui().msgBox(_l(_STR_PLEASE_WAIT), 0, NULL);
        return;
    }
    if (!hddBlockIo())
        return;

    snprintf(mountSrc, sizeof(mountSrc), "hdd0:%s", part);
    fileXioUmount(hddPrefix);
    if (fileXioMount(hddPrefix, mountSrc, FIO_MT_RDWR | HDD_PFS_MT_WRITETHROUGH) < 0) {
        hddRestoreDataHome();
        ioBlockOps(0);
        // The partition itself would not mount: nothing was looked up inside it yet, so this is not
        // "Missing ember.elf". Say the item could not be run, and name the partition.
        host::ui().missingFile(_l(_STR_ERR_FILE_INVALID), mountSrc);
        return;
    }

    // Verify against the partition as it is mounted RIGHT NOW, not against what the scan saw: the
    // scan read this partition read-only through pfs1: and may be minutes old.
    const char *root = hddEmberRoot(true);
    if (!cueResolveEmber(root, emberElf, sizeof(emberElf))) {
        hddRestoreDataHome();
        ioBlockOps(0);
        hddShowEmberMissing(_STR_EMBER_NOT_FOUND, mountSrc, emberElf);
        return;
    }
    if (!cueResolveEmberBios(root, biosPath, sizeof(biosPath))) {
        hddRestoreDataHome();
        ioBlockOps(0);
        hddShowEmberMissing(_STR_EMBER_BIOS_MISSING, mountSrc, biosPath);
        return;
    }
    if (!cuePrepareLaunch(root, name, emberElf, launchName, sizeof(launchName))) {
        hddRestoreDataHome();
        ioBlockOps(0);
        return;
    }
    if (!cueGameHasImage(root, name)) {
        hddRestoreDataHome();
        ioBlockOps(0);
        host::ui().msgBox(_l(_STR_EMBER_NO_DISC), 0, NULL);
        return;
    }
    cueApplySettings(root, name, configSet); // best-effort marker, never a launch gate -- needs the RDWR mount

    // Launch metadata, not Ember identity: resolve the GameID from the real image while the device
    // and the GUI are still live. A miss never blocks the launch.
    cueSendGameID(root, name);

    // Past this point pfs0: stays where it is and IO stays blocked; deinit re-blocks anyway.
    host::app().deinit(UNMOUNT_EXCEPTION | KEEPIOP_EXCEPTION, itemList->mode);
    sysLaunchEmber(emberElf, launchName);
}

// Shared POPSTARTER handoff for an HDD VCD. argv[0] differs by partition shape: PP.<name> / __.<name>
// one-game installs boot by their literal partition label; a pooled __.POPS[0-9]? entry boots by its
// VCD name. POPSTARTER derives the HDD route from that selector, so it must remain target argv[0].
// Everything is built on stack before deinit() frees the VCD list.
static void hddDoLaunchVcd(item_list_t *itemList, const char *name, const char *part)
{
    char vcdElf[256], vcdSelector[320];
    int customResolved = 0;

    if (name == NULL || name[0] == '\0' || part == NULL || part[0] == '\0')
        return;

    if (hddIsPopsPartitionGame(part))
        snprintf(vcdSelector, sizeof(vcdSelector), "%s.ELF", part); // literal PP.Game.ELF / __.Hidden.ELF
    else
        snprintf(vcdSelector, sizeof(vcdSelector), "%s.ELF", name); // GAME.ELF (pooled-container VCD)

    // Tier 1: an explicit full path is allowed to live anywhere. Resolve it BEFORE borrowing pfs0:
    // for the APA game-device fallback, otherwise a custom pfs0: path could be invalidated by our
    // own remount before it is handed to the ELF loader.
    if (gPopstarterPath[0] != '\0')
        customResolved = sbResolveCustomLoaderPath(gPopstarterPath, vcdElf, sizeof(vcdElf));

    if (customResolved) {
        // The requested ELF can be on pfs1:, which the HDD VCD/settings work remounts: hold that work off.
        if (!hddBlockIo())
            return;
        // Success intentionally leaves IO blocked. deinitEx re-blocks and tears the menu down next.
    } else {
        // Tier 2: the HDD game's canonical POPSTARTER home. Resolve + keep pfs0: on __common/POPS.
        // There is exactly one live pfs0: data-home mount, so quiesce workers before borrowing it.
        cacheAbortMmceImageLoadsTimed(HDD_ART_QUIESCE_MS);
        if (!cacheCancelPendingImageLoadsTimed(HDD_ART_QUIESCE_MS)) {
            LOG("HDD VCD: art did not quiesce; refusing the pfs0: remount\n");
            host::ui().msgBox(_l(_STR_PLEASE_WAIT), 0, NULL);
            return;
        }
        if (!hddBlockIo())
            return;

        if (!hddResolveHddPopstarter(vcdElf, sizeof(vcdElf))) {
            // The APA resolver restored pfs0: to the normal data home on failure. Custom was already
            // attempted BEFORE hddBlockIo(), so go straight to the final MC tier here. Re-entering
            // the generic custom resolver while IO is blocked can try to start another storage stack
            // or queue BDM work during teardown preparation.
            if (!vcdResolvePopstarterMcElf(vcdElf, sizeof(vcdElf))) {
                ioBlockOps(0);
                // Name what the user can fix: their own path when set, else the APA home of
                // POPSTARTER (hdd0:__common/POPS/POPSTARTER.ELF), not the internal pfs0: mount.
                vcdDescribePopstarterLookup("hdd0:__common/", vcdElf, sizeof(vcdElf));
                host::ui().missingFile(_l(_STR_POPSTARTER_NOT_FOUND), vcdElf);
                return;
            }
        }
        // Success intentionally leaves IO blocked. deinitEx re-blocks and tears the menu down next.
    }

    char vcdFullPath[256];
    snprintf(vcdFullPath, sizeof(vcdFullPath), "%s/%s.VCD", part, name);
    vcdPrepareRetroGemBarcode(vcdFullPath);

    // The game data is APA, while POPSTARTER.ELF may be on a second device. Keep both backends
    // available until sysLoadELFKeepIOP has loaded the target. A pfs-hosted ELF additionally needs
    // KEEP_PFS_FDS_EXCEPTION so PDIOC_CLOSEALL cannot invalidate it before that open.
    host::app().deinitEx(sbLoaderDeinitException(vcdElf), HDD_MODE, host::app().pathToMode(vcdElf));
    sysLaunchPopstarter(vcdElf, vcdSelector);
}

// Launch an HDD PS1/.VCD entry BY NAME -- the Favourites tab's view-independent entry point. The
// per-game __.POPS* partition lives in gHddSupport.vcdParts, which is only populated while the HDD page is in
// its VCD view; from Favourites it may be empty/stale, so (re)scan via the SAME safe partition walk the
// VCD view uses (buildVcdGameList mounts each __.POPS on the dedicated pfs1: scan slot) to resolve
// name -> partition, then hand off exactly as the in-view launch does.
void HddSource::launchVcd(item_list_t *itemList, const char *vcdName, config_set_t *configSet)
{
    char resolvedName[VCD_NAME_MAX];
    char resolvedPart[APA_IDMAX + 1];

    if (vcdName == NULL || vcdName[0] == '\0' || !strcasecmp(vcdName, "POPSTARTER")) // reserved-name belt: the scanner no longer lists it (#154); strcasecmp -- FAT is case-insensitive
        return;

    // Serialize against a queued HDD refresh that can use the same pfs1: slot and shared list. No art
    // cancellation is needed because the live pfs0: mount is not disturbed. Copy the result while the
    // worker remains blocked so a later refresh cannot invalidate the list storage passed to launch.
    if (!hddBlockIo())
        return;
    int idx = gHddSupport.findVcdByName(vcdName);
    if (idx < 0) {
        // Cold path: the per-game __.POPS partition is unknown (vcdGames is only built while the HDD
        // page is in VCD view), so rebuild it through the dedicated pfs1: scan slot.
        gHddSupport.buildVcdGameList();
        idx = gHddSupport.findVcdByName(vcdName);
    }
    int isEmber = 0;
    if (idx >= 0) {
        snprintf(resolvedName, sizeof(resolvedName), "%s", gHddSupport.vcdGames[idx].name);
        snprintf(resolvedPart, sizeof(resolvedPart), "%s", gHddSupport.vcdParts[idx]);
        isEmber = cueIsCueEntry(&gHddSupport.vcdGames[idx]); // kind read while the worker is still blocked
    }
    ioBlockOps(0); // resolvedName/resolvedPart are now independent of the mutable backing arrays
    if (idx < 0) {
        // The game itself is not on any PS1 partition (a favourite of a removed or renamed title),
        // which is not a missing POPSTARTER.ELF -- and is wrong outright for an Ember title.
        host::ui().msgBox(_l(_STR_ERR_FILE_INVALID), 0, NULL);
        return;
    }
    if (isEmber) {
        hddDoLaunchEmber(itemList, resolvedName, resolvedPart, configSet);
        return;
    }
    hddDoLaunchVcd(itemList, resolvedName, resolvedPart);
}

// Δ8 (NHDDL parity): the LEAN Neutrino launch path for HDL games -- see bdmTryNeutrinoLaunch's
// rationale in bdmsupport.c. The native flow's VMC block-chain prompts + mcemu patching, DMA
// setup, sbPrepare, cheats (with dialogs), PS2RD images and CheckPS2Logo all exist for the
// embedded cdvdman core; Neutrino re-derives everything from -bsd=ata -bsdfs=hdl -dvd=hdl:<part>
// after its own IOP reset. The one probe Neutrino DOES need is the ZSO header check (its hdl
// backend can't run ZSO) -- a single sector read, kept here.
// Returns 1 = handled (handed off; caller returns); 0 = proceed with the native launch (core is
// OPL, or any Neutrino-side failure -- ZSO, no install, preflight -- since HDL always boots natively).
static int hddTryNeutrinoLaunch(hdl_game_info_t *game, config_set_t *configSet)
{
    int coreLoader = gDefaultCoreLoader; // no per-game $CoreLoader key -> follow the global default core
    configGetInt(configSet, CONFIG_ITEM_CORE_LOADER, &coreLoader);
    if (!coreLoader)
        return 0;

    // ZSO probe (one sector): Neutrino's hdl backend can't run ZSO -- fall back to the native
    // core, which can. Same read the native path performs for its layer-1 setup.
    hddReadSectors(game->start_sector + OPL_HDD_MODE_PS2LOGO_OFFSET, 1, IOBuffer);
    if (*(u32 *)IOBuffer == ZSO_MAGIC) {
        host::ui().warning(_l(_STR_NEUTRINO_BAD_FORMAT), 6);
        return 0;
    }

    // HDL games are raw APA partitions, so their filesystem-visible "game device" for external
    // support files is the selected OPL data home already mounted on pfs0:. This keeps the universal
    // resolution order intact: custom full path -> game device (gHDDPrefix) -> mc0/mc1.
    const char *neutrinoPath = sbResolveNeutrinoPath(gHDDPrefix);
    if (neutrinoPath == NULL) {
        host::ui().warning(_l(_STR_NEUTRINO_NOT_FOUND), 6);
        return 0;
    }

    // Everything Neutrino needs, copied to THIS frame (deinit below frees `game`).
    int compatMode = 0, neutrinoVideo = gNeutrinoVideoDefault, neutrinoGsmComp = gNeutrinoGsmCompDefault; // absent per-game keys = follow the globals
    char neutrinoExtraArgs[256] = "";
    char apaPart[APA_IDMAX + 1];
    compatMode = sbGetCompatModes(configSet, 1);
    configGetStrCopy(configSet, CONFIG_ITEM_NEUTRINO_ARGS, neutrinoExtraArgs, sizeof(neutrinoExtraArgs));
    configGetInt(configSet, CONFIG_ITEM_NEUTRINO_VIDEO, &neutrinoVideo);
    configGetInt(configSet, CONFIG_ITEM_NEUTRINO_GSMCOMP, &neutrinoGsmComp);
    snprintf(apaPart, sizeof(apaPart), "%s", game->partition_name);

    if (gRememberLastPlayed) {
        configSetStr(configGetByType(CONFIG_LAST), "last_played", game->startup);
        host::app().saveConfig(CONFIG_LAST, 0);
    }

    // Δ6 pre-teardown validation. On failure fall back to the native core (same contract as
    // bdmTryNeutrinoLaunch's non-udp legs): HDL always boots natively, and the native path owns
    // the autolaunch teardown -- aborting here instead would leak gAutoLaunchGame/configSet.
    if (sysNeutrinoPreflight("apa", neutrinoPath, 0, NULL, -1) < 0)
        return 0;
    // Cheats, as on BDM: this game's settings, its pfs0:CHT/ file and the picker, handed to Neutrino.
    // Backing out stays in the menu; an autolaunch never reaches that question.
    if (sbNeutrinoLoadCheats(gHDDPrefix, game->startup, configSet, neutrinoPath, neutrinoExtraArgs) < 0)
        return gAutoLaunchGame == NULL ? 1 : 0;
#ifdef RETROACHIEVEMENTS
    if (!sbGameRAOff(configSet))
        sbNeutrinoPrepareRA(gHDDPrefix, game->startup, "apa", neutrinoPath, neutrinoExtraArgs);
#endif
    if (sysNeutrinoArgsPreflight("apa", apaPart, game->startup, compatMode, gPS2Logo, neutrinoPath, neutrinoExtraArgs, neutrinoVideo, neutrinoGsmComp, 0, -1, NULL) < 0)
        return gAutoLaunchGame == NULL ? 1 : 0; // autolaunch needs the native path to own its teardown

    sysNeutrinoWarnPadEmu(configSet);
    // Honesty toast: the OPL core honors $VMC_N on HDD (mcemu over pfs0:VMC/), but Neutrino has no
    // APA/pfs backing store to open the .bin from post-reset -- its APA support is -bsd=ata
    // -bsdfs=hdl, game image only (NHDDL's HDL backend has the same no-VMC rule). No -mc args can
    // be emitted here; warn instead of silently booting without the card the user configured.
    // Runs pre-deinit so the toast still renders.
    {
        int slot;
        char vmcName[32];
        for (slot = 0; slot < NEUTRINO_VMC_SLOTS; slot++) {
            int slotDisabled = 0;
            vmcName[0] = '\0';
            configGetVMC(configSet, vmcName, sizeof(vmcName), slot);
            configGetVMCDisable(configSet, slot, &slotDisabled);
            if (vmcName[0] != '\0' && !slotDisabled) {
                LOG("[NEUTRINO] apa: VMC slot %d (%s) configured but unsupported -- launching without it\n", slot, vmcName);
                host::ui().warning(_l(_STR_NEUTRINO_VMC_HDD_UNSUPPORTED), 6);
                break;
            }
        }
    }

    // MMCE cross-device game-id (#261); HDD emits no -mc args (no APA/pfs backing store, above), mask 0.
    sbNeutrinoAddHistory(game->startup);
    mmceSendGameID(game->startup, neutrinoPath, 0, neutrinoExtraArgs);

    // game->startup lives in gHddSupport.hdlGames / gAutoLaunchGame, freed below (deinitEx's itemCleanUp or the
    // explicit free). Copy it before the teardown so sysLaunchNeutrino's -elf build is not a UAF read.
    char apaStartup[sizeof(game->startup)];
    snprintf(apaStartup, sizeof(apaStartup), "%s", game->startup);

    if (gAutoLaunchGame == NULL) {
        // Keep-IOP handoff: keep the HDD stack up (NHDDL hands off with its full ATA stack
        // resident) AND the neutrino.elf device (-cwd config/module reads).
        int neutrinoDevMode = host::app().pathToMode(neutrinoPath);
        host::app().deinitEx(sbNeutrinoDeinitException(neutrinoPath), HDD_MODE, neutrinoDevMode); // CAREFUL: itemCleanUp frees gHddSupport.hdlGames/game
    } else {
        host::app().miniDeinit(configSet);
        free(gAutoLaunchGame);
        gAutoLaunchGame = NULL;
        // The game itself is read raw (-bsd=ata -bsdfs=hdl), so this teardown normally drops pfs0:
        // outright. It must NOT when neutrino.elf lives on the OPL data partition: the keep-IOP
        // handoff opens that ELF after this runs, and both the unmount and PDIOC_CLOSEALL would
        // pull it out from under the load. Neutrino resets the IOP itself moments later, which
        // reclaims the mount and the descriptors we leave behind here.
        if ((sbNeutrinoDeinitException(neutrinoPath) & KEEP_PFS_FDS_EXCEPTION) == 0) {
            fileXioUmount("pfs0:");
            fileXioDevctl("pfs:", PDIOC_CLOSEALL, NULL, 0, NULL, 0);
        }
    }

    LOG("[NEUTRINO] apa partition_name=[%s]\n", apaPart);
    // gPS2Logo passes the preference straight through (Neutrino does its own logo work).
    sysLaunchNeutrino("apa", apaPart, apaStartup, compatMode, gPS2Logo, neutrinoPath, neutrinoExtraArgs, neutrinoVideo, neutrinoGsmComp, 0 /* #11 inert: APA is always -bsdfs=hdl */, -1, NULL /* HDD VMC->neutrino deferred (APA/pfs) */);
    return 1;
}

static int hddMcemuSlots[2] = {-2, -2};

/* DVR ISO rows must NEVER fall through to the APA/raw-HDLoader launch path.
 * No substitute OPL core exists: the external pcm720 bsd-dvr Neutrino is required.
 */
static void hddLaunchDvrIso(int id, config_set_t *configSet)
{
    hdd_dvr_iso_t copy;
    host::ui().lock();
    hdd_dvr_iso_t *entry = hddActiveDvr(id);
    if (entry != NULL)
        copy = *entry;
    host::ui().unlock();
    if (!entry)
        return;
    const char *neutrinoPath = sbResolveNeutrinoPath(gHDDPrefix);
    if (!neutrinoPath) {
        host::ui().warning(_l(_STR_NEUTRINO_NOT_FOUND), 6);
        return;
    }
    char dvdPath[sizeof(copy.path)];
    char startup[sizeof(copy.game.startup)];
    char args[256] = "";
    int video = gNeutrinoVideoDefault, gsmComp = gNeutrinoGsmCompDefault;
    int compat = sbGetCompatModes(configSet, 1);
    snprintf(dvdPath, sizeof(dvdPath), "%s", copy.path);
    snprintf(startup, sizeof(startup), "%s", copy.game.startup);
    configGetStrCopy(configSet, CONFIG_ITEM_NEUTRINO_ARGS, args, sizeof(args));
    configGetInt(configSet, CONFIG_ITEM_NEUTRINO_VIDEO, &video);
    configGetInt(configSet, CONFIG_ITEM_NEUTRINO_GSMCOMP, &gsmComp);
    if (sysNeutrinoPreflight("dvr", neutrinoPath, 0, args, -1) < 0)
        return;
    if (sysNeutrinoArgsPreflight("dvr", dvdPath, startup, compat, 0, neutrinoPath, args, video, gsmComp, 0, -1, NULL) < 0)
        return;
    sysNeutrinoWarnPadEmu(configSet);
    sbNeutrinoAddHistory(startup);
    mmceSendGameID(startup, neutrinoPath, 0, args);
    int mode = host::app().pathToMode(neutrinoPath);
    host::app().deinitEx(sbNeutrinoDeinitException(neutrinoPath) | KEEP_DVR_MOUNTS_EXCEPTION, HDD_MODE, mode);
    sysLaunchNeutrino("dvr", dvdPath, startup, compat, 0, neutrinoPath, args, video, gsmComp, 0, -1, NULL);
}

// A mini argv launch carries only startup + data LBA. Resolve the complete HDL
// row through the same read-only walk as the HDD tab before either core sees it.
static int hddResolveAutoLaunchGame(hdl_game_info_t *game)
{
    if (game->start_sector == 0)
        return -1;

    hdl_games_list_t list = {0, NULL};
    int found = 0;
    if (hddGetHDLGamelist(&list) == 0) {
        for (u32 i = 0; i < list.count; i++) {
            if (list.games[i].start_sector != game->start_sector)
                continue;
            // Its CFG was already read under the launcher's startup.
            char startup[sizeof(game->startup)];
            snprintf(startup, sizeof(startup), "%s", game->startup);
            *game = list.games[i];
            if (startup[0] != '\0')
                snprintf(game->startup, sizeof(game->startup), "%s", startup);
            found = 1;
            break;
        }
    }
    hddFreeHDLGamelist(&list);
    return found ? 0 : -1;
}

// pfs0: is mounted write-back (FIO_MT_RDWR), so a card genvmc made this session can have its inode
// only in PFS's RAM cache, while hddGetFileBlockInfo reads the inode sector off the disk. Commit the
// cache before reading a VMC's block map; 1 = committed, 0 = not, and then no map is trusted.
static int hddSyncForVMCMap(void)
{
    int result = fileXioSync(hddPrefix, 0);
    if (result < 0)
        diagLog("HDD VMC map: PFS sync %d", result);
    return result >= 0;
}

// Launch verdict on a hddGetFileBlockInfo() count: the inode's own segment plus at least one data
// segment, and no more than native mcemu's map holds (-ENOMEM). Anything else cannot be trusted.
static int hddClassifyVMCMap(int nparts)
{
    if (nparts > 1)
        return NATIVE_VMC_OK;
    return nparts == -ENOMEM ? NATIVE_VMC_PFS_LIMIT : NATIVE_VMC_LAYOUT_UNKNOWN;
}

int hddVMCMapFits(const char *path)
{
    apa_sub_t parts[APA_MAXSUB + 1];
    pfs_blockinfo_t blocks[HDD_VMC_MAP_ENTRIES];
    int nparts, verdict;

    if (gHDDPrefix == NULL || !hddSyncForVMCMap())
        return -1;
    nparts = hddGetPartitionInfo(gOPLPart, parts);
    if (nparts <= 0 || nparts > 5) {
        diagLog("HDD VMC partition map: %d", nparts);
        return -1; // the launch check would not map this partition either
    }
    nparts = hddGetFileBlockInfo(path, parts, blocks, HDD_VMC_MAP_ENTRIES);
    verdict = hddClassifyVMCMap(nparts);
    LOG("HDDSUPPORT VMC map check on %s: %d\n", path, nparts);
    if (verdict != NATIVE_VMC_OK)
        diagLog("HDD VMC map check on %s: %d", path, nparts);
    if (verdict == NATIVE_VMC_OK)
        return 1;
    return verdict == NATIVE_VMC_PFS_LIMIT ? 0 : -1;
}

void HddSource::launch(item_list_t *itemList, int id, config_set_t *configSet)
{
    int i, size_irx = 0;
    int EnablePS2Logo = 0;
    int result;
    void *irx = NULL;
    char filename[32];
    hdl_game_info_t *game;
    struct cdvdman_settings_hdd *settings;

    // HDD VCD view: hand off to POPSTARTER instead of the HDL/Neutrino path below. Menu-launch only
    // (HDD-VCD autolaunch is out of scope). POPSTARTER's argv[0] is just the VCD name -- that name is
    // all it needs to find <name>.VCD; the __.POPS* partition the VCD lives on is passed OUT OF BAND so
    // POPSTARTER self-mounts it after the loader's IOP reset. HW-VALIDATE: POPSTARTER's exact HDD
    // selector/partition contract is hardware-testable -- POPSLoader proved the shape with a vendored
    // loader; we use the stock ps2sdk loader, the same one the shipping USB/MMCE/SMB VCD launch uses.
    if (gAutoLaunchGame == NULL && (rowView(itemList, id) == LIB_VIEW_PS1)) {
        char vcdName[VCD_NAME_MAX];
        char vcdPart[APA_IDMAX + 1];

        id = sourceId(itemList, id);

        host::ui().lock();
        base_game_info_t *vcd = gHddSupport.activeVcd(id);
        if (vcd == &gHddSupport.emptyVcd) {
            host::ui().unlock();
            return; // stale/invalid id -> nothing to launch
        }
        snprintf(vcdName, sizeof(vcdName), "%s", vcd->name);
        snprintf(vcdPart, sizeof(vcdPart), "%s", gHddSupport.vcdParts[id]);
        int isEmber = cueIsCueEntry(vcd); // read the row's kind while the list is still locked
        host::ui().unlock();

        if (isEmber)
            hddDoLaunchEmber(itemList, vcdName, vcdPart, configSet);
        else
            hddDoLaunchVcd(itemList, vcdName, vcdPart);
        return;
    }

    if (gAutoLaunchGame == NULL && id >= (int)gHddSupport.hdlGames.count && id < hddPs2GameCount() &&
        rowView(itemList, id) == LIB_VIEW_ISO) {
        if (retroploreGameCore(configSet)) {
            host::ui().warning("retrOPLore needs an APA/HDLoader partition for internal HDD games.", 8);
            return;
        }
        hddLaunchDvrIso(id, configSet);
        return;
    }

    if (gAutoLaunchGame == NULL) {
        game = gHddSupport.activeHdl(id);
        if (game == &gHddSupport.emptyHdl)
            return; // stale/invalid id -> nothing to launch
    } else {
        game = gAutoLaunchGame;
        if (game->partition_name[0] == '\0' && hddResolveAutoLaunchGame(game) < 0) {
            LOG("HDD mini launch: no proven HDL partition at sector %u; refusing\n", (unsigned int)game->start_sector);
            return;
        }
    }

    if (const int profile = retroploreGameCore(configSet)) {
        if (hddReadSectors(game->start_sector + OPL_HDD_MODE_PS2LOGO_OFFSET, 1, IOBuffer) < 0) {
            host::ui().warning("Could not check the APA game image before starting retrOPLore.", 8);
            return;
        }
        if (*(u32 *)IOBuffer == ZSO_MAGIC) {
            host::ui().warning("retrOPLore needs an uncompressed APA/HDLoader game.", 8);
            return;
        }
        char partition[sizeof(game->partition_name) + sizeof("hdl:")];
        snprintf(partition, sizeof(partition), "hdl:%s", game->partition_name);
        retroploreLaunch(configSet, profile, gHDDPrefix, HDD_MODE, "-bsd=ata", partition, false, game->startup,
                         nullptr, gAutoLaunchGame != NULL);
        return;
    }

    // D8: Neutrino core gets its own lean path FIRST -- everything below is native-core prep it
    // neither needs nor should be able to die on (see hddTryNeutrinoLaunch).
    if (hddTryNeutrinoLaunch(game, configSet))
        return;

    apa_sub_t parts[APA_MAXSUB + 1];
    char vmc_name[2][32];
    int part_valid = 0, size_mcemu_irx = 0, nparts;
    hdd_vmc_infos_t hdd_vmc_infos;
    memset(&hdd_vmc_infos, 0, sizeof(hdd_vmc_infos_t));

    configGetVMC(configSet, vmc_name[0], sizeof(vmc_name[0]), 0);
    configGetVMC(configSet, vmc_name[1], sizeof(vmc_name[1]), 1);

    if (vmc_name[0][0] || vmc_name[1][0]) {
        nparts = hddGetPartitionInfo(gOPLPart, parts);
        if (nparts > 0 && nparts <= 5) {
            for (i = 0; i < nparts; i++) {
                hdd_vmc_infos.parts[i].start = parts[i].start;
                hdd_vmc_infos.parts[i].length = parts[i].length;
                LOG("HDDSUPPORT hdd_vmc_infos.parts[%d].start : 0x%X\n", i, hdd_vmc_infos.parts[i].start);
                LOG("HDDSUPPORT hdd_vmc_infos.parts[%d].length : 0x%X\n", i, hdd_vmc_infos.parts[i].length);
            }
            part_valid = 1;
        } else
            diagLog("HDD VMC partition map: %d", nparts);
    }

    if (part_valid) {
        char vmc_path[256];
        int vmc_id, have_error = 0;
        vmc_superblock_t vmc_superblock;
        pfs_blockinfo_t blocks[HDD_VMC_MAP_ENTRIES];
        // The block map is read off the disk; commit PFS's cache first (see hddSyncForVMCMap).
        int synced = hddSyncForVMCMap();

        for (vmc_id = 0; vmc_id < 2; vmc_id++) {
            // Slot 1 has this card already (ConfigSet::getVMC). On PFS, "Card" and "card" are two cards.
            if (vmc_id == 1 && hdd_vmc_infos.active && !strcmp(vmc_name[0], vmc_name[1]))
                vmc_name[1][0] = '\0';
            if (vmc_name[vmc_id][0]) {
                have_error = NATIVE_VMC_INVALID;
                hdd_vmc_infos.active = 0;
                if (sysCheckVMC(gHDDPrefix, "/", vmc_name[vmc_id], 0, &vmc_superblock) > 0) {
                    hdd_vmc_infos.flags = vmc_superblock.mc_flag & 0xFF;
                    hdd_vmc_infos.flags |= 0x100;
                    hdd_vmc_infos.specs.page_size = vmc_superblock.page_size;
                    hdd_vmc_infos.specs.block_size = vmc_superblock.pages_per_block;
                    hdd_vmc_infos.specs.card_size = vmc_superblock.pages_per_cluster * vmc_superblock.clusters_per_card;

                    // Check vmc inode block chain (write operation can cause damage)
                    snprintf(vmc_path, sizeof(vmc_path), "%sVMC/%s.bin", gHDDPrefix, vmc_name[vmc_id]);
                    nparts = synced ? hddGetFileBlockInfo(vmc_path, parts, blocks, HDD_VMC_MAP_ENTRIES) : -EIO;
                    if ((have_error = hddClassifyVMCMap(nparts)) == NATIVE_VMC_OK) {
                        hdd_vmc_infos.active = 1;
                        for (i = 0; i < nparts - 1; i++) {
                            hdd_vmc_infos.blocks[i].number = blocks[i + 1].number;
                            hdd_vmc_infos.blocks[i].subpart = blocks[i + 1].subpart;
                            hdd_vmc_infos.blocks[i].count = blocks[i + 1].count;
                            LOG("HDDSUPPORT hdd_vmc_infos.blocks[%d].number     : 0x%X\n", i, hdd_vmc_infos.blocks[i].number);
                            LOG("HDDSUPPORT hdd_vmc_infos.blocks[%d].subpart    : 0x%X\n", i, hdd_vmc_infos.blocks[i].subpart);
                            LOG("HDDSUPPORT hdd_vmc_infos.blocks[%d].count      : 0x%X\n", i, hdd_vmc_infos.blocks[i].count);
                        }
                    } else
                        diagLog("HDD VMC slot %d map: %d", vmc_id + 1, nparts);
                }

                if (have_error) {
                    if (gAutoLaunchGame == NULL) {
                        char error[256];
                        if (have_error == NATIVE_VMC_PFS_LIMIT)
                            snprintf(error, sizeof(error), _l(_STR_ERR_VMC_PFS_LIMIT_CONTINUE), vmc_name[vmc_id], (vmc_id + 1));
                        else if (have_error == NATIVE_VMC_LAYOUT_UNKNOWN)
                            snprintf(error, sizeof(error), _l(_STR_ERR_VMC_LAYOUT_CONTINUE), vmc_name[vmc_id], (vmc_id + 1));
                        else
                            snprintf(error, sizeof(error), _l(_STR_ERR_VMC_CONTINUE), vmc_name[vmc_id], (vmc_id + 1));
                        if (!host::ui().msgBox(error, 1, NULL))
                            return;
                    } else
                        LOG("VMC error\n");
                }
            } else
                hdd_vmc_infos.active = 0; // no card for this slot: write it inactive, so a card from an aborted launch cannot linger

            // This write covers the slot's marker, so its position is found once and reused with a full-payload bound.
            int slotWord = nativeVmcSlotWord(&hdd_mcemu_irx, size_hdd_mcemu_irx, vmc_id, hddMcemuSlots, sizeof(hdd_vmc_infos_t));
            if (slotWord >= 0) {
                if (hdd_vmc_infos.active)
                    size_mcemu_irx = size_hdd_mcemu_irx;
                memcpy(&((u32 *)&hdd_mcemu_irx)[slotWord], &hdd_vmc_infos, sizeof(hdd_vmc_infos_t));
            }
        }
    }

    if (gRememberLastPlayed) {
        configSetStr(configGetByType(CONFIG_LAST), "last_played", game->startup);
        host::app().saveConfig(CONFIG_LAST, 0);
    }

    char gid[5];
    configGetDiscIDBinary(configSet, gid);

    int dmaType = 0, dmaMode = 7, compatMode = sbGetCompatModes(configSet, 0);
    configGetInt(configSet, CONFIG_ITEM_DMA, &dmaMode);
    if (dmaMode < 3)
        dmaType = 0x20;
    else {
        dmaType = 0x40;
        dmaMode -= 3;
    }
    hddSetTransferMode(dmaType, dmaMode);
    // gHDDSpindown [0..20] -> spindown [0..240] -> seconds [0..1200]
    hddSetIdleTimeout(gHDDSpindown * 12);

    if (gHddSupport.hdProKitDetected) {
        size_irx = size_hdd_hdpro_cdvdman_irx;
        irx = &hdd_hdpro_cdvdman_irx;
    } else {
        size_irx = size_hdd_cdvdman_irx;
        irx = &hdd_cdvdman_irx;
    }

    // sbPrepare sets `i` only when it finds the patch zone. Without one, `i` is uninitialised or left over
    // from the VMC loops above, and every settings write below would land at that offset.
    if (sbPrepare(NULL, configSet, size_irx, static_cast<void **>(irx), &i, 1) < 0)
        return;
    sbEnsureIgrUsbDrivers(compatMode);

#ifdef RETROACHIEVEMENTS
    RaPatchLaunch patch(gHDDPrefix, game->startup, configSet, NULL, game->start_sector);
#endif
    if (gHDDPrefix != NULL) {
#ifdef RETROACHIEVEMENTS
        if (!sbGameRAOff(configSet))
            sbLoadWatchList(gHDDPrefix, game->startup);
#endif
        if ((result = sbLoadCheats(gHDDPrefix, game->startup, configSet)) < 0) {
            // #265: let the user back out instead of sitting through the whole load. The helper does
            // the sbUnprepare itself -- see include/supportbase.h; skipping it breaks the NEXT launch.
            // `settings` is not assigned until below, so derive the common block from the IRX base.
            if (!sbCheatsMissingContinue((u8 *)irx + i, result))
                return;
        }
        sbLoadImage(gHDDPrefix, game->startup);
        sbLoadPnachPatches(gHDDPrefix, NULL, game->startup, configSet);
    } else {
#ifdef RETROACHIEVEMENTS
        ClearWatchList();
#endif
        pnachClearBlob();
        LOG("HDDSUPPORT launch: no persistent PFS data home; skipping HDD cheats/image sidecars\n");
    }

    settings = (struct cdvdman_settings_hdd *)((u8 *)irx + i);
#ifdef RETROACHIEVEMENTS
    sbSettleNetPad(configSet, &settings->common, 1); // here: a launch without a data home needs it too
#endif

    // patch 48bit flag
    settings->common.media = hddIs48bit() & 0xff;

    // patch start_sector
    settings->lba_start = game->start_sector;

    // Real media size, for CDVDMAN's out-of-bounds read emulation (upstream OPL #1763). The ISO9660
    // PVD cannot be trusted for this: badly mastered discs understate it and read data past the end
    // of the volume by raw LBA.
    settings->common.mediaLsnCount = game->total_size_in_kb / 2;

    if (configGetStrCopy(configSet, CONFIG_ITEM_ALTSTARTUP, filename, sizeof(filename)) == 0)
        strcpy(filename, game->startup);

    if (gPS2Logo)
        EnablePS2Logo = CheckPS2Logo(0, game->start_sector + OPL_HDD_MODE_PS2LOGO_OFFSET);

    // Check for ZSO to correctly adjust layer1 start
    settings->common.layer1_start = 0; // cdvdman will read it from APA header
    hddReadSectors(game->start_sector + OPL_HDD_MODE_PS2LOGO_OFFSET, 1, IOBuffer);
    if (*(u32 *)IOBuffer == ZSO_MAGIC && ziso_init((ZISO_header *)IOBuffer, *(u32 *)((u8 *)IOBuffer + sizeof(ZISO_header))) == 0) {
        probed_fd = 0;
        probed_lba = game->start_sector + OPL_HDD_MODE_PS2LOGO_OFFSET;
        // A failed read leaves the ZSO header in IOBuffer; keep the APA header's layer-1 start then.
        u32 maxLBA = (ziso_read_sector(IOBuffer, 16, 1) == 1) ? *(u32 *)(IOBuffer + 80) : 0;
        if (maxLBA > 0 && maxLBA < ziso_total_block) {   // dual layer check
            settings->common.layer1_start = maxLBA - 16; // adjust second layer start
        }
        // For compressed images the partition size does not match the media size.
        settings->common.mediaLsnCount = ziso_total_block;
    }

    // D8: Neutrino never reaches this point (hddTryNeutrinoLaunch handled it at the top) --
    // everything from here on is the NATIVE (embedded cdvdman) launch only.

    // MMCE cross-device game-id (#261): push the HDL disc id to a present MMCE card before the HDD
    // teardown (self-probes mmce0/mmce1; no-ops if no card / feature off). Read `game` before deinit.
    sysAddHistoryRecord(filename);
    mmceSendGameID(game->startup, NULL, 0);

    if (gAutoLaunchGame == NULL) {
        host::app().deinit(NO_EXCEPTION, HDD_MODE); // CAREFUL: deinit will call hddCleanUp, so gHddSupport.hdlGames/game will be freed
    } else {
        host::app().miniDeinit(configSet);

        free(gAutoLaunchGame);
        gAutoLaunchGame = NULL;

        fileXioUmount("pfs0:");
        fileXioDevctl("pfs:", PDIOC_CLOSEALL, NULL, 0, NULL, 0);
    }

    settings->common.fakemodule_flags |= FAKE_MODULE_FLAG_DEV9;
    settings->common.fakemodule_flags |= FAKE_MODULE_FLAG_ATAD;

    // adjust ZSO cache
    settings->common.zso_cache = hddCacheSize;

    sysLaunchLoaderElf(filename, "HDD_MODE", size_irx, static_cast<void **>(irx), size_mcemu_irx, hdd_mcemu_irx, EnablePS2Logo, compatMode);
}

int hddPs1IdPartition(item_list_t *itemList, int id, char *out, int outSize)
{
    if (itemList == NULL || out == NULL || outSize <= 0 || gHddSupport.vcdParts == NULL)
        return 0;
    int row = gsOf(itemList)->sourceId(itemList, id);
    if (row < 0 || row >= gHddSupport.vcdGameCount || gHddSupport.vcdParts[row][0] == '\0')
        return 0;
    int n = snprintf(out, outSize, "hdd0:%s", gHddSupport.vcdParts[row]);
    return n > 0 && n < outSize;
}

int hddReadPs1RowId(const char *partition, const char *name, int kind, char *out, int outSize)
{
    if (partition == NULL || strncmp(partition, "hdd0:", 5) || name == NULL || out == NULL || outSize <= 0 ||
        partition[5] == '\0' || strpbrk(partition + 5, ":/\\") != NULL)
        return 0;
    const char *part = partition + 5;
    if (kind == PS1_ROW_VCD && vcdPopsPartitionTitleOffset(part)) {
        // The validated PP label already supplies the serial, so no mount is needed.
        if (vcdExtractGameId(part + 3, out, outSize))
            return 1;
        // Convert Form B (AAAA-NNNNN[.NN]) to canonical AAAA_NNN.NN before validation.
        char normalized[16];
        if (part[7] == '-' &&
            snprintf(normalized, sizeof(normalized), "%.4s_%.3s.%.2s", part + 3, part + 8, part + 11) == 11 &&
            vcdExtractGameId(normalized, out, outSize))
            return 1;
        int n = snprintf(out, outSize, "%.10s", part + 3);
        return n > 0 && n < outSize;
    }

    // The persistent ART/CFG mount must never be disturbed. Do not steal an occupied scratch slot.
    const bool liveHome = gHDDPrefix != NULL && !strcmp(gOPLPart, partition);
    if (!liveHome && fileXioMount("pfs1:", partition, FIO_MT_RDONLY) != 0)
        return 0;
    const char *root = kind == PS1_ROW_CUE ? hddEmberRoot(liveHome) : liveHome ? "pfs0:/" : "pfs1:/";
    int found = 0;
    if (kind == PS1_ROW_CUE) {
        char image[640];
        found = cueResolveFirstDiscImage(root, name, image, sizeof(image)) &&
                retrogemGetPs1ImageGameID(image, out, outSize);
    } else {
        char image[256];
        int n = snprintf(image, sizeof(image), "%s%s.VCD", root, name);
        found = n > 0 && n < (int)sizeof(image) && retrogemGetVcdGameID(image, out, outSize);
    }
    if (!liveHome)
        fileXioUmount("pfs1:");
    return found;
}

// Pooled POPS rows carry their size from enumeration. For an Ember or one-game PP.
// row, inspect only the selected game's partition and cache the result on that row.
static u32 hddVcdResolveSize(int id, u8 *format = NULL)
{
    char part[APA_IDMAX + 1], name[ISO_GAME_NAME_MAX + 1], mountSrc[64];
    struct stat st;

    host::ui().lock();
    if (gHddSupport.vcdGames == NULL || gHddSupport.vcdParts == NULL || id < 0 || id >= gHddSupport.vcdGameCount) {
        host::ui().unlock();
        return 0;
    }
    u32 sizeMB = gHddSupport.vcdGames[id].sizeMB;
    const bool sizeKnown = sizeMB != 0 || gHddSupport.vcdGames[id].ps1SizeKnown;
    const bool ember = cueIsCueEntry(&gHddSupport.vcdGames[id]);
    u8 image = ember ? gHddSupport.vcdGames[id].media : (u8)CUE_IMAGE_NONE;
    snprintf(part, sizeof(part), "%s", gHddSupport.vcdParts[id]);
    snprintf(name, sizeof(name), "%s", gHddSupport.vcdGames[id].name);
    host::ui().unlock();

    if (format != NULL)
        *format = image;
    if ((sizeKnown && image != CUE_IMAGE_PENDING) || !sbConfigStatSizeEnabled() || (!ember && !hddIsPopsPartitionGame(part)))
        return sizeMB;

    snprintf(mountSrc, sizeof(mountSrc), "hdd0:%s", part);
    const bool liveHome = gHDDPrefix != NULL && !strcmp(gOPLPart, mountSrc);
    if (!liveHome) {
        // Recover the scratch slot if the previous unmount was busy.
        fileXioUmount("pfs1:");
        if (fileXioMount("pfs1:", mountSrc, FIO_MT_RDONLY) != 0)
            return sizeMB;
    }
    const char *root = ember ? hddEmberRoot(liveHome) : liveHome ? "pfs0:/" : "pfs1:/";
    bool measured = false;
    if (ember) {
        const u32 trackSize = cueGameSizeMB(root, name, image, measured);
        if (measured)
            sizeMB = trackSize;
    } else {
        char imagePath[24];
        snprintf(imagePath, sizeof(imagePath), "%sIMAGE0.VCD", root);
        measured = stat(imagePath, &st) == 0;
        if (measured)
            sizeMB = (u32)(st.st_size >> 20);
    }
    if (!liveHome)
        fileXioUmount("pfs1:");
    if (format != NULL)
        *format = image;

    host::ui().lock();
    if (gHddSupport.vcdGames != NULL && gHddSupport.vcdParts != NULL && id < gHddSupport.vcdGameCount &&
        strcmp(gHddSupport.vcdGames[id].name, name) == 0 && strcmp(gHddSupport.vcdParts[id], part) == 0 &&
        cueIsCueEntry(&gHddSupport.vcdGames[id]) == ember) {
        if (measured) {
            gHddSupport.vcdGames[id].sizeMB = sizeMB;
            gHddSupport.vcdGames[id].ps1SizeKnown = 1;
        }
        if (ember && image != CUE_IMAGE_PENDING)
            gHddSupport.vcdGames[id].media = image;
    }
    host::ui().unlock();
    return sizeMB;
}

// Direct Info rows carry their exact owner entry; favourites carry a stack copy.
void HddSource::ps1Size(item_list_t *, base_game_info_t *game, config_set_t *config)
{
    if (game == NULL || config == NULL || !sbConfigStatSizeEnabled())
        return;
    host::ui().lock();
    int id = -1;
    if (gHddSupport.vcdGames != NULL) {
        for (int i = 0; i < gHddSupport.vcdGameCount; i++) {
            if (game == &gHddSupport.vcdGames[i]) {
                id = i;
                break;
            }
        }
    }
    if (id < 0)
        id = gHddSupport.findVcdByName(game->name);
    host::ui().unlock();
    if (id >= 0) {
        u8 image = CUE_IMAGE_NONE;
        configSetInt(config, CONFIG_ITEM_SIZE, hddVcdResolveSize(id, &image));
        const char *format = cueImageFormat(image);
        if (format != NULL)
            configSetStr(config, CONFIG_ITEM_FORMAT, format);
    }
}

config_set_t *HddSource::config(item_list_t *itemList, int id)
{
    char path[256];
    char vcdId[VCD_ID_MAX];
    config_set_t *config;

    // VCD (PS1) view: `id` indexes gHddSupport.vcdGames, NOT gHddSupport.hdlGames. The list itself is discoverable from
    // APA even when the persistent config/art PFS home is temporarily unavailable. In that state
    // return a runtime-only config instead of dereferencing a NULL prefix or hiding the whole list.
    if (rowView(itemList, id) == LIB_VIEW_PS1) {
        int vcdRow = sourceId(itemList, id);
        hddVcdResolveSize(vcdRow); // Lazy details are cached on the selected row.
        base_game_info_t *g = gHddSupport.activeVcd(vcdRow);
        if (gHDDPrefix != NULL) {
            char partition[64];
            const char *memoRoot = hddPs1IdPartition(itemList, id, partition, sizeof(partition)) ? partition : gHDDPrefix;
            return sbPopulateConfigIn(g, gHDDPrefix, "/", NULL, memoRoot);
        }

        config = configAlloc(0, NULL, NULL);
        if (config == NULL)
            return NULL;
        configSetStr(config, CONFIG_ITEM_NAME, g->name);
        configSetInt(config, CONFIG_ITEM_SIZE, g->sizeMB);
        // An Ember row shares this array: badge the image it boots, as sbPopulateConfig does.
        const char *format = cueIsCueEntry(g) ? cueImageFormat(g) : "VCD";
        if (format != NULL)
            configSetStr(config, CONFIG_ITEM_FORMAT, format);
        sbSetDiscAttributes(config, 1, 1);
        configSetStr(config, CONFIG_ITEM_STARTUP,
                     vcdExtractGameId(g->name, vcdId, sizeof(vcdId)) ? vcdId : g->name);
        return config;
    }

    int hddId = sourceId(itemList, id);
    hdl_game_info_t snapshot;
    host::ui().lock();
    hdd_dvr_iso_t *dvr = hddActiveDvr(hddId);
    if (dvr != NULL)
        snapshot = dvr->game;
    host::ui().unlock();
    hdl_game_info_t *game = dvr ? &snapshot : gHddSupport.activeHdl(hddId);

    if (gHDDPrefix != NULL) {
        snprintf(path, sizeof(path), "%sCFG/%s.cfg", gHDDPrefix, game->startup);
        config = configAlloc(0, NULL, path);
        if (config != NULL) {
            if (configRead(config))
                config->allowEmptyFileRemoval();
            else
                config->allowEmptyFileRemovalAfterWrite();
        }
    } else {
        config = configAlloc(0, NULL, NULL); // metadata only; no unsafe/imaginary save destination
    }
    if (config == NULL)
        return NULL;

    configSetStr(config, CONFIG_ITEM_NAME, game->name);
    configSetInt(config, CONFIG_ITEM_SIZE, game->total_size_in_kb >> 10);
    configSetStr(config, CONFIG_ITEM_FORMAT, dvr ? "ISO" : "HDL");
    sbSetDiscAttributes(config, 0, game->disctype == SCECdPS2CD);
    configSetStr(config, CONFIG_ITEM_STARTUP, game->startup);

    return config;
}

int HddSource::image(item_list_t *itemList, char *folder, int isRelative, char *value, char *suffix, GSTEXTURE *resultTex, short psm)
{
    char path[256];

    // The APA/HDL list is allowed to exist without a persistent PFS data home, but relative ART is
    // not. Park the lookup cheaply instead of formatting a path through NULL; a later successful
    // data-home mount invalidates the miss generation above and re-arms artwork. Absolute theme
    // image requests remain independent and are still allowed.
    if (isRelative && gHDDPrefix == NULL)
        return ERR_BAD_FILE;

    if (isRelative)
        snprintf(path, sizeof(path), "%s%s/%s_%s", gHDDPrefix, folder, value, suffix);
    else
        snprintf(path, sizeof(path), "%s%s_%s", folder, value, suffix);
    return texDiscoverArt(resultTex, path);
}

int HddSource::textId(item_list_t *itemList)
{
    return _STR_HDD_GAMES;
}

int HddSource::iconId(item_list_t *itemList)
{
    return HDD_ICON;
}

// This may be called, even if hddInit() was not.
void HddSource::cleanUp(item_list_t *itemList, int exception)
{
    LOG("HDDSUPPORT CleanUp\n");

    // A THREAD IS STILL READING. cacheEnd() could not join the art worker before this teardown began,
    // so it is parked inside a device read right now. Unmounting pfs under it -- and above all
    // PDIOC_CLOSEALL, which closes EVERY pfs descriptor in the process, the BGM decoder's included --
    // is how a clean exit becomes a black-screen hang: the next read returns permanent EOF and the
    // thread that owns it never comes back, so whoever waits for it waits forever.
    //
    // Skipping both is safe either way. NOT because the handoff resets the IOP -- the keep-IOP
    // paths inherit whatever we leave behind -- but because unmounting under a live reader never is.
    if (gArtAbandoned) {
        LOG("HDDSUPPORT CleanUp: art worker abandoned mid-read -- leaving pfs mounted\n");
        if ((*hddInstance()).enabled) {
            hddFreeHDLGamelist(&gHddSupport.hdlGames);
            gHddSupport.hdlListBuilt = 0;
            gHddSupport.freeVcdGameList();
            hddDvrCleanUp(1); // never unmount beneath an abandoned reader
        }
        return;
    }

    if ((*hddInstance()).enabled) {
        hddFreeHDLGamelist(&gHddSupport.hdlGames);
        gHddSupport.hdlListBuilt = 0;
        gHddSupport.freeVcdGameList();
        hddDvrCleanUp(exception & (KEEP_DVR_MOUNTS_EXCEPTION | KEEPIOP_EXCEPTION));

        // pfs1: is a scratch slot used by HDD scans/settings and historically gets torn down even
        // when pfs0: is deliberately spared. Do not broaden UNMOUNT_EXCEPTION to pfs1: -- Apps and
        // Ember also use that flag. Only a child ELF explicitly resolved from pfs1: gets the narrow
        // KEEP_PFS1_EXCEPTION added by sbLoaderDeinitException().
        if ((exception & KEEP_PFS1_EXCEPTION) == 0)
            fileXioUmount("pfs1:");
        if ((exception & UNMOUNT_EXCEPTION) == 0)
            fileXioUmount(hddPrefix);
    }

    gHddSupport.cleanUpSupportModules(exception);
}

void HddSupport::cleanUpSupportModules(int exception)
{
    // UI may have loaded modules outside of HDD mode, so deinitialize regardless of the enabled status.
    if (supportModulesLoaded) {
        // PDIOC_CLOSEALL closes EVERY pfs descriptor in the IOP. Ember/wLaunchELF keep the broader
        // IOP state and therefore use KEEPIOP_EXCEPTION; an external Neutrino/POPSTARTER ELF hosted
        // on PFS only needs those descriptors long enough for sysLoadELFKeepIOP to open the child,
        // so it uses the narrower KEEP_PFS_FDS_EXCEPTION.
        if ((exception & (KEEPIOP_EXCEPTION | KEEP_PFS_FDS_EXCEPTION)) == 0)
            fileXioDevctl("pfs:", PDIOC_CLOSEALL, NULL, 0, NULL, 0);

        // Whatever the handoff is, commit what has been written so far: the next thing to happen to
        // this drive may be a power cut. Harmless to a keep-IOP child, which reads through the mount.
        hddFlushCache();

        supportModulesLoaded = 0;
        gHDDPrefix = NULL; // pfs0: is no longer a valid persistent data-home mount marker
    }
}

int HddSource::checkVmc(item_list_t *itemList, char *name, int createSize)
{
    // A new card asks PFS for all of its zones up front (genvmc), the best chance of a block map
    // short enough for native mcemu; the flag only affects creation.
    return gHDDPrefix != NULL ? sysCheckVMCEx(gHDDPrefix, "/", name, createSize, NULL, VMC_CREATE_PFS_RESERVE) : -1;
}

// This may be called, even if hddInit() was not.
void HddSource::shutdown(item_list_t *itemList)
{
    LOG("HDDSUPPORT Shutdown\n");

    if ((*hddInstance()).enabled) {
        hddFreeHDLGamelist(&gHddSupport.hdlGames);
        gHddSupport.hdlListBuilt = 0;
        gHddSupport.freeVcdGameList();
        hddDvrCleanUp(0);
        fileXioUmount("pfs1:");
        fileXioUmount(hddPrefix);
    }

    gHddSupport.shutdownSupportModules();
    gHddSupport.shutdownBaseModules();
}

void HddSupport::shutdownSupportModules()
{
    // UI may have loaded modules outside of HDD mode, so deinitialize regardless of the enabled status.
    if (supportModulesLoaded) {
        /* Close all files */
        fileXioDevctl("pfs:", PDIOC_CLOSEALL, NULL, 0, NULL, 0);

        // Exit and power-off end here, and the console may lose power before DEV9's own STANDBY
        // IMMEDIATE runs (it only runs once DEV9's refcount reaches zero). Commit the write cache.
        // Terminal only: on a launch from another device the drive stays powered, and a flush would
        // spin up an idle disk and stall the handoff for nothing.
        if (gDeinitTerminal)
            hddFlushCache();

        supportModulesLoaded = 0;
        gHDDPrefix = NULL; // pfs0: is no longer a valid persistent data-home mount marker
    }
}

void HddSupport::shutdownBaseModules()
{
    if (modulesLoadCount > 0) {
        // The single logical ATA owner is released once per shutdown. A non-terminal game launch
        // must NOT idle the HDD: the selected game may still need ATA via BDM (massN:) after this
        // cleanup, as POPSTARTER's post-deinit ELF read does. The next page entry reuses the
        // resident modules and the retained DEV9 owner.
        modulesLoadCount = 0;

        // Only power DEV9 down on a TERMINAL teardown (exit/poweroff). On the launch path this
        // shutdown runs for every non-selected page, and powering DEV9 off here kills the ATA bus
        // BEFORE bdmLaunchVcd's post-deinit POPSTARTER.ELF read from the ATA-backed massN: mount --
        // the elf-loader then returns into deinit'd OPL: the 4236edf6-class black-screen freeze.
        // On a real exit the flush happened in shutdownSupportModules; idle before dropping our
        // DEV9 reference, since other users (ETH/UDPBD) may keep DEV9 itself powered.
        if (gDeinitTerminal) {
            hddSetIdleImmediate();
            sysShutdownDev9();
        }
    }
}

static int hddLoadGameListCache(hdl_games_list_t *cache)
{
    char filename[256];
    FILE *file;
    hdl_game_info_t *games;
    int result, size, count;

    if (!gHDDGameListCache || gHDDPrefix == NULL)
        return 1; // cache is optional PFS data; live APA scanning does not depend on it

    hddFreeHDLGamelist(cache);

    sprintf(filename, "%sgames.bin", gHDDPrefix);
    file = fopen(filename, "rb");
    if (file != NULL) {
        fseek(file, 0, SEEK_END);
        size = ftell(file);
        rewind(file);

        count = size / sizeof(hdl_game_info_t);
        if (count > 0) {
            games = static_cast<hdl_game_info_t *>(memalign(64, count * sizeof(hdl_game_info_t)));
            if (games != NULL) {
                if (fread(games, sizeof(hdl_game_info_t), count, file) == (size_t)count) {
                    cache->count = count;
                    cache->games = games;
                    LOG("hddLoadGameListCache: %d games loaded.\n", count);
                    result = 0;
                } else {
                    LOG("hddLoadGameListCache: I/O error.\n");
                    free(games);
                    result = EIO;
                }
            } else {
                LOG("hddLoadGameListCache: failed to allocate memory.\n");
                result = ENOMEM;
            }
        } else {
            result = -1; // Empty file
        }

        fclose(file);
    } else {
        result = ENOENT;
    }

    return result;
}

static int hddUpdateGameListCache(hdl_games_list_t *cache, hdl_games_list_t *game_list)
{
    char filename[256];
    FILE *file;
    int result, i, j, modified;

    if (!gHDDGameListCache || gHDDPrefix == NULL)
        return 1; // no persistent PFS home: keep the live list in RAM and skip games.bin writes

    if (cache->count > 0) {
        modified = 0;
        for (i = 0; (u32)i < cache->count; i++) {
            for (j = 0; (u32)j < game_list->count; j++) {
                if (strncmp(cache->games[i].partition_name, game_list->games[j].partition_name, APA_IDMAX + 1) == 0)
                    break;
            }

            if ((u32)j == game_list->count) {
                LOG("hddUpdateGameListCache: game added.\n");
                modified = 1;
                break;
            }
        }

        if ((!modified) && (game_list->count != cache->count)) {
            LOG("hddUpdateGameListCache: game removed.\n");
            modified = 1;
        }
    } else {
        modified = (game_list->count > 0) ? 1 : 0;
    }

    if (!modified)
        return 0;
    LOG("hddUpdateGameListCache: caching new game list.\n");

    sprintf(filename, "%sgames.bin", gHDDPrefix);
    if (game_list->count > 0) {
        file = fopen(filename, "wb");
        if (file != NULL) {
            result = (fwrite(game_list->games, sizeof(hdl_game_info_t), game_list->count, file) == game_list->count) ? 0 : EIO;
            fclose(file);
        } else {
            result = EIO;
        }
    } else {
        // Last game deleted.
        remove(filename);
        result = 0;
    }

    return result;
}

int hddIsPresent()
{
    // the only thing that currently uses ata_device_identify is ATA_DEVCTL_GET_HIGHEST_UDMA_MODE, so this is the best method to check for presence via xhdd (for now anyways)
    // ideally, we'd only have ata_device_identify
    return fileXioDevctl("xhdd0:", ATA_DEVCTL_GET_HIGHEST_UDMA_MODE, NULL, 0, NULL, 0) >= 0;
}

char *HddSource::prefix(item_list_t *itemList)
{
    return gHDDPrefix;
}

int HddSource::artArchivePath(item_list_t *itemList, char *out, int outSize)
{
    (void)itemList;
    if (out == NULL || outSize <= 0)
        return -1;
    if (gHDDPrefix == NULL)
        return -1;
    int n = snprintf(out, outSize, "%sART/art.tar", gHDDPrefix);
    return (n > 0 && n < outSize) ? 1 : -1;
}

void HddSource::launchCue(item_list_t *itemList, const char *vcdName, config_set_t *configSet)
{
    launchVcd(itemList, vcdName, configSet);
}

// ---- exported free entry points (declared in include/hddsupport.h) ---------------------------
// Other translation units (autolaunch, settingsio, the art loaders, the Settings page) keep calling
// these; each forwards to the single gHddSupport instance.

int hddLoadModules(void)
{
    return gHddSupport.loadModules();
}

int hddDiagLoadModulesReady(void)
{
    return gHddSupport.diagLoadModulesReady();
}

// An in-menu IOP reset unloads every module; forget the latches so the next refresh loads them again.
// Ported from RIPPS2 build 115 (akilluminati47/RIPPS2).
void hddIopWasReset(void)
{
    gHddSupport.modulesLoaded = gHddSupport.modulesLoadCount = gHddSupport.supportModulesLoaded = 0;
    hddDvrDrvLoaded = hddDvrDriverTried = hddDvrDriverReady = 0;
    // pfs0: went with the modules. With the HDD page Off the source never registered, so no cleanUp ran to
    // clear this; left set, hddMountSupportHome takes the home for mounted and settings on APA cannot save.
    gHDDPrefix = NULL;
}

int hddModulesAreLoaded(void)
{
    return gHddSupport.modulesLoaded != 0;
}

void hddVcdInvalidateCache(void)
{
    gHddSupport.invalidateVcdCache();
}

void hddRequestHdlRescan(void)
{
    gHddSupport.hdlRescanGen++;
    gHddSupport.forceUpdate = 1;
    gHddSupport.hdlListBuilt = 0;
}

int hddGetLiveOplHomeSelection(void)
{
    return gHddSupport.getLiveOplHomeSelection();
}

int hddGetOplHomeSelection(void)
{
    return gHddSupport.getOplHomeSelection();
}

int hddResolveLiveOplDataPath(const char *relativePath, char *out, int outSize)
{
    return gHddSupport.resolveLiveOplDataPath(relativePath, out, outSize);
}

int hddOplHomeSelectionPending(void)
{
    return gHddSupport.oplHomePending >= 0;
}

void hddDiscardOplHomeSelection(void)
{
    gHddSupport.oplHomePending = -1;
}

int hddOplHomeSelectionNeedsTargetSave(void)
{
    return gHddSupport.oplHomeSelectionNeedsTargetSave();
}

int hddMountSelectedOplHome(char *prefix, int prefixLen)
{
    return gHddSupport.mountSelectedOplHome(prefix, prefixLen);
}

void hddUnmountSelectedOplHome(void)
{
    fileXioUmount("pfs1:");
}

int hddCommitOplHomeSelection(void)
{
    return gHddSupport.commitOplHomeSelection();
}

// Free-function entry points for callers outside the source (autolaunch, the art loaders).
void hddLaunchGame(item_list_t *itemList, int id, config_set_t *configSet)
{
    hddInstance()->launch(itemList, id, configSet);
}

int hddGetArtArchivePath(item_list_t *itemList, char *out, int outSize)
{
    return hddInstance()->artArchivePath(itemList, out, outSize);
}

int HddSource::ps1SaveDir(item_list_t *itemList, int id, const char *name, int *ember, char *directory, int directorySize,
                          char *partition, int partitionSize)
{
    int i, n;
    if (gHddSupport.vcdParts == NULL || name == NULL || !ps1RowKind(itemList, id, ember))
        return 0;
    i = sourceId(itemList, id);
    if (gHddSupport.activeVcd(i) == &gHddSupport.emptyVcd || strcmp(gHddSupport.activeVcd(i)->name, name) != 0) {
        // Favourites can keep a source id from before a refresh. Resolve a unique name, but never
        // pick an arbitrary partition when names collide.
        i = -1;
        for (int candidate = 0; candidate < gHddSupport.vcdGameCount; candidate++) {
            if (strcmp(gHddSupport.vcdGames[candidate].name, name) == 0) {
                if (i >= 0)
                    return 0;
                i = candidate;
            }
        }
        if (i < 0 || cueIsCueEntry(&gHddSupport.vcdGames[i]) != *ember)
            return 0;
    }
    if (*ember) {
        char mountSource[APA_IDMAX + 6];
        const bool bare = gHddSupport.vcdGames[i].vcdFolder != 0; // from the scan: this runs every frame
        snprintf(mountSource, sizeof(mountSource), "hdd0:%s", gHddSupport.vcdParts[i]);
        if (gHDDPrefix != NULL && !strcmp(gOPLPart, mountSource)) {
            partition[0] = '\0';
            return saveIconPs1Directory(bare ? "pfs0:" : "pfs0:/", name, 1, directory, directorySize);
        }
        n = snprintf(partition, partitionSize, "%s", mountSource);
        return n > 0 && n < partitionSize && saveIconPs1Directory(bare ? "pfs1:" : "pfs1:/", name, 1, directory, directorySize);
    }
    // POPSTARTER's VMC home is __common/POPS, whichever partition holds the VCD.
    if (gHDDPrefix != NULL && !strcmp(gOPLPart, "hdd0:__common")) {
        partition[0] = '\0';
        return saveIconPs1Directory("pfs0:/", name, 0, directory, directorySize);
    }
    n = snprintf(partition, partitionSize, "hdd0:__common");
    return n > 0 && n < partitionSize && saveIconPs1Directory("pfs1:/", name, 0, directory, directorySize);
}

int HddSource::saveCueSettings(item_list_t *itemList, int id, const char *name, config_set_t *configSet)
{
    char mountSrc[APA_IDMAX + 6];
    int idx, result = 0;
    (void)itemList;
    (void)id;

    if (name == NULL || !cueNameLaunchable(name))
        return 0;

    // The scan and this write share pfs1:. Leave the live pfs0: data-home mount alone.
    if (!hddBlockIo())
        return 0;
    idx = gHddSupport.findVcdByName(name);
    if (idx < 0) {
        gHddSupport.buildVcdGameList();
        idx = gHddSupport.findVcdByName(name);
    }
    if (idx >= 0 && cueIsCueEntry(&gHddSupport.vcdGames[idx])) {
        snprintf(mountSrc, sizeof(mountSrc), "hdd0:%s", gHddSupport.vcdParts[idx]);
        fileXioUmount("pfs1:");
        if (fileXioMount("pfs1:", mountSrc, FIO_MT_RDWR | HDD_PFS_MT_WRITETHROUGH) == 0) {
            result = cueSaveGameSettings(hddEmberRoot(false), name, configSet);
            fileXioUmount("pfs1:");
        }
    }
    ioBlockOps(0);
    return result;
}
