#!/usr/bin/env python3
"""A stick swapped in a BDM slot faster than the presence polls is identified again.

Two misses hide a page, so a swap whose unmount and mount both land before the next probe never shows a
miss: the slot still opens, and bdmUpdateDeviceData used to answer "nothing changed". The page then went
on showing, launching and saving (hidden.txt, CFG) for the old stick.

BDM's callback does not say which device went away, and no ioctl reports a volume serial, so the EE
counts removals (BdmUnmountSeq, bumped by BdmSupport::handleEvent on an unmount event) and, after one, a
slot that already has an identity compares a fingerprint of its root listing with the one taken when it
was identified. Same listing: nothing changed. Another listing: the slot is identified again (result 1),
which rescans it.

This compiles the real bdmRootFingerprint and bdmUpdateDeviceData from src/sources/bdmdevices.cpp
against a scripted mass0: root, and checks the event handler bumps the counter only on an unmount.
"""
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DEVICES = (ROOT / 'src/sources/bdmdevices.cpp').read_text(encoding='utf-8').replace('\r\n', '\n')
SUPPORT = (ROOT / 'src/sources/bdmsupport.cpp').read_text(encoding='utf-8').replace('\r\n', '\n')
failures = []


def function_text(source, signature):
    start = source.find(signature)
    if start < 0:
        failures.append('missing: ' + signature)
        return ''
    end = source.index('\n}\n', start) + 3
    return source[start:end]


update = function_text(DEVICES, 'int bdmUpdateDeviceData(item_list_t *itemList)')
update = re.sub(r'#ifdef __DEBUG.*?#endif', '', update, flags=re.S)
fingerprint = ''.join(function_text(DEVICES, sig) for sig in (
    'static void bdmHashBytes(unsigned int *hash, const void *data, int size)', 'static int bdmHashDir(const char *path, bdm_fingerprint_t *fp, int subfolders = 0)',
    'static void bdmHashFile(const char *path, bdm_fingerprint_t *fp)', 'unsigned int bdmRootFingerprint(int mode, const char *gamePrefix)'))
budget = DEVICES[DEVICES.index('static constexpr int BDM_FINGERPRINT_ENTRIES'):DEVICES.index('static void bdmHashBytes(')]
fingerprint = budget + fingerprint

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
#define BDM_FINGERPRINT_UNREADABLE 0u
#define BDM_FINGERPRINT_TOO_BIG 1u
#define BDM_NET_HIDE_MISSES 8
#define MODE_FLAG_COMPAT_DMA 1
#define MODE_FLAG_READ_ONLY 2
#define USBMASS_IOCTL_GET_DEVICE_NUMBER 6
enum { BDM_TYPE_UNKNOWN = -1, BDM_TYPE_USB = 0, BDM_TYPE_ATA, BDM_TYPE_UDPBD, BDM_TYPE_PCCF };
enum { START_MODE_DISABLED = 0, START_MODE_AUTO = 2 };
struct iox_stat_t { unsigned int mode, size; };
struct iox_dirent_t { iox_stat_t stat; char name[256]; };
struct menu_item_t { int visible; };
struct opl_io_module_t { menu_item_t menuItem; };
struct item_list_t { int mode; int flags; void *owner; void *priv; };
struct bdm_device_data_t {
    int bdmMissCount, bdmSeenMounted, bdmDeviceType, bdmULSizePrev, massDeviceIndex, bdmHddIsLBA48, ataHighestUDMAMode;
    unsigned int FoldersCreated;
    char bdmDeviceRoot[BDM_DEVICE_ROOT_MAX], bdmDriver[32], bdmPrefix[64];
    unsigned int identifiedUnmountSeq, rootFingerprint;
    int identityPending;
};
static unsigned int BdmGeneration;
static volatile unsigned int BdmUnmountSeq;
static int gAllGames, gBDMStartMode = START_MODE_AUTO, gEnablePCCF;

// The scripted volume in mass0: -- its root and its CD folder (the rows).
typedef std::vector<std::pair<std::string, unsigned int>> listing_t;
static bool mounted = true;
static int failOpensAfter = -1; // >= 0: that many more opens succeed, then every open fails
static listing_t rootFiles, cdFiles, subFiles;
static std::map<std::string, listing_t> otherDirs; // any other folder; a name ending in '/' is a folder
static const listing_t *open_;
static size_t cursor;
static int reads; /* directory entries read */
static int opens;
static int fileXioDopen(const char *path) {
    ++opens;
    if (!mounted || failOpensAfter == 0)
        return -5;
    if (failOpensAfter > 0)
        --failOpensAfter;
    cursor = 0;
    static const listing_t none;
    const std::string p(path);
    open_ = p == "mass0:/" ? &rootFiles : p == "mass0:/CD" ? &cdFiles : p == "mass0:/CD/RPG" ? &subFiles : &none;
    if (otherDirs.count(p))
        open_ = &otherDirs[p];
    return 3;
}
static int fileXioDclose(int) { return 0; }
static int fileXioDread(int, iox_dirent_t *e) {
    if (cursor >= open_->size())
        return 0;
    std::string name = (*open_)[cursor].first;
    const bool folder = !name.empty() && name.back() == '/';
    if (folder)
        name.pop_back();
    snprintf(e->name, sizeof(e->name), "%s", name.c_str());
    e->stat.size = (*open_)[cursor].second;
    e->stat.mode = folder ? 0x1000u : 0x2000u;
    ++cursor;
    ++reads;
    return 1;
}
static std::string ulCfg; // mass0:/ul.cfg's bytes; empty = no file
static size_t ulAt;
static int open(const char *path, int) { if (std::string(path) != "mass0:/ul.cfg" || ulCfg.empty()) return -1; ulAt = 0; return 7; }
static int read(int, void *buf, int size) {
    int n = (int)std::min((size_t)size, ulCfg.size() - ulAt);
    memcpy(buf, ulCfg.data() + ulAt, n);
    ulAt += n;
    return n;
}
static int close(int) { return 0; }
#define O_RDONLY 0
#define FIO_S_ISDIR(m) (((m) & 0xF000u) == 0x1000u)
static void cueBuildGamesPath(const char *devPrefix, char *out, int outSize) { snprintf(out, outSize, "%sEMBER/games", devPrefix); }
static std::string browseSub;
static const char *folderGetSub(int) { return browseSub.c_str(); }
static int fileXioIoctl2(int, int, void *, int, void *out, int) { *(int *)out = 0; return 0; }
static int bdmReadDriverName(int, char *name, int size) { return snprintf(name, size, "usb"); }
static void bdmBuildGamePrefix(char *out, int size, const char *root) { snprintf(out, size, "%s/", root); }
static int bdmDetermineDeviceType(const char *) { return BDM_TYPE_USB; }
static int bdmEffectiveStartMode() { return START_MODE_AUTO; }
static int bdmTransportEnabled(int) { return 1; }
static int bdmCheckWritable(int) { return 1; }
static void loadFavourites() {}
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
@FINGERPRINT@
@UPDATE@
/* The probe, then what update() does after the rescan a 1 asks for: take the fingerprint on the worker. */
static int probe(item_list_t *list)
{
    const int r = bdmUpdateDeviceData(list);
    bdm_device_data_t *d = (bdm_device_data_t *)list->priv;
    if (r == 1 && !d->identityPending && d->identifiedUnmountSeq == BdmUnmountSeq) {
        const unsigned int fp = bdmRootFingerprint(list->mode, d->bdmPrefix);
        if (fp != BDM_FINGERPRINT_UNREADABLE)
            d->rootFingerprint = fp;
    }
    return r;
}

int main() {
    bdm_device_data_t data{};
    data.bdmDeviceType = BDM_TYPE_UNKNOWN;
    data.bdmULSizePrev = -2;
    opl_io_module_t owner{};
    item_list_t list{0, 0, &owner, &data};

    rootFiles = {{"DVD", 0}, {"hidden.txt", 12}, {"APPS", 0}, {"CD", 0}};
    cdFiles = {{"Alpha.iso", 700}};
    assert(probe(&list) == 1 && owner.menuItem.visible == 1); // stick A connects
    assert(!data.identityPending && data.rootFingerprint != 0);
    data.bdmULSizePrev = 0;                                                  // its list was read
    assert(probe(&list) == 0);                                 // nothing changed

    // Another device somewhere is removed: A is checked, and is still A.
    ++BdmUnmountSeq;
    opens = 0;
    assert(probe(&list) == 0 && opens == 6 && data.identifiedUnmountSeq == BdmUnmountSeq); // presence + root, CD, DVD, POPS, EMBER/games
    assert(!data.identityPending);
    opens = 0;
    assert(probe(&list) == 0 && opens == 1); // checked once per removal, not every probe

    // B has the same root entries but other games: the CD listing tells them apart.
    ++BdmUnmountSeq;
    cdFiles = {{"Beta.iso", 900}};
    assert(probe(&list) == 1 && !data.identityPending);
    cdFiles = {{"Alpha.iso", 700}};
    ++BdmUnmountSeq;
    assert(probe(&list) == 1); // and back to A
    assert(probe(&list) == 0);

    // A difference past the first 64 CD entries still tells two volumes apart (the scan reads them all).
    listing_t many;
    for (int i = 0; i < 100; i++)
        many.push_back({"Game" + std::to_string(i) + ".iso", 700u + i});
    cdFiles = many;
    ++BdmUnmountSeq;
    assert(probe(&list) == 1); // a new listing from A's: rescanned
    many[90].first = "Other.iso";
    cdFiles = many;
    ++BdmUnmountSeq;
    assert(probe(&list) == 1);
    ++BdmUnmountSeq;
    assert(probe(&list) == 0); // the same 100 entries: no rescan

    // ul.cfg with the same size but other games, and the browse subfolder's games, count too.
    ulCfg = std::string(64, 'a');
    ++BdmUnmountSeq;
    assert(probe(&list) == 1);
    ulCfg = std::string(64, 'b');
    ++BdmUnmountSeq;
    assert(probe(&list) == 1);
    browseSub = "RPG";
    subFiles = {{"One.iso", 1}};
    ++BdmUnmountSeq;
    assert(probe(&list) == 1); // the page lists CD/RPG now: its listing is part of the shape
    subFiles = {{"Two.iso", 1}};
    ++BdmUnmountSeq;
    assert(probe(&list) == 1);
    ++BdmUnmountSeq;
    assert(probe(&list) == 0);
    browseSub.clear();
    ulCfg.clear();
    cdFiles = {{"Alpha.iso", 700}};
    ++BdmUnmountSeq;
    assert(probe(&list) == 1);

    // Ember: the same EMBER/games folder names, but a different image inside one of them, is another volume.
    otherDirs["mass0:/EMBER/games"] = {{"Crash/", 0}, {"Spyro/", 0}};
    otherDirs["mass0:/EMBER/games/Crash"] = {{"Crash.cue", 100}, {"Crash.bin", 9000}};
    otherDirs["mass0:/EMBER/games/Spyro"] = {{"Spyro.cue", 100}};
    ++BdmUnmountSeq;
    assert(probe(&list) == 1); // Ember games appeared: a new shape
    ++BdmUnmountSeq;
    assert(probe(&list) == 0); // the same stick
    otherDirs["mass0:/EMBER/games/Spyro"] = {{"Notes.txt", 100}}; // same folder names, no image: not a game now
    ++BdmUnmountSeq;
    assert(probe(&list) == 1);
    otherDirs.clear();
    ++BdmUnmountSeq;
    assert(probe(&list) == 1);

    // A library larger than the budget is never confirmed by a cut-short hash: after a removal it is rescanned,
    // and the check reads no more than the budget (a slow card's whole library must not hold the worker).
    listing_t huge;
    for (int i = 0; i < 400; i++)
        huge.push_back({"Big" + std::to_string(i) + ".iso", 1u});
    cdFiles = huge;
    ++BdmUnmountSeq;
    assert(probe(&list) == 1);
    assert(data.rootFingerprint == BDM_FINGERPRINT_TOO_BIG);
    ++BdmUnmountSeq;
    opens = 0;
    reads = 0;
    assert(probe(&list) == 1 && reads <= 2 * 256 + 8); // too large to vouch for: rescanned; the check and the post-scan hash each stop at the budget
    otherDirs["mass0:/EMBER/games"] = {};
    for (int i = 0; i < 40; i++) /* more game folders than the budget opens */
        otherDirs["mass0:/EMBER/games"].push_back({"G" + std::to_string(i) + "/", 0});
    cdFiles = {{"Alpha.iso", 700}};
    ++BdmUnmountSeq;
    opens = 0;
    assert(probe(&list) == 1 && opens <= 2 * 24 + 2 && data.rootFingerprint == BDM_FINGERPRINT_TOO_BIG);
    otherDirs.clear();
    ++BdmUnmountSeq;
    assert(probe(&list) == 1 && data.rootFingerprint != BDM_FINGERPRINT_TOO_BIG);

    // The presence open succeeds but the fingerprint's does not: unproven, not confirmed, asked again.
    ++BdmUnmountSeq;
    const unsigned int pendingSeq = data.identifiedUnmountSeq;
    failOpensAfter = 1;
    assert(probe(&list) == 0 && data.identityPending && data.identifiedUnmountSeq == pendingSeq);
    failOpensAfter = -1;
    assert(probe(&list) == 0 && !data.identityPending && data.identifiedUnmountSeq == BdmUnmountSeq);

    // A is pulled and B pushed in before the next probe: no miss, but another volume.
    ++BdmUnmountSeq;
    rootFiles = {{"DVD", 0}, {"CD", 0}, {"hidden.txt", 40}};
    assert(probe(&list) == 1 && !data.identityPending); // identified again: the caller rescans B
    assert(data.identifiedUnmountSeq == BdmUnmountSeq && data.FoldersCreated == 0);
    assert(probe(&list) == 0);

    // A removal while the root cannot be read proves nothing either way: asked again next probe.
    ++BdmUnmountSeq;
    const unsigned int before = data.identifiedUnmountSeq;
    mounted = false;
    data.bdmMissCount = 0;
    (void)probe(&list); // a miss (debounced)
    mounted = true;
    assert(data.identifiedUnmountSeq == before);
    assert(probe(&list) == 0 && data.identifiedUnmountSeq == BdmUnmountSeq);

    // A page whose first scan failed still has its identity checked.
    data.bdmULSizePrev = -2;
    ++BdmUnmountSeq;
    rootFiles = {{"OTHER", 1}};
    assert(probe(&list) == 1);
    std::puts("ok");
}
'''

if not failures:
    program = (PROGRAM
               .replace('@FINGERPRINT@', fingerprint).replace('@UPDATE@', update))
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / 'swap.cpp'
        exe = Path(tmp) / 'swap'
        src.write_text(program, encoding='utf-8')
        build = subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Werror', '-Wno-unused-function', '-Wno-unused-variable',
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
print('bdm swap identity: a swapped stick is identified again; the same stick and unreadable roots are not')
