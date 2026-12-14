#include "include/host.h"
#include "include/sema_lock.h"
#include "include/opl.h"
#include "include/lang.h"
#include "include/gui.h"
#include "include/supportbase.h"
#include "include/bdmsupport.h"
#include "include/bdmint.h"
#include "include/vcdsupport.h"
#include "include/cuesupport.h" // PS1 rows can belong to either core; the ROW decides
#include "include/libview.h"    // libViewActive / libListViewActive -- which list this page shows
#include "include/folderbrowse.h"
#include "include/util.h"
#include "include/themes.h"
#include "include/textures.h"
#include "include/texcache.h"
#include "include/ioman.h"
#include "include/launchdiag.h" // UDPBD hang-triage stage markers (inert unless a udp launch arms them)
#include "include/system.h"
#include "include/ethsupport.h"   // ethGetModulesLoaded() for the UDPBD<->SMB NIC interlock
#include "include/udpfssupport.h" // udpfsGetModulesLoaded() -- symmetric backstop vs the udpfs_ioman filesystem stack
#include "include/mmcesupport.h"  // mmceSendGameID() cross-device game-id (#261)
#include "include/extern_irx.h"
#include "include/cheatman.h"
#include "include/sound.h"
#include "include/bdmevent.h"
#include "include/favsupport.h" // loadFavourites -- a reappearing slot rejoins All Games
#include "modules/iopcore/common/cdvd_config.h"

#include <usbhdfsd-common.h>

#include "include/ps2sdkapi_compat.h"
#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h> // fileXioIoctl, fileXioDevctl
#include <delaythread.h>
#include <sys/stat.h> // mkdir() -- create the config folder before a BDM save probe

// BDM device table: slot discovery, identity/geometry refresh and the wait-for-device helpers. Split out of bdmsupport.cpp.

void bdmInitSemaphore()
{
    // Create a semaphore so only one thread can load IOP modules at a time.
    ee_sema_t semaphore;
    semaphore.init_count = 1;
    semaphore.max_count = 1;
    semaphore.option = 0;
    bdmLoadModuleLock = CreateSema(&semaphore);
}

// This slot's device is mounted and fully identified, with a published list. Such a page is kept
// through a settings re-apply (bdmInitDevicesData) and restored as-is when it reappears
// (bdmUpdateDeviceData) -- nothing about the device changed, so there is nothing to hide or re-read.
// A hash of what the slot's rows are read from -- the root, the game prefix's listing and its ul.cfg, CD and DVD
// (or the browse subfolder of each the page shows), POPS, and EMBER/games with each game folder in it: every
// entry's name, size and mode, and ul.cfg's bytes. Two volumes that hash alike list the same games.
// It runs on the I/O worker, in the device probe and after a scan, so it reads at most BDM_FINGERPRINT_ENTRIES
// entries in BDM_FINGERPRINT_DIRS folders: a library larger than that answers BDM_FINGERPRINT_TOO_BIG, which
// never confirms a slot (the probe rescans it instead), rather than holding the worker for a slow card's
// whole library.
static constexpr int BDM_FINGERPRINT_ENTRIES = 256;
static constexpr int BDM_FINGERPRINT_DIRS = 24;

typedef struct
{
    unsigned int hash;
    int entries, dirs;
    bool over; // the budget ran out (or memory did): the hash does not cover everything
} bdm_fingerprint_t;

static void bdmHashBytes(unsigned int *hash, const void *data, int size)
{
    const unsigned char *b = (const unsigned char *)data;
    for (int i = 0; i < size; i++)
        *hash = (*hash ^ b[i]) * 16777619u;
}

// Folds one directory into the hash, and with subfolders set, each subfolder's listing too (Ember's game rows
// are the folders under EMBER/games that hold an image). -1 when it cannot be opened (a missing game folder is
// part of the shape). Stops as soon as the budget is spent.
static int bdmHashDir(const char *path, bdm_fingerprint_t *fp, int subfolders = 0)
{
    if (fp->over)
        return 0;
    if (++fp->dirs > BDM_FINGERPRINT_DIRS) {
        fp->over = true;
        return 0;
    }
    int dir = fileXioDopen(path);
    if (dir < 0) {
        fp->hash = (fp->hash ^ 0xA5u) * 16777619u;
        return -1;
    }
    char names[1024]; // subfolder names, NUL-separated, read after the listing closes
    int used = 0;
    iox_dirent_t entry;
    while (fileXioDread(dir, &entry) > 0) {
        if (++fp->entries > BDM_FINGERPRINT_ENTRIES) {
            fp->over = true;
            break;
        }
        const int length = (int)strlen(entry.name) + 1;
        bdmHashBytes(&fp->hash, entry.name, length);
        bdmHashBytes(&fp->hash, &entry.stat.size, sizeof(entry.stat.size));
        bdmHashBytes(&fp->hash, &entry.stat.mode, sizeof(entry.stat.mode));
        if (!subfolders || !FIO_S_ISDIR(entry.stat.mode) || !strcmp(entry.name, ".") || !strcmp(entry.name, ".."))
            continue;
        if (used + length > (int)sizeof(names)) {
            fp->over = true;
            break;
        }
        memcpy(names + used, entry.name, length);
        used += length;
    }
    fileXioDclose(dir);
    char sub[BDM_DEVICE_ROOT_MAX + 320];
    for (int at = 0; at < used && !fp->over; at += (int)strlen(names + at) + 1) {
        snprintf(sub, sizeof(sub), "%s/%s", path, names + at);
        bdmHashDir(sub, fp);
    }
    return 0;
}

// Folds a small file's bytes into the hash (ul.cfg: same size, other games, must differ). Missing: a marker.
static void bdmHashFile(const char *path, bdm_fingerprint_t *fp)
{
    if (fp->over)
        return;
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        fp->hash = (fp->hash ^ 0x5Au) * 16777619u;
        return;
    }
    char chunk[512];
    int got, total = 0;
    while ((got = read(fd, chunk, sizeof(chunk))) > 0) {
        bdmHashBytes(&fp->hash, chunk, got);
        total += got;
        if (total > 64 * 1024) { // larger than any ul.cfg the budget can stand behind
            fp->over = true;
            break;
        }
    }
    close(fd);
}

unsigned int bdmRootFingerprint(int mode, const char *gamePrefix)
{
    char path[BDM_DEVICE_ROOT_MAX + 320];
    bdm_fingerprint_t fp = {2166136261u, 0, 0, false};
    snprintf(path, sizeof(path), "mass%d:/", mode);
    if (bdmHashDir(path, &fp) < 0)
        return BDM_FINGERPRINT_UNREADABLE;
    if (gamePrefix != NULL && gamePrefix[0] != '\0') {
        const char *sub = folderGetSub(mode);
        const bool atRoot = sub == NULL || sub[0] == '\0';
        if (strcmp(gamePrefix, path) != 0)
            bdmHashDir(gamePrefix, &fp); // a prefix below the root: its own listing
        snprintf(path, sizeof(path), "%sul.cfg", gamePrefix);
        bdmHashFile(path, &fp);
        // The folders sbReadList lists for the page: CD and DVD, or the browse subfolder of each.
        static const char *const discs[2] = {"CD", "DVD"};
        for (int d = 0; d < 2; d++) {
            if (atRoot)
                snprintf(path, sizeof(path), "%s%s", gamePrefix, discs[d]);
            else
                snprintf(path, sizeof(path), "%s%s/%s", gamePrefix, discs[d], sub);
            bdmHashDir(path, &fp);
        }
    }
    snprintf(path, sizeof(path), "mass%d:/POPS", mode);
    bdmHashDir(path, &fp);
    // Ember's rows: the folders under EMBER/games and what each holds (the scan's own inputs).
    char root[16];
    snprintf(root, sizeof(root), "mass%d:/", mode);
    cueBuildGamesPath(root, path, sizeof(path));
    if (path[0] != '\0')
        bdmHashDir(path, &fp, 1);
    if (fp.over)
        return BDM_FINGERPRINT_TOO_BIG;
    return fp.hash | 0x80000000u; // never UNREADABLE or TOO_BIG
}

static int bdmSlotIdentified(const bdm_device_data_t *pDeviceData)
{
    return pDeviceData != NULL && pDeviceData->bdmDeviceRoot[0] != '\0' && pDeviceData->bdmDriver[0] != '\0' &&
           pDeviceData->bdmDeviceType != BDM_TYPE_UNKNOWN && pDeviceData->bdmULSizePrev != -2;
}

// The massN: root of a BDM slot whose device is mounted and identified, or NULL. For the Neutrino
// lookup's other-device tier (sbResolveNeutrinoPath): NHDDL finds neutrino.elf on any massX device.
const char *bdmModeMountedRoot(int mode)
{
    if (mode < BDM_MODE || mode > BDM_MODE_LAST)
        return NULL;
    const bdm_device_data_t *pDeviceData = (const bdm_device_data_t *)bdmDeviceList[mode - BDM_MODE].priv;
    // Mounted and identified is enough: a device with no game list (bdmULSizePrev -2) can still hold neutrino.elf.
    if (pDeviceData == NULL || pDeviceData->bdmDeviceRoot[0] == '\0' || pDeviceData->bdmDriver[0] == '\0' ||
        pDeviceData->bdmDeviceType == BDM_TYPE_UNKNOWN)
        return NULL;
    return pDeviceData->bdmDeviceRoot;
}

void bdmInitDevicesData()
{
    // If the device list hasn't been initialized do it now.
    if (bdmDeviceListInitialized == 0) {
        bdmDeviceListInitialized = 1;

        for (int i = 0; i < MAX_BDM_DEVICES; i++) {
            // Setup the device list item.
            item_list_t *pDeviceSupport = &bdmDeviceList[i];
            memcpy(pDeviceSupport, bdmTemplateList(), sizeof(item_list_t));
            pDeviceSupport->mode = i;

            // The per-slot data is allocated at the registration boundary below.
            // This lets a failed allocation be retried on the next settings/apply pass.
            pDeviceSupport->priv = NULL;
        }
    }

    // Refresh the visibility of the menu.
    for (int i = 0; i < MAX_BDM_DEVICES; i++) {
        item_list_t *slot = &bdmDeviceList[i];
        if (slot->priv == NULL) {
            bdm_device_data_t *data = (bdm_device_data_t *)malloc(sizeof(bdm_device_data_t));
            if (data == NULL) {
                // A registered-but-uninitialized page would dereference NULL in
                // bdmInit/bdmNeedsUpdate. Hide it and retry allocation next time.
                slot->enabled = 0;
                if (slot->owner != NULL)
                    ((opl_io_module_t *)slot->owner)->menuItem.visible = 0;
                LOG("BDMSUPPORT: no memory for slot %d, retry on next init\n", i);
                continue;
            }
            memset(data, 0, sizeof(bdm_device_data_t));
            slot->priv = data;
            slot->enabled = 0; // force initialization after allocation or teardown
        }

        // Register only a slot with valid private storage.
        host::app().initSupport(slot, i, 0);

        // If bdm support is set to auto then make the page invisible and reset the bdm tick counter, when a bdm device is mounted it will dynamically be made visible.
        // If bdm support is set to manual then only make the first page visible.
        //
        // A page whose device is still mounted and identified is NOT hidden here, only re-checked (tick
        // reset). This runs on every settings apply (applyConfig -> initAllSupport), and hiding the page
        // the user is on sent them, on return from the Start menu, to the first visible tab
        // (refreshMenuPosition) -- APPS, Favourites -- until the next device poll brought the page back
        // (#806, zackcage6, Beta-3383). The poll still hides it if the device is gone (the debounced
        // removal path) or its transport was switched off (bdmNeedsUpdate).
        if (bdmDeviceList[i].owner != NULL) {
            opl_io_module_t *pOwner = (opl_io_module_t *)bdmDeviceList[i].owner;
            bdm_device_data_t *pDeviceData = (bdm_device_data_t *)bdmDeviceList[i].priv;

            int effectiveMode = bdmEffectiveStartMode();
            if (effectiveMode == START_MODE_DISABLED) {
                pOwner->menuItem.visible = 0;
            } else if (effectiveMode == START_MODE_MANUAL) {
                // If BDM has already been started then make the page invisible and reset the bdm tick counter so visibility status is refreshed
                // according to device state.
                if (bdmDeviceModeStarted == 1) {
                    if (!bdmSlotIdentified(pDeviceData)) {
                        pOwner->menuItem.visible = 0;
                        pDeviceData->ps2RowsGeneration = pDeviceData->ps1RowsGeneration = 0;
                    }
                    // An identified slot keeps its rows' dates: a settings apply does not change the device,
                    // and the re-check below undates them if it finds another one.
                    pDeviceData->bdmDeviceTick = -1;
                } else
                    pOwner->menuItem.visible = (i == 0 ? 1 : 0);
            } else if (effectiveMode == START_MODE_AUTO) {
                if (!bdmSlotIdentified(pDeviceData)) {
                    pOwner->menuItem.visible = 0;
                    pDeviceData->ps2RowsGeneration = pDeviceData->ps1RowsGeneration = 0;
                }
                pDeviceData->bdmDeviceTick = -1;
            }

            LOG("bdmInitDevicesData: setting device %d %s\n", i, (pOwner->menuItem.visible != 0 ? "visible" : "invisible"));
        }
    }
}

void bdmEnumerateDevices(int boot)
{
    LOG("bdmEnumerateDevices\n");

    // Optional transports must remain asynchronous. A synchronous MX4SIO mount/identity wait here
    // makes Auto startup depend on an IOP RPC returning on the GUI thread, where a real device wedge
    // can freeze the splash indefinitely. bdmUpdateDeviceData keeps a mounted-but-unidentified slot
    // unpublished and retries it on the deferred IO worker instead.

    // Initialize the device list data if it hasn't been initialized yet.
    bdmInitDevicesData();

    // Because bdmLoadModules is called before the config file is loaded bdmLoadBlockDeviceModules will not have loaded any
    // optional bdm modules. Now that the config file has been loaded try loading any optional modules that weren't previously loaded.
    // A pass still waiting reads the loaded config when it runs, so it is not queued twice.
    // After boot, a settings apply queues it only while BDM runs (Auto, or a page started). With Manual and
    // nothing started it loaded the enabled drivers, with their settle waits, on the IO worker right in
    // front of the save that Start queues next, so Saving settings sat there for seconds. Starting BDM
    // later queues the same pass (bdmLoadModules).
    if (boot || bdmEffectiveStartMode() == START_MODE_AUTO || bdmDeviceModeStarted)
        ioPutRequestUnlessWaiting(IO_CUSTOM_SIMPLEACTION, reinterpret_cast<void *>(&bdmLoadBlockDeviceModules));

    LOG("bdmEnumerateDevices done\n");
}

void bdmResolveLBA_UDMA(bdm_device_data_t *pDeviceData)
{
    // If atad is loaded then xhdd is also loaded, query the hdd to see if it supports LBA48 or not.
    pDeviceData->bdmHddIsLBA48 = fileXioDevctl("xhdd0:", ATA_DEVCTL_IS_48BIT, NULL, 0, NULL, 0);
    if (pDeviceData->bdmHddIsLBA48 < 0) {
        // Failed to query the LBA limit of the device, fail safe to LBA28.
        LOG("Mass device %d is backed by ATA but failed to get LBA limit %d\n", pDeviceData->massDeviceIndex, pDeviceData->bdmHddIsLBA48);
        pDeviceData->bdmHddIsLBA48 = 0;
    }

    // Query the drive for the highest UDMA mode.
    pDeviceData->ataHighestUDMAMode = fileXioDevctl("xhdd0:", ATA_DEVCTL_GET_HIGHEST_UDMA_MODE, NULL, 0, NULL, 0);
    if (pDeviceData->ataHighestUDMAMode < 0) {
        // Failed to query highest UDMA mode supported.
        LOG("Mass device %d is backed by ATA but failed to get highest UDMA mode %d\n", pDeviceData->massDeviceIndex, pDeviceData->ataHighestUDMAMode);
        pDeviceData->ataHighestUDMAMode = 4;
    } else if (pDeviceData->ataHighestUDMAMode > 4) {
        // Limit max UDMA mode to 4 to avoid compatibility issues
        LOG("Mass device %d supports up to UDMA mode %d, limiting to UDMA 4\n", pDeviceData->massDeviceIndex, pDeviceData->ataHighestUDMAMode);
        pDeviceData->ataHighestUDMAMode = 4;
    }
}

// Write a sector of new data to a file on the device and read it back. A UDPBD or UDPFS IMG server may only read
// (udpbd-vexfat, udpbd-server on a read-only image, PS2-Servers on a folder or with --read-only), yet neither protocol
// has a read-only flag and these servers acknowledge the writes they drop, so a write that seems to succeed proves
// nothing. The data differs on every check: a dropped write must not read back what an earlier check, on a day the
// disk was writable, left in the same free cluster (belomaxorka / YAOPL 093b541b).
static int bdmCheckWritable(int unit)
{
    static u32 data[128], check[128];
    char path[40];
    u32 seed = (u32)GetTimerSystemTime();
    int fd, i, result;

    for (i = 0; i < 128; i++)
        data[i] = seed + i * 0x9E3779B9;

    snprintf(path, sizeof(path), "mass%d:/opl_write_test.tmp", unit);
    if ((fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666)) < 0)
        return 0;
    result = (write(fd, data, sizeof(data)) == (int)sizeof(data));
    close(fd);

    if (result && (fd = open(path, O_RDONLY)) >= 0) {
        result = (read(fd, check, sizeof(check)) == (int)sizeof(check)) && memcmp(data, check, sizeof(data)) == 0;
        close(fd);
    } else
        result = 0;

    remove(path);
    return result;
}

int bdmUpdateDeviceData(item_list_t *itemList)
{
    char path[BDM_DEVICE_ROOT_MAX + 2] = {0};
    int driverResult, deviceResult;

#ifdef __DEBUG
    bdmDiagFlushPendingIopState(itemList);
#endif

    // If bdm mode is disabled bail out as we don't want to update the visibility state of the device pages.
    if (bdmEffectiveStartMode() == START_MODE_DISABLED)
        return 0;

    // LOG("bdmUpdateDeviceData: %d\n", itemList->mode);

    // Get the per-device data and check if the menu item is currently visible.
    bdm_device_data_t *pDeviceData = static_cast<bdm_device_data_t *>(itemList->priv);
    int visible = itemList->owner != NULL ? ((opl_io_module_t *)itemList->owner)->menuItem.visible : 0;

    // Format the device path and try to open the device.
    snprintf(path, sizeof(path), "mass%d:/", itemList->mode);
    int dir = fileXioDopen(path);
    // LOG("opendir %s -> %d\n", path, dir);

#ifdef __DEBUG
    {
        const int diagSlot = itemList->mode - BDM_MODE;

        if (diagSlot >= 0 && diagSlot < MAX_BDM_DEVICES) {
            const unsigned int probe = ++BdmDiagSlotProbeCount[diagSlot];

            if (probe <= 4 || (dir >= 0 && pDeviceData->bdmDeviceRoot[0] == '\0')) {
                LOG("[BDM COLD DIAG] event=slot-probe probe=%u generation=%u eeReceived=%u "
                    "iopCallbacks=%u mountCallbacks=%u unmountCallbacks=%u blockDevices=%u "
                    "usbRoots=%u usbRootMask=0x%08x mode=%d slot=%d legacy=\"%s\" open=%d "
                    "visible=%d tick=%u ulPrev=%d root=\"%s\" driver=\"%s\" type=%d\n",
                    probe, BdmGeneration, BdmDiagEventReceivedCount, BdmDiagIopCallbackSequence,
                    BdmDiagIopMountCallbackCount, BdmDiagIopUnmountCallbackCount,
                    BdmDiagIopBlockDeviceCount, BdmDiagIopUsbRootCount, BdmDiagIopUsbRootMask,
                    itemList->mode, diagSlot, path, dir, visible, pDeviceData->bdmDeviceTick,
                    pDeviceData->bdmULSizePrev, pDeviceData->bdmDeviceRoot,
                    pDeviceData->bdmDriver, pDeviceData->bdmDeviceType);
            }

            if (probe == 1 && (diagSlot == 0 || diagSlot == 1 || diagSlot == MAX_BDM_DEVICES - 1))
                bdmDiagRequestIopSnapshot("slot-first-probe", itemList->mode, dir);
            else if (probe == 2 && diagSlot == 1 && dir < 0)
                bdmDiagRequestIopSnapshot("slot1-second-miss", itemList->mode, dir);
        }
    }
#endif

    // Device reachable this poll -> clear the debounce miss counter (see the hide branch below).
    if (dir >= 0) {
        pDeviceData->bdmMissCount = 0;
        // Latch "something has mounted here" the moment the root answers, BEFORE identity is known.
        // The publish path below deliberately defers a mount whose driver ioctl is not ready yet,
        // and without this latch that slot still looks empty to bdmSlotEverConnected() -- so the one
        // slot guaranteed to need another look promptly is the one sent to the slow rotation.
        pDeviceData->bdmSeenMounted = 1;
    }

    // If we opened the device and the menu isn't visible (OR is visible but hasn't been initialized ex: manual device start) initialize device info.
    // A device that went away and came RIGHT BACK, identity intact, is a stall -- not a new device.
    // Tell them apart before doing anything drastic.
    //
    // Hardware (a second tester, whose art pipeline is provably IDLE at the moment of the fault --
    // "ART Q0 A0 R0 D24, 3ms"): the menu hangs and, in his words, "it is like it unplugged and
    // plugged in". It is exactly that: the presence Dopen fails for a poll or two, the page hides,
    // and the recovery below treats the return as a FIRST sight of the device -- wiping the
    // identity, re-running the driver ioctls, recreating folders, rescanning THM/LNG and forcing a
    // full sbReadList of the entire library. THAT rebuild is the hang, and it also wipes every
    // row's cache ids, which is why art dies alongside it. His empty art queue is what proves the
    // fault lives here and not in the art path.
    //
    // So: if this slot already knows what it is and has published a list, a reappearance restores
    // the page and nothing else. Nothing about the device changed, so there is nothing to re-read.
    // A device went away since this slot was identified: make sure it still holds the same one. A swap faster
    // than the presence polls (two misses hide a page) otherwise reads as "nothing changed", and the page
    // would go on showing, launching and saving for the old device.
    bool swapped = false;
    // Any slot that has an identity (a page whose first scan failed included, unlike bdmSlotIdentified).
    if (dir >= 0 && pDeviceData->bdmDeviceRoot[0] != '\0' && pDeviceData->bdmDriver[0] != '\0' &&
        pDeviceData->bdmDeviceType != BDM_TYPE_UNKNOWN && pDeviceData->identifiedUnmountSeq != BdmUnmountSeq) {
        const unsigned int seq = BdmUnmountSeq; // before the read: a later removal is checked next time
        const unsigned int fingerprint = bdmRootFingerprint(itemList->mode, pDeviceData->bdmPrefix);
        if (fingerprint != BDM_FINGERPRINT_UNREADABLE && fingerprint != BDM_FINGERPRINT_TOO_BIG &&
            fingerprint == pDeviceData->rootFingerprint) {
            pDeviceData->identifiedUnmountSeq = seq;
            pDeviceData->identityPending = 0;
        } else {
            // Another volume, one too large to check within the budget, or none readable now: the rows shown are
            // unproven until the slot is identified again (1 below) or a later probe reads the same volume.
            pDeviceData->identityPending = 1;
            if (fingerprint != BDM_FINGERPRINT_UNREADABLE) {
                LOG("bdmUpdateDeviceData: device %d %s -- identifying it again\n", itemList->mode,
                    fingerprint == BDM_FINGERPRINT_TOO_BIG ? "is too large to check" : "holds another volume now");
                swapped = true;
            }
        }
    }

    if (dir >= 0 && visible == 0 && !swapped && bdmSlotIdentified(pDeviceData)) {
        if (itemList->owner != NULL) {
            ((opl_io_module_t *)itemList->owner)->menuItem.visible = 1;
            host::app().moduleUpdateMenu(itemList->mode, 0, 0);
            host::app().bootPageArrived(itemList->mode);
        }
        // All Games dropped this slot's rows when its page hid, and this pass rebuilds nothing, so
        // ask for the one list again (one FAV rebuild, from the rows this slot already holds). Not for a
        // transport switched Off: the next poll hides this page again, and its rows must not rejoin.
        if (gAllGames && bdmTransportEnabled(pDeviceData->bdmDeviceType) != 0)
            loadFavourites();
        pDeviceData->bdmMissCount = 0;
        // The one thing re-read: another server may now answer in this network slot, so its
        // read-only verdict is decided again. One small write, and only for UDPBD.
        if (pDeviceData->bdmDeviceType == BDM_TYPE_UDPBD) {
            if (!bdmCheckWritable(itemList->mode))
                itemList->flags |= MODE_FLAG_READ_ONLY;
            else
                itemList->flags &= ~MODE_FLAG_READ_ONLY;
        }
        LOG("bdmUpdateDeviceData: device %d reappeared intact -- restoring page, no rescan\n", itemList->mode);
        bdmLogIdentityDiagnosticLive("update-fast-reappearance", itemList, NULL);
        fileXioDclose(dir);
        return 0; // "nothing changed": no connect sound, no folder pass, no sbReadList
    }

    if (dir >= 0 && (swapped || visible == 0 || pDeviceData->bdmDeviceRoot[0] == '\0' || pDeviceData->bdmDriver[0] == '\0' || pDeviceData->bdmDeviceType == BDM_TYPE_UNKNOWN)) {
        char driverName[sizeof(pDeviceData->bdmDriver)] = {0};
        int massDeviceIndex = -1;
        const unsigned int identifySeq = BdmUnmountSeq; // before the identity reads

        // A BDM mount can answer Dopen before its backing transport can answer the identity
        // ioctl. Do not publish an empty-driver page: it cannot reach the native launch dispatch.
        // This runs on the deferred IO worker, so a slow or wedged IOP RPC cannot freeze boot;
        // the never-scanned state keeps this slot eligible for the normal later retry.
        // Must go through bdmReadDriverName(): asking for the name WITH a return buffer on a volume
        // whose block device has gone faults the IOP outright. See the note on that function.
        driverResult = bdmReadDriverName(dir, driverName, sizeof(driverName));
        deviceResult = -1;
        if (driverResult >= 0 && driverName[0] != '\0')
            deviceResult = fileXioIoctl2(dir, USBMASS_IOCTL_GET_DEVICE_NUMBER, NULL, 0, &massDeviceIndex, sizeof(massDeviceIndex));

        if (driverResult < 0 || driverName[0] == '\0') {
            LOG("Mass device: %d mounted but driver identity is not ready (%d); deferring page publication\n", itemList->mode, driverResult);
            LOG("[BDM DIAG] event=update-identity-not-ready generation=%u itemList=%p mode=%d legacy=\"%s\" open=%d driverResult=%d deviceResult=%d driver=\"%s\"\n",
                BdmGeneration, itemList, itemList->mode, path, dir, driverResult, deviceResult, driverName);
            fileXioDclose(dir);
            return 0;
        }

        snprintf(pDeviceData->bdmDeviceRoot, sizeof(pDeviceData->bdmDeviceRoot), "mass%d:", itemList->mode);
        bdmBuildGamePrefix(pDeviceData->bdmPrefix, sizeof(pDeviceData->bdmPrefix), pDeviceData->bdmDeviceRoot);
        LOG("[BDM DIAG] event=folder-reset reason=connect generation=%u itemList=%p mode=%d old=%u new=0\n",
            BdmGeneration, itemList, itemList->mode, pDeviceData->FoldersCreated);
        pDeviceData->FoldersCreated = 0;
        snprintf(pDeviceData->bdmDriver, sizeof(pDeviceData->bdmDriver), "%s", driverName);
        pDeviceData->massDeviceIndex = massDeviceIndex;
        pDeviceData->bdmDeviceType = BDM_TYPE_UNKNOWN;
        pDeviceData->bdmHddIsLBA48 = -1;
        pDeviceData->ataHighestUDMAMode = -1;

        itemList->flags = 0;

        pDeviceData->bdmDeviceType = bdmDetermineDeviceType(pDeviceData->bdmDriver);
        // Who this slot holds now, so a later removal elsewhere can be told from a swap here.
        pDeviceData->identifiedUnmountSeq = identifySeq;
        // Taken after the first scan (update()), on the worker and once the folders exist; none until then.
        pDeviceData->rootFingerprint = BDM_FINGERPRINT_UNREADABLE;

        if (deviceResult < 0) {
            LOG("Mass device: %d driver %s failed to report device number: %d, using %s\n", itemList->mode, pDeviceData->bdmDriver, deviceResult, pDeviceData->bdmDeviceRoot);
        }

        if (pDeviceData->bdmDeviceType == BDM_TYPE_ATA) {
            itemList->flags = MODE_FLAG_COMPAT_DMA;
        }

        if (pDeviceData->bdmDeviceType == BDM_TYPE_ATA)
            LOG("Mass device: %d (%d) ATA device %s (compat root %s)\n", itemList->mode, pDeviceData->massDeviceIndex, pDeviceData->bdmPrefix, pDeviceData->bdmDeviceRoot);
        else if (pDeviceData->bdmDriver[0] != '\0')
            LOG("Mass device: %d (%d) %s -> %s (compat root %s)\n", itemList->mode, pDeviceData->massDeviceIndex, pDeviceData->bdmPrefix, pDeviceData->bdmDriver, pDeviceData->bdmDeviceRoot);
        else
            LOG("Mass device: %d using generic BDM path %s\n", itemList->mode, pDeviceData->bdmPrefix);

        bdmLogIdentityDiagnosticLive("update-connect-identity", itemList, NULL);

        // Publish-time enable gate (#120 audit F-13): the visible-page filter in bdmNeedsUpdate only
        // hides a page that is ALREADY showing, i.e. one refresh pass too late. Without this gate a
        // mounted slot on a DISABLED transport (e.g. an ATA-backed mass slot left over from the
        // boot-resolver escalation or a BDMA-equip force-load, with BDM HDD OFF) flashes its tab,
        // plays the connect sound and folder-writes the device on every BdmGeneration bump. Identity
        // stays populated above: the BDMA equip and the device pickers read it through
        // bdmGetDeviceSlotsByType/bdmReadDeviceIdentity independent of page visibility.
        if (bdmTransportEnabled(pDeviceData->bdmDeviceType) == 0) {
            LOG("bdmUpdateDeviceData: device %d is %s-backed but that transport is disabled; not publishing\n",
                itemList->mode, pDeviceData->bdmDriver);
            fileXioDclose(dir);
            return 0;
        }

        // An EXPLICIT BDM = Off is only overridden by the UDPBD and opted-in CF floors
        // (bdmEffectiveStartMode) so those sources can publish THEIR tabs -- every other transport's
        // page stays hidden exactly as the user asked (their sticks would otherwise resurface with
        // the dialog still showing "Off").
        if (gBDMStartMode == START_MODE_DISABLED && pDeviceData->bdmDeviceType != BDM_TYPE_UDPBD &&
            !(pDeviceData->bdmDeviceType == BDM_TYPE_PCCF && gEnablePCCF)) {
            LOG("bdmUpdateDeviceData: device %d withheld -- BDM is explicitly Off\n",
                itemList->mode);
            fileXioDclose(dir);
            return 0;
        }

        // Attach order can hand this device a different massN slot than last boot; take the L3
        // position remembered for its type before the first scan reads it.
        host::library().bdmAttach(itemList->mode, pDeviceData->bdmDeviceType);

        // A network server may keep nothing that is written: find out once, before the first scan writes. Decided
        // afresh on every first sight, so a slot keeps no verdict from a device that held it before.
        if (pDeviceData->bdmDeviceType == BDM_TYPE_UDPBD && !bdmCheckWritable(itemList->mode)) {
            LOG("Mass device: %d is read-only\n", itemList->mode);
            itemList->flags |= MODE_FLAG_READ_ONLY;
        } else
            itemList->flags &= ~MODE_FLAG_READ_ONLY;

        // Make the menu item visible.
        pDeviceData->identityPending = 0; // identified: update() reads and dates this volume's rows

        if (itemList->owner != NULL) {
            LOG("bdmUpdateDeviceData: setting device %d visible\n", itemList->mode);
            host::app().moduleUpdateMenu(itemList->mode, 0, 0);
            ((opl_io_module_t *)itemList->owner)->menuItem.visible = 1;
            host::app().bootPageArrived(itemList->mode);
        }

        // Close the device handle.
        fileXioDclose(dir);
        return 1;
    } else if (dir < 0 && visible == 1) {
        // Device open failed while the page is showing. ONE missed poll is not evidence of removal
        // on ANY transport, so every transport debounces now.
        //
        // Local devices used to hide on the FIRST miss, reasoning that a local Dopen only fails if
        // the device is gone. Hardware disagrees: the reporter saw "the USB acted like it was
        // replugged" twice in a session having touched nothing, and this branch is literally that --
        // one failed Dopen hides the tab and plays the disconnect sound, then the next successful
        // poll takes the visible == 0 path above, plays the connect sound, recreates folders,
        // rescans THM/LNG and runs a FULL sbReadList. That rebuild is what the debug HUD caught as
        // "Q19 A0": every row is reborn with cache_id -1, so the whole viewport's art is discarded
        // and re-read behind a multi-second scan.
        //
        // A real unplug still hides one poll later (about a second) -- a far better trade than
        // turning a single transient miss into a full device rescan.
        int hideThreshold = (pDeviceData->bdmDeviceType == BDM_TYPE_UDPBD) ? BDM_NET_HIDE_MISSES : 2;
        if (++pDeviceData->bdmMissCount < hideThreshold) {
            LOG("bdmUpdateDeviceData: device %d miss %d/%d (debounce, keeping page)\n", itemList->mode, pDeviceData->bdmMissCount, hideThreshold);
            return 0; // within the grace window -- keep the page, re-poll next cycle
        }

        // Device has been removed, make the menu item invisible. We can't really cleanup resources (like the game list) just yet
        // as we don't know if the data is being used asynchronously.
        if (itemList->owner != NULL) {
            LOG("bdmUpdateDeviceData: setting device %d invisible\n", itemList->mode);
            ((opl_io_module_t *)itemList->owner)->menuItem.visible = 0;
            host::app().moduleUpdateMenu(itemList->mode, 0, 0);
        }

        bdmLogIdentityDiagnosticLive("update-confirmed-disconnect", itemList, NULL);
        LOG("[BDM DIAG] event=folder-reset reason=confirmed-disconnect generation=%u itemList=%p mode=%d old=%u new=0\n",
            BdmGeneration, itemList, itemList->mode, pDeviceData->FoldersCreated);
        pDeviceData->FoldersCreated = 0;
        pDeviceData->bdmMissCount = 0;
        LOG("Mass device: %d (%d) disconnected\n", itemList->mode, pDeviceData->massDeviceIndex);
        return -1;
    }

    // No change to the device state detected.
    if (dir >= 0)
        fileXioDclose(dir);
    return 0;
}

int bdmWaitForDevice(int deviceId, u32 timeoutMs)
{
    const int RETRY_DELAY = 100;
    char path[16];

    u32 start = GetTimerSystemTime();
    snprintf(path, sizeof(path), "mass%d:/", deviceId);

    while (1) {
        int dir = fileXioDopen(path);

        if (dir >= 0) {
            fileXioDclose(dir);
            return 1; // ready
        }

        u32 now = GetTimerSystemTime();
        u32 elapsed_ms = (now - start) / (kBUSCLK / 1000);

        if (elapsed_ms > timeoutMs) {
            return 0; // timeout
        }

        DelayThread(RETRY_DELAY * 1000);
    }
}

int bdmDeviceIsPresent(int deviceId)
{
    char path[16];
    snprintf(path, sizeof(path), "mass%d:/", deviceId);
    int dir = fileXioDopen(path);

    if (dir >= 0) {
        fileXioDclose(dir);
        return 1; // ready
    }

    return 0;
}

// Load the block-device transport driver for one BDM type, IGNORING the gEnable* config gates (the
// callers exist precisely because the wanted device may not be enabled for games -- or, for the boot-dir
// resolver, because the config that holds the gates cannot be read until the transport is up). Caller
// must hold bdmLoadModuleLock. Idempotent. Returns 1 when the transport is (already) loaded, 0 on
// failure or an unsupported type. MMCE is a separate subsystem with its own namespace + loader.
int bdmEnsureTransportLoaded(int bdmType)
{
    switch (bdmType) {
        case BDM_TYPE_USB:
            if (!iUSBModLoaded && bdmLoadOptionalModule("USBMASS_BD", &usbmass_bd_irx, size_usbmass_bd_irx) >= 0)
                iUSBModLoaded = 1;
            return iUSBModLoaded;
        case BDM_TYPE_SDC:
            // Not on a host: boot; see the MX4SIO gate in bdmLoadBlockDeviceModules.
            if (!mx4sioModLoaded && !oplBootDirIsHostFs() && bdmLoadOptionalModule("MX4SIO_BD", &mx4sio_bd_irx, size_mx4sio_bd_irx) >= 0)
                mx4sioModLoaded = 1;
            return mx4sioModLoaded;
        case BDM_TYPE_ILINK:
            // The PS2SDK pair, as in bdmLoadBlockDeviceModules.
            if (!iLinkModLoaded) {
                if (!iLinkManModLoaded && bdmLoadOptionalModule("ILINKMAN", &iLinkman_sdk_irx, size_iLinkman_sdk_irx) >= 0)
                    iLinkManModLoaded = 1;
                if (iLinkManModLoaded && !ieee1394ModLoaded && bdmLoadOptionalModule("IEEE1394_BD", &IEEE1394_bd_sdk_irx, size_IEEE1394_bd_sdk_irx) >= 0)
                    ieee1394ModLoaded = 1;
                iLinkModLoaded = iLinkManModLoaded && ieee1394ModLoaded;
            }
            return iLinkModLoaded;
        case BDM_TYPE_ATA:
            if (!hddModLoaded && hddLoadModulesReady())
                hddModLoaded = 1;
            return hddModLoaded;
        default:
            return 0;
    }
}

// Ensure the BDM transport for a BDMA source type is loaded AND a device of that type is mounted, so
// the equip can read modules from a source device even when that device family is NOT enabled for games
// (e.g. BDMA files kept on a USB stick you never browse). Force-loads the driver -- the games tab stays
// hidden because bdmNeedsUpdate gates page visibility on gEnable* independently -- then waits up to
// timeoutMs for the just-loaded device to mount. Idempotent + instant when the transport is already up.
// Returns 1 if a device of the type is present afterwards, 0 otherwise.
int bdmEnsureSourceModules(int bdmType, u32 timeoutMs)
{
    int wasLoaded;
    char root[BDM_DEVICE_ROOT_MAX + 2];
    // u64, NOT u32: GetTimerSystemTime() returns a u64 bus-clock count that passes 2^32 after ~29 s of
    // uptime. Truncating the start into a u32 while subtracting it from the full u64 makes the elapsed
    // math explode on the first check for any call after that -- the wait budget silently collapses.
    u64 start;

    {
        raii::SemaLock lock(bdmLoadModuleLock);
        switch (bdmType) {
            case BDM_TYPE_USB:
                wasLoaded = iUSBModLoaded;
                break;
            case BDM_TYPE_SDC:
                wasLoaded = mx4sioModLoaded;
                break;
            case BDM_TYPE_ILINK:
                wasLoaded = iLinkModLoaded;
                break;
            case BDM_TYPE_ATA:
                wasLoaded = hddModLoaded;
                break;
            default:
                return 0;
        }
        bdmEnsureTransportLoaded(bdmType);
    }

    // Already loaded -> any connected device is already mounted, so the first probe returns with no stall
    // (and if nothing is connected we bail immediately). Just loaded -> poll until the IOP detects and
    // mounts the device, or timeoutMs elapses.
    start = GetTimerSystemTime();
    while (!bdmGetDeviceRootByType(bdmType, root, sizeof(root))) {
        if (wasLoaded)
            return 0;
        if ((GetTimerSystemTime() - start) / (kBUSCLK / 1000) > timeoutMs)
            return 0;
        DelayThread(100 * 1000);
    }
    return 1;
}
