#!/usr/bin/env python3
"""A stick swapped in a BDM slot faster than the presence polls is identified again.

Two misses hide a page, so a swap whose unmount and mount both land before the next probe never shows a
miss: the slot still opens, and bdmUpdateDeviceData used to answer "nothing changed". The page then went
on showing, launching and saving (hidden.txt, CFG) for the old stick.

A changed BDM Prefix Path takes the same way: the same stick, but its games are in another folder now (#870).

BDM's callback does not say which device went away, so the EE counts removals (BdmUnmountSeq, bumped by
BdmSupport::handleEvent on an unmount event) and, after one, a slot that already has an identity asks the FAT
driver which volume it holds (bdmVolumeId: BDM_DEVCTL_VOLID, the boot sector's serial number). Same volume:
nothing changed. Another volume: the slot is identified again (result 1), which rescans it. No folder is read
for this: a slow card's library is never walked in the probe.

A device whose transport is switched off is identified but not published. The list the slot still holds is the
old volume's, so it must not come back with the page: not on the next probe, and not when the transport is
switched on. The same goes for BDM set to Off while UDPBD keeps it running.

A write to hidden.txt compares two of these values (gamemanage.cpp): the volume the slot was identified as
(bdmModeVolumeId, none while that is unproven) and the volume the file it opened is on, asked through the file's own
handle (bdmFileVolumeId: BDM_IOCTL_VOLID). Both are folded alike, so the same stick compares equal; a driver that does
not know the ioctl answers 0 and one whose volume is gone an error, and neither is a volume.

This compiles the real bdmVolumeId, bdmFileVolumeId, bdmModeVolumeId and bdmUpdateDeviceData from
src/sources/bdmdevices.cpp and bdmPageWithheld from src/sources/bdmsupport.cpp against a scripted mass0:, and checks
the event handler bumps the counter only on an unmount.
"""
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DEVICES = (ROOT / 'src/sources/bdmdevices.cpp').read_text(encoding='utf-8').replace('\r\n', '\n')
SUPPORT = (ROOT / 'src/sources/bdmsupport.cpp').read_text(encoding='utf-8').replace('\r\n', '\n')
CODES = (ROOT / 'modules/vmc/genvmc/vmc_alloc.h').read_text(encoding='utf-8')
failures = []
codes = ''
for name in ('BDM_DEVCTL_VOLID', 'BDM_IOCTL_VOLID'):
    found = re.search(r'#define ' + name + r'\s+(0x[0-9A-Fa-f]+)', CODES)
    if found is None:
        failures.append('vmc_alloc.h: missing ' + name)
    else:
        codes += '#define %s %s\n' % (name, found.group(1))


def function_text(source, signature):
    start = source.find(signature)
    if start < 0:
        failures.append('missing: ' + signature)
        return ''
    end = source.index('\n}\n', start) + 3
    return source[start:end]


update = function_text(DEVICES, 'int bdmUpdateDeviceData(item_list_t *itemList)')
update = re.sub(r'#ifdef __DEBUG.*?#endif', '', update, flags=re.S)
withheld = function_text(SUPPORT, 'int bdmPageWithheld(int bdmDeviceType)')
library = function_text(SUPPORT, 'void bdmBuildGamePrefix(') + function_text(SUPPORT, 'void bdmFindLibrary(')
fold = function_text(DEVICES, 'static unsigned int bdmFoldVolumeId(const unsigned int o[4])')
fingerprint = (fold + function_text(DEVICES, 'unsigned int bdmVolumeId(int mode)') +
               function_text(DEVICES, 'unsigned int bdmFileVolumeId(int fd)') +
               function_text(DEVICES, 'unsigned int bdmModeVolumeId(int mode)'))
if 'fileXioDopen' in fingerprint or 'fileXioDread' in fingerprint:
    failures.append('bdmVolumeId must not walk folders')

handler = function_text(SUPPORT, 'void BdmSupport::handleEvent(void *packet, void *opt)')
if 'event->kind == BDMEVENT_PACKET_EVENT && event->cause == 0' not in handler or 'BdmUnmountSeq++' not in handler:
    failures.append('BdmSupport::handleEvent: an unmount event must bump BdmUnmountSeq')
if handler.find('BdmUnmountSeq++') > handler.find('BdmGeneration++'):
    failures.append('BdmSupport::handleEvent: BdmUnmountSeq must move before BdmGeneration (the probe reads both)')

PROGRAM = r'''
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>
#include <map>
#define LOG(...) ((void)0)
#define BDM_DEVICE_ROOT_MAX 16
#define BDM_VOLUME_ID_UNKNOWN 0u
@CODES@
#define BDM_MODE 0 // as include/iosupport.h: massN: is mode BDM_MODE + N
#define BDM_MODE_LAST 7
#define BDM_NET_HIDE_MISSES 8
#define MODE_FLAG_COMPAT_DMA 1
#define MODE_FLAG_READ_ONLY 2
#define USBMASS_IOCTL_GET_DEVICE_NUMBER 6
enum { BDM_TYPE_UNKNOWN = -1, BDM_TYPE_USB = 0, BDM_TYPE_SDC, BDM_TYPE_ATA, BDM_TYPE_UDPBD, BDM_TYPE_PCCF };
enum { START_MODE_DISABLED = 0, START_MODE_AUTO = 2 };
struct iox_stat_t { unsigned int mode, size; };
struct iox_dirent_t { iox_stat_t stat; char name[256]; };
struct menu_item_t { int visible; };
struct opl_io_module_t { menu_item_t menuItem; };
struct item_list_t { int mode; int flags; void *owner; void *priv; };
struct bdm_device_data_t {
    int bdmMissCount, bdmSeenMounted, bdmDeviceType, bdmULSizePrev, massDeviceIndex, bdmHddIsLBA48, ataHighestUDMAMode;
    unsigned int FoldersCreated;
    char bdmDeviceRoot[BDM_DEVICE_ROOT_MAX], bdmDriver[32], bdmPrefix[64], bdmPrefixSetting[32];
    unsigned int identifiedUnmountSeq, volumeId;
    int identityPending;
};
static unsigned int BdmGeneration;
static volatile unsigned int BdmUnmountSeq;
static int gAllGames, gBDMStartMode = START_MODE_AUTO, gEnablePCCF;
static char gBDMPrefix[32];

// The scripted unit mass0:: whether it opens, and which volume (serial, type, clusters, first sector) it holds.
static bool mounted = true;
static bool volIdFails;
static const char *driver = "usb"; // whose unit it is
static bool usbEnabled = true;     // the USB row of Game Sources
static unsigned int volume[4] = {0x1234ABCDu, 3, 500000, 2048};
static int opens, reads, devctls;
static int fileXioDopen(const char *) { ++opens; return mounted ? 3 : -5; }
static int fileXioDclose(int) { return 0; }
static int fileXioDread(int, iox_dirent_t *) { ++reads; return 0; }
static int fileXioDevctl(const char *name, int cmd, void *, unsigned int, void *out, unsigned int outSize) {
    ++devctls;
    assert(std::string(name) == "mass0:" && cmd == BDM_DEVCTL_VOLID && outSize == sizeof(volume));
    if (!mounted || volIdFails)
        return -5;
    memcpy(out, volume, sizeof(volume));
    return 0;
}
// An open file's handle: the IOP's descriptor for EE descriptor fd, which answers the volume mass0: holds.
static int handleAnswer = BDM_IOCTL_VOLID, ioctls;
static int ps2sdk_get_iop_fd(int fd) { return fd + 40; }
static int fileXioIoctl2(int fd, int cmd, void *, unsigned int, void *out, unsigned int outSize) {
    if (cmd == BDM_IOCTL_VOLID) {
        ++ioctls;
        assert(fd == 43 && outSize == sizeof(volume));
        if (handleAnswer == BDM_IOCTL_VOLID)
            memcpy(out, volume, sizeof(volume));
        return handleAnswer;
    }
    *(int *)out = 0;
    return 0;
}
static item_list_t bdmDeviceList[BDM_MODE_LAST - BDM_MODE + 1];
static int bdmReadDriverName(int, char *name, int size) { return snprintf(name, size, "%s", driver); }
static int bdmHasGames(const char *) { return 1; }
static int bdmDetermineDeviceType(const char *name) { return strcmp(name, "sdc") == 0 ? BDM_TYPE_SDC : BDM_TYPE_USB; }
static int bdmEffectiveStartMode() { return START_MODE_AUTO; }
static int bdmTransportEnabled(int type) { return type != BDM_TYPE_USB || usbEnabled; }
static int bdmCheckWritable(int) { return 1; }
static void loadFavourites() {}
static int subfolder; // Folder Browsing: the page is in a folder
static void folderReset(int) { subfolder = 0; }
static void bdmLogIdentityDiagnosticLive(const char *, item_list_t *, void *) {}
static int bdmSlotIdentified(const bdm_device_data_t *d) {
    return d->bdmDeviceRoot[0] && d->bdmDriver[0] && d->bdmDeviceType != BDM_TYPE_UNKNOWN && d->bdmULSizePrev != -2;
}
namespace host {
struct App { void moduleUpdateMenu(int, int, int) {} void bootPageArrived(int) {} };
struct Library { void bdmAttach(int, int) {} };
static App a; static Library l;
App &app() { return a; }
Library &library() { return l; }
}
@WITHHELD@
@LIBRARY@
@FINGERPRINT@
@UPDATE@
static void stick(unsigned int serial, unsigned int clusters) { volume[0] = serial; volume[2] = clusters; }

int main() {
    bdm_device_data_t data{};
    data.bdmDeviceType = BDM_TYPE_UNKNOWN;
    data.bdmULSizePrev = -2;
    opl_io_module_t owner{};
    item_list_t list{0, 0, &owner, &data};

    stick(0xAAAA0001u, 500000);
    assert(bdmUpdateDeviceData(&list) == 1 && owner.menuItem.visible == 1); // stick A connects
    assert(!data.identityPending && data.volumeId != BDM_VOLUME_ID_UNKNOWN);
    data.bdmULSizePrev = 0;                                                 // its list was read
    devctls = 0;
    assert(bdmUpdateDeviceData(&list) == 0 && devctls == 0);                // nothing changed: nothing asked

    // Another device somewhere is removed: A is asked once, without reading a folder entry, and is still A.
    ++BdmUnmountSeq;
    devctls = reads = 0;
    assert(bdmUpdateDeviceData(&list) == 0 && devctls == 1 && reads == 0);
    assert(!data.identityPending && data.identifiedUnmountSeq == BdmUnmountSeq);
    devctls = 0;
    assert(bdmUpdateDeviceData(&list) == 0 && devctls == 0); // once per removal, not every probe

    // A is pulled and B pushed in before the next probe: no miss, but another volume.
    ++BdmUnmountSeq;
    stick(0xBBBB0002u, 500000);
    subfolder = 1;
    assert(bdmUpdateDeviceData(&list) == 1 && !data.identityPending); // identified again: the caller rescans B
    assert(!subfolder);                                               // from its top folder
    assert(data.identifiedUnmountSeq == BdmUnmountSeq && data.FoldersCreated == 0);
    assert(bdmUpdateDeviceData(&list) == 0);
    // The same serial on a volume of another size is another volume too.
    ++BdmUnmountSeq;
    stick(0xBBBB0002u, 900000);
    assert(bdmUpdateDeviceData(&list) == 1);
    ++BdmUnmountSeq;
    stick(0xAAAA0001u, 500000);
    assert(bdmUpdateDeviceData(&list) == 1); // and back to A

    // The unit opens but cannot say which volume it holds: unproven, not confirmed, asked on every probe until
    // it can; then the same volume is confirmed without a rescan.
    ++BdmUnmountSeq;
    const unsigned int pendingSeq = data.identifiedUnmountSeq;
    volIdFails = true;
    assert(bdmUpdateDeviceData(&list) == 0 && data.identityPending && data.identifiedUnmountSeq == pendingSeq);
    devctls = 0;
    assert(bdmUpdateDeviceData(&list) == 0 && data.identityPending && devctls == 1);
    volIdFails = false;
    assert(bdmUpdateDeviceData(&list) == 0 && !data.identityPending && data.identifiedUnmountSeq == BdmUnmountSeq);

    // A removal while the unit cannot be opened proves nothing either way: asked again next probe.
    ++BdmUnmountSeq;
    const unsigned int before = data.identifiedUnmountSeq;
    mounted = false;
    data.bdmMissCount = 0;
    (void)bdmUpdateDeviceData(&list); // a miss (debounced)
    mounted = true;
    assert(data.identifiedUnmountSeq == before);
    assert(bdmUpdateDeviceData(&list) == 0 && data.identifiedUnmountSeq == BdmUnmountSeq);

    // A page whose first scan failed still has its identity checked.
    data.bdmULSizePrev = -2;
    ++BdmUnmountSeq;
    stick(0xCCCC0003u, 1000);
    assert(bdmUpdateDeviceData(&list) == 1);

    // An SD card's page has gone and a USB stick takes its slot while USB is switched off: identified, not
    // published. The card's list stays away from it.
    driver = "sdc";
    ++BdmUnmountSeq;
    stick(0xDDDD0004u, 2000);
    assert(bdmUpdateDeviceData(&list) == 1 && owner.menuItem.visible == 1);
    data.bdmULSizePrev = 0; // the card's list was read
    ++BdmUnmountSeq;
    mounted = false;
    for (int probes = 0; owner.menuItem.visible == 1; probes++) {
        assert(probes < 4);
        (void)bdmUpdateDeviceData(&list);
    }
    mounted = true;
    driver = "usb";
    usbEnabled = false;
    stick(0xEEEE0005u, 3000);
    assert(bdmUpdateDeviceData(&list) == 0 && owner.menuItem.visible == 0);
    const int later = bdmUpdateDeviceData(&list);
    assert(later == 0 && owner.menuItem.visible == 0); // nor on any later probe
    assert(data.identityPending);                      // and the card's rows are not confirmed for the stick
    usbEnabled = true;
    assert(bdmUpdateDeviceData(&list) == 1 && owner.menuItem.visible == 1); // published now: the caller reads its list
    assert(!data.identityPending); // ...and may save to it again

    // The same with BDM set to Off and UDPBD on: the poll has hidden the page (bdmPageWithheld) when the stick in
    // its slot is swapped. Whose stick it is gets settled when BDM is switched on again.
    data.bdmULSizePrev = 0;
    gBDMStartMode = START_MODE_DISABLED;
    owner.menuItem.visible = 0;
    ++BdmUnmountSeq;
    stick(0xFFFF0006u, 4000);
    for (int probes = 0; probes < 3; probes++)
        assert(bdmUpdateDeviceData(&list) == 0 && owner.menuItem.visible == 0);
    gBDMStartMode = START_MODE_AUTO;
    assert(bdmUpdateDeviceData(&list) == 1 && owner.menuItem.visible == 1 && !data.identityPending);

    // Rows were read while the slot's identity was unproven: the caller forgot the volume it was identified as
    // (BdmSource::update), so even that one is identified again instead of confirming them.
    data.bdmULSizePrev = 0;
    ++BdmUnmountSeq;
    volIdFails = true;
    assert(bdmUpdateDeviceData(&list) == 0 && data.identityPending);
    data.volumeId = BDM_VOLUME_ID_UNKNOWN;
    volIdFails = false;
    assert(bdmUpdateDeviceData(&list) == 1 && !data.identityPending);

    // The BDM Prefix Path was changed or cleared: the slot starts over, once, also when its driver cannot answer
    // right away. Until then the old rows are shown, and deleting one of them needs the subfolder they came from.
    for (const char *prefix : {"OPL", ""}) {
        snprintf(gBDMPrefix, sizeof(gBDMPrefix), "%s", prefix);
        data.bdmULSizePrev = 0;
        data.FoldersCreated = 1;
        subfolder = 1;
        driver = "";
        assert(bdmUpdateDeviceData(&list) == 0 && data.identityPending && subfolder);
        driver = "usb";
        assert(bdmUpdateDeviceData(&list) == 1 && !data.identityPending && data.FoldersCreated == 0 && !subfolder);
        data.bdmULSizePrev = 0;
        subfolder = 1; // the same library: stays where the user went
        assert(bdmUpdateDeviceData(&list) == 0 && owner.menuItem.visible == 1 && subfolder);
    }
    // Changed and changed back before the driver answered: the rows on screen are the right ones, and are confirmed.
    snprintf(gBDMPrefix, sizeof(gBDMPrefix), "OPL");
    driver = "";
    assert(bdmUpdateDeviceData(&list) == 0 && data.identityPending);
    gBDMPrefix[0] = '\0';
    driver = "usb";
    assert(bdmUpdateDeviceData(&list) == 0 && !data.identityPending);
    // Changed while the page waited for its first list, which takes the setting of that moment, then changed back: the
    // folder in use is the other one, so the slot starts over.
    snprintf(gBDMPrefix, sizeof(gBDMPrefix), "OPL");
    bdmFindLibrary(&data);
    gBDMPrefix[0] = '\0';
    assert(bdmUpdateDeviceData(&list) == 1 && !strcmp(data.bdmPrefix, "mass0:"));

    // What a hidden.txt write compares: the volume the slot was identified as, none while that is unproven, none for
    // a slot with no device and none for a mode that is not BDM's...
    bdmDeviceList[0].priv = &data;
    assert(data.volumeId != BDM_VOLUME_ID_UNKNOWN && bdmModeVolumeId(0) == data.volumeId);
    data.identityPending = 1;
    assert(bdmModeVolumeId(0) == BDM_VOLUME_ID_UNKNOWN);
    data.identityPending = 0;
    assert(bdmModeVolumeId(1) == BDM_VOLUME_ID_UNKNOWN);
    assert(bdmModeVolumeId(BDM_MODE - 1) == BDM_VOLUME_ID_UNKNOWN && bdmModeVolumeId(BDM_MODE_LAST + 1) == BDM_VOLUME_ID_UNKNOWN);
    // ...and the volume an open file is on, asked through its own handle and folded alike: the same stick is equal.
    const unsigned int slot = data.volumeId;
    ioctls = 0;
    assert(bdmFileVolumeId(3) == slot && ioctls == 1);
    stick(0x12340007u, 4000); // another stick in the slot
    assert(bdmFileVolumeId(3) != slot && bdmFileVolumeId(3) == bdmVolumeId(0));
    handleAnswer = 0; // a driver that does not know the ioctl
    assert(bdmFileVolumeId(3) == BDM_VOLUME_ID_UNKNOWN);
    handleAnswer = -6; // -ENXIO: the file's volume is no longer mounted
    assert(bdmFileVolumeId(3) == BDM_VOLUME_ID_UNKNOWN);
    std::puts("ok");
}
'''

if not failures:
    program = (PROGRAM
               .replace('@CODES@', codes).replace('@WITHHELD@', withheld).replace('@LIBRARY@', library).replace('@FINGERPRINT@', fingerprint).replace('@UPDATE@', update))
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / 'swap.cpp'
        exe = Path(tmp) / 'swap'
        src.write_text(program, encoding='utf-8')
        build = subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Werror', '-Wno-unused-function', '-Wno-unused-variable',
                                '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                                '-o', str(exe), str(src)], capture_output=True, text=True, check=False)
        if build.returncode != 0:
            failures.append('bdmUpdateDeviceData did not compile for the swap test:\n' + build.stderr)
        else:
            run = subprocess.run([str(exe)], capture_output=True, text=True, check=False, timeout=20)
            if run.returncode != 0:
                failures.append('bdmUpdateDeviceData swap identity failed:\n' + run.stderr)

if failures:
    print('\n'.join(failures))
    sys.exit(1)
print('bdm swap identity: a swapped stick and a changed prefix are identified again; the same stick and unreadable roots are not')
