#!/usr/bin/env python3
"""A remount of the APA data home (hddsupport.cpp hddMountSupportHome) drops the HDD's art listings.

The NBD server hands the drive to a PC and resets the IOP on the way out, so the remount is when covers can
have appeared that the in-RAM listing of pfs0:ART has never seen. Re-arming the fail memo alone does not show
them: the old listing answers "not there" before the device is asked, and the cover is parked as missing again.

The real hddMountSupportHome, cleanUpSupportModules and hddIopWasReset run here against a scripted mount and
the real art index.
"""
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
hdd = (ROOT / 'src/sources/hddsupport.cpp').read_text(encoding='utf-8')


def function(signature):
    start = hdd.index(signature)
    return hdd[start:hdd.index('\n}\n', start) + 2]


program = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "include/artindex.h"
#define LOG(...) ((void)0)
enum { FIO_MT_RDWR = 1, KEEPIOP_EXCEPTION = 1, KEEP_PFS_FDS_EXCEPTION = 2, PDIOC_CLOSEALL = 3 };
static char gOPLPart[64];
static const char *gHDDPrefix;
static const char hddPrefix[] = "pfs0:";
static int mounts, mountResult, memoRearmed, listingHeldAtRearm;
static int hddDvrDrvLoaded, hddDvrDriverTried, hddDvrDriverReady;
struct HddSupport
{
    int modulesLoaded = 0, modulesLoadCount = 0, supportModulesLoaded = 0, supportErrToasted = 0, oplHomeAutoPlus = 0;
    int loadCoreSupportModules() { supportModulesLoaded = 1; return 1; }
    void findOplPartition() { strcpy(gOPLPart, "hdd0:+OPL"); }
    void clearRecoveredErrors() {}
    void cleanUpSupportModules(int exception);
};
static HddSupport gHddSupport;
static int fileXioUmount(const char *) { return 0; }
static int fileXioMount(const char *, const char *, int) { mounts++; return mountResult; }
static int fileXioDevctl(const char *, int, void *, int, void *, int) { return 0; }
static void hddFlushCache(void) {}
static int hddCheckOPLFolder(const char *) { return 0; }
static const char NEW_COVER[] = "pfs0:ART/SLUS_000.01_COV";
static void cacheInvalidateFailMemo(void)
{
    memoRearmed++;
    /* Covers asked again from here on: the old listing must already be gone. */
    listingHeldAtRearm = !artIndexMayExistCached("pfs0:ART/SLUS_000.01_COV.png");
}
@FUNCTIONS@
static int find(void)
{
    char out[256];
    return artIndexFindPicture(NEW_COVER, out, sizeof(out));
}
static void copyCover(void)
{
    FILE *f = fopen("ART/SLUS_000.01_COV.png", "w");
    assert(f != NULL);
    fclose(f);
}
int main(void)
{
    artIndexSetOwnerThread(7);
    mountResult = -1; /* the data partition is not there yet */
    hddMountSupportHome(1);
    assert(gHDDPrefix == NULL && memoRearmed == 0);
    mountResult = 0;
    hddMountSupportHome(1);
    assert(gHDDPrefix != NULL && !strcmp(gHDDPrefix, "pfs0:") && memoRearmed == 1);
    assert(find() == 0); /* listed, and the cover is not on the drive */
    copyCover();
    hddMountSupportHome(1); /* still mounted: nothing changed hands, so the listing is kept */
    assert(find() == 0 && memoRearmed == 1);

    /* NBD server stop: the sources are torn down, the IOP is reset, the home is mounted again. */
    const int before = mounts;
    gHddSupport.cleanUpSupportModules(0);
    hddIopWasReset();
    hddMountSupportHome(1);
    assert(mounts == before + 1 && memoRearmed == 2);
    assert(!listingHeldAtRearm);
    assert(find() == 1); /* the cover the PC copied is found without a manual Refresh */

    /* HDD page Off, but the settings home is on APA: the source never registered, so nothing tears it down
     * before the reset. The reset unmounted pfs0: all the same, and the home must be mounted again. */
    const int offBefore = mounts;
    hddIopWasReset();
    hddMountSupportHome(1);
    assert(mounts == offBefore + 1 && gHDDPrefix != NULL && memoRearmed == 3);
    return 0;
}
'''.replace('@FUNCTIONS@', '\n'.join(function(s) for s in (
    'static void hddMountSupportHome(int createCommonHome)',
    'void HddSupport::cleanUpSupportModules(int exception)',
    'void hddIopWasReset(void)')))

with tempfile.TemporaryDirectory(prefix='hdd-remount-art-') as temp:
    t = Path(temp)
    (t / 'include').mkdir()
    for name in ('artindex.h', 'artindexint.h'):
        shutil.copy(ROOT / 'include' / name, t / 'include' / name)
    (t / 'include/opl.h').write_text('')
    (t / 'include/ioman.h').write_text('#define LOG(...) ((void)0)\n')
    (t / 'fileXio_rpc.h').write_text(''.join(f'static inline int fileXio{name} {{ return -1; }}\n' for name in (
        'Dopen(const char *)', 'Dclose(int)', 'Ioctl2(int, int, void *, unsigned, void *, unsigned)')))  # mass* only
    (t / 'kernel.h').write_text(r'''
#include <dirent.h>
#include <string.h>
static inline int GetThreadId(void) { return 7; }
static inline void DIntr(void) {}
static inline void EIntr(void) {}
static inline DIR *pfsOpendir(const char *path) { return opendir(strncmp(path, "pfs0:", 5) ? path : path + 5); }
#define opendir pfsOpendir
''')
    (t / 'ART').mkdir()
    (t / 'ART/SLUS_999.99_COV.png').write_text('x')
    (t / 'main.cpp').write_text(program, encoding='utf-8')
    exe = t / 'remount'
    subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-Wno-unused-variable', '-I', str(t), '-I', str(ROOT), str(t / 'main.cpp'),
                    str(ROOT / 'src/gfx/artindex.cpp'), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], cwd=temp, check=True)
print('ok   hddMountSupportHome: a remount drops the pfs listings before covers are asked for again; a live mount keeps them')
