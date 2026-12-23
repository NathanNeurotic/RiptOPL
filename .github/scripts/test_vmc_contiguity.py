"""Execute the real completion probe with MMCE and FATFS ioctl contracts.

Ported from the original's test of the same name (sysVMCContiguity there). mcemu follows a card in up to
VMC_MAX_FRAGS pieces, so only more than that is worth a warning. sysVMCMapFits lives in src/platform/sysvmc.cpp;
the warning shown after creation is guiGameVMCLayoutWarning (src/ui/guigame.cpp), since it asks the
HDD source for its PFS map and the platform layer cannot.
"""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / 'src/platform/sysvmc.cpp').read_text(encoding='utf-8')
start = source.index('int sysVMCMapFits(void)')
end = source.index('\n}\n', start) + 3
function = source[start:end]
gui = (root / 'src/ui/guigame.cpp').read_text(encoding='utf-8')
start = gui.index('static int guiGameVMCLayoutWarning(void)')
function += gui[start:gui.index('\n}\n', start) + 3].replace('guiGameVMCLayoutWarning', 'sysVMCLayoutWarning')
pieces = re.search(r'^#define VMC_MAX_FRAGS (\d+)$', (root / 'modules/mcemu/bdm_map.h').read_text(encoding='utf-8'), re.M)
program = r'''
#include <assert.h>
#include <stddef.h>
#include <string.h>
typedef unsigned long long u64;
#define O_RDONLY 0
#define USBMASS_IOCTL_GET_LBA 1
#define USBMASS_IOCTL_GET_FRAGLIST 2
#define LOG(...) ((void)0)
@PIECES@
enum { _STR_VMC_FRAGMENTED_ON_CREATE = 7, _STR_VMC_PFS_LIMIT_ON_CREATE = 9 };
static char gVMCCreatePath[256];
static int mapFits, mapChecks;
static int hddVMCMapFits(const char *path) { assert(!strcmp(path, gVMCCreatePath)); mapChecks++; return mapFits; }
static const char *sysVMCCreatePath(void) { return gVMCCreatePath; }
static int openResult=4, result, suppliesLba, fragments, calls, closes;
static int open(const char *path, int flags) { (void)path; (void)flags; return openResult; }
static int close(int fd) { (void)fd; closes++; return 0; }
static int ps2sdk_get_iop_fd(int fd) { return fd+10; }
static int fileXioIoctl2(int fd, int cmd, void *arg, int arglen, void *out, int outlen) {
    (void)arg; (void)arglen;
    assert(fd == 14);
    if (cmd == USBMASS_IOCTL_GET_LBA) {
        assert(outlen == sizeof(u64));
        if (suppliesLba) *(u64 *)out = 0x123456789ULL;
        return result;
    }
    assert(cmd == USBMASS_IOCTL_GET_FRAGLIST && out == NULL && outlen == 0);
    calls++; return fragments;
}
@FUNCTION@
int main(void) {
    assert(sysVMCMapFits() == -1 && closes == 0);
    strcpy(gVMCCreatePath, "mmce0:/VMC/card.bin");
    // Actual mmceman contract: successful unsupported ioctl, output untouched; ioctl returns 0.
    result=0; suppliesLba=0; fragments=0;
    assert(sysVMCMapFits() == -1 && calls == 0 && closes == 1);
    suppliesLba=1; fragments=1;
    assert(sysVMCMapFits() == 1 && calls == 1 && closes == 2);
    fragments=VMC_MAX_FRAGS+1; assert(sysVMCMapFits() == 0 && calls == 2 && closes == 3);
    fragments=-5; assert(sysVMCMapFits() == -1 && calls == 3 && closes == 4);
    fragments=0; assert(sysVMCMapFits() == -1 && calls == 4 && closes == 5);
    fragments=2; assert(sysVMCMapFits() == 1 && calls == 5 && closes == 6);
    fragments=VMC_MAX_FRAGS; assert(sysVMCMapFits() == 1 && calls == 6 && closes == 7);
    result=-1; assert(sysVMCMapFits() == -1 && calls == 6 && closes == 8);
    openResult=-1; assert(sysVMCMapFits() == -1 && closes == 8);

    /* The warning shown after creation: BDM asks the fragment count, the HDD its PFS map. */
    openResult=4; result=0; suppliesLba=1; fragments=VMC_MAX_FRAGS+1;
    strcpy(gVMCCreatePath, "mass0:/VMC/card.bin");
    assert(sysVMCLayoutWarning() == _STR_VMC_FRAGMENTED_ON_CREATE && mapChecks == 0);
    fragments=1; assert(sysVMCLayoutWarning() == -1);
    fragments=VMC_MAX_FRAGS; assert(sysVMCLayoutWarning() == -1);
    fragments=-5; assert(sysVMCLayoutWarning() == -1);
    calls=0; strcpy(gVMCCreatePath, "pfs0:VMC/card.bin");
    mapFits=0; assert(sysVMCLayoutWarning() == _STR_VMC_PFS_LIMIT_ON_CREATE && mapChecks == 1 && calls == 0);
    mapFits=1; assert(sysVMCLayoutWarning() == -1);
    mapFits=-1; assert(sysVMCLayoutWarning() == -1);
    strcpy(gVMCCreatePath, "pfs0:OPL/VMC/card.bin"); mapFits=0;
    assert(sysVMCLayoutWarning() == _STR_VMC_PFS_LIMIT_ON_CREATE && calls == 0);
    return 0;
}
'''.replace('@FUNCTION@', function).replace('@PIECES@', pieces.group(0))
with tempfile.TemporaryDirectory() as temp:
    temp = Path(temp)
    cfile, exe = temp / 'test.c', temp / 'test'
    cfile.write_text(program, encoding='utf-8')
    subprocess.run(['gcc', '-std=gnu99', '-Wall', '-Wextra', '-Werror', str(cfile), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print('VMC completion: unsupported MMCE ioctl stays unknown; the fragment count tells a card mcemu can map from one it cannot and from failed/empty queries')
print('VMC completion: BDM cards in too many pieces get the fragmented warning, HDD cards the PFS map warning, unknown stays silent')
