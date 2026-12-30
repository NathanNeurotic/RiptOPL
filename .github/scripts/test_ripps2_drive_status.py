"""Drive Status and DIAG.TXT, ported from RIPPS2 (akilluminati47/RIPPS2, builds 114-115).

1. The hardware log keeps the newest lines when it wraps, never splits the copy, and DIAG.TXT carries a header (version,
   uptime, pad fault runs, Game ID) and then the lines. The launch-time save only runs with Debug on, and never to a
   memory card or an MMCE card.
2. The size, driver and format names the page shows.
3. The wiring: the main menu item, the dialog (hidden unused lines, Save Diagnostics), the BDM free-space devctl in
   the vendored driver, and the log lines at the pad, MMCE Game ID, launch, boot and settings-save sites.
"""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]


def read(rel):
    return (root / rel).read_text(encoding='utf-8')


def function(source, signature):
    pos = source.index(signature)
    start = source.index('{', pos)
    depth = 0
    for i in range(start, len(source)):
        if source[i] == '{':
            depth += 1
        elif source[i] == '}':
            depth -= 1
            if depth == 0:
                return source[pos:i + 1]
    raise AssertionError('unterminated ' + signature)


def run(name, code, cwd):
    src = Path(cwd) / (name + '.c')
    exe = Path(cwd) / (name + '.exe')
    src.write_text(code)
    subprocess.run(['cc', '-std=gnu99', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', str(src), '-o', str(exe)], check=True, cwd=cwd)
    subprocess.run([str(exe)], check=True, cwd=cwd)


# ---- 1. the log (platform/diaglog.cpp) and DIAG.TXT (core/diagsave.cpp) ----
diag = read('src/platform/diaglog.cpp') + '\n' + read('src/core/diagsave.cpp')
body = re.sub(r'#include "include/[a-z]+\.h"\n', '', diag).replace('#include <kernel.h>\n', '').replace('#include <unistd.h>\n', '')
ds = read('src/ui/drivestatus.cpp')
# The actual report writer, with a captured snapshot supplied by the fixture.
# The Ember page has a row per Ember setting.
summary = re.search(r'^enum \{\s*EMBER_DISPLAY = 0,.*?^\};', read("include/opl.h"), re.M | re.S).group(0) + '\n' + \
    ds[ds.index('#define DS_LINE_SIZE'):ds.index('// "12.3 GB" from KB')]
summary = '#define DSTAT_LINES 16\n' + summary.replace('static int dsSection;\n', '')
summary += '\n' + '\n'.join(function(ds, s) for s in (
    'static void dsSet(', 'static const char *dsRow(', 'static int dsWriteBuf(',
    'static int dsAppendLine(', 'static int dsWriteSummary('
))
log_mocks = r'''
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <stdarg.h>
#include <unistd.h>
#ifdef _WIN32
#include <fcntl.h>
#endif
static int zeroByteWriteSeen = 0;
static ssize_t checkedWrite(int fd, const void *buf, size_t n)
{
    if (n == 0)
        zeroByteWriteSeen = 1;
    if (n > 7)
        n = 7;
    return write(fd, buf, n);
}
#define write checkedWrite
#include <errno.h>
#include <fcntl.h>
#include <string.h>
/* On the console close() answers the IOP's own descriptor (2 or more) when it worked, and below 0 when it failed. */
static int failClose;
static int consoleClose(int fd)
{
    if (close(fd) < 0)
        return -1;
    if (failClose && --failClose == 0) {
        errno = EIO;
        return -1;
    }
    return 2;
}
#define close consoleClose
static int denyBackup, cardWrites, transientEnxio, openChecks;
static int syncs, syncResult;
static int syncPfs(const char *path) { (void)path; return ++syncs, syncResult; }
static int cardOpen(const char *p, int flags, ...)
{
    if (!strncmp(p, "mc0:", 4)) {
        if (flags & O_TRUNC)
            ++cardWrites;
        else {
            ++openChecks;
            if (transientEnxio) {
                errno = (openChecks <= 2 && p[4] == '/') ? ENXIO : ENOENT;
                return -1;
            }
            if (denyBackup) {
                errno = p[4] == '/' ? EIO : ENOENT;
                return -1;
            }
        }
        p = "./OPL/DIAG.TXT";
    }
    return open(p, flags, 0666);
}
#define open cardOpen
typedef unsigned int u32;
#define OPL_VERSION "test"
''' + "\n".join(re.findall(r"^#define MMCE_GAMEID_\w+.*$", read("include/mmcesupport.h"), re.M)) + "\n" + function(read("include/mmcesupport.h"), "static inline const char *mmceGameIdModeLabel(") + r'''
static int intrOn = 1;
static int DIntr(void) { int was = intrOn; intrOn = 0; return was; }
static int EIntr(void) { intrOn = 1; return 1; }
static char cfgDir[64] = "./";
static char *configGetDir(void) { return cfgDir; } /* the settings device only */
static char cfgHome[64] = "./OPL";
static const char *configGetHomePath(void) { return cfgHome; } /* the settings folder */
static const char *configGetLoadHome(void) { return "pfs0:/OPL/"; }
static void padGetFaultCounters(u32 *a, u32 *b) { *a = 7; *b = 3; }
static int gMMCEEnableGameID = 1, gEnableDebug = 0;
void diagLog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int diagCopy(char *out, int size, int *wrapped);
int diagSave(const char *dir, char *path, int pathSize);
int diagLastSaveError(const char **stage);
void diagSaveBeforeLaunch(void);
'''
popstarter_rows = '\n'.join(re.findall(r'^    dsSet\(DS_EMBER, EMBER_SETTING_COUNT \+ [12], "POPSTARTER .*$', ds, re.M))
assert len(popstarter_rows.splitlines()) == 2, 'both POPSTARTER diagnostic rows'
log_main = r'''
static char buf[DIAG_SIZE + 1];
static int slurp(const char *path, char *out, int size)
{
    FILE *f = fopen(path, "rb");
    int n;
    if (f == NULL)
        return -1;
    n = (int)fread(out, 1, size - 1, f);
    out[n] = '\0';
    fclose(f);
    return n;
}
int main(void)
{
    static char file[DIAG_SIZE * 2];
    char path[128];
    int wrapped = 1, len, i;

#ifdef _WIN32
    /* The PS2 file I/O fixtures operate on bytes, including explicit CRLF. */
    assert(_set_fmode(_O_BINARY) == 0);
#endif

    len = diagCopy(buf, sizeof(buf), &wrapped);
    assert(len == 0 && !wrapped);
    diagLog("pad: %u polls in a row could not be read", 5u);
    assert(intrOn); /* interrupts back on after the write */
    intrOn = 0; /* a caller that has them off keeps them off */
    diagLog("nested");
    assert(!intrOn);
    intrOn = 1;
    len = diagCopy(buf, sizeof(buf), &wrapped);
    buf[len] = '\0';
    assert(strstr(buf, "pad: 5 polls in a row could not be read\r\n") && strstr(buf, "nested\r\n") && !wrapped);

    diagBootLaunch("hdd0:__system:pfs:/launcher/RIPTOPL-RA-UNPAKT.ELF", "hdd0:__system:pfs:/launcher");
    strcpy(cfgHome, "mass0:/");
    gMMCEEnableGameID = 2;
    diagBootSettings(1, "hybrid: exFAT, APA settings carried over", 1);
    gMMCEEnableGameID = 1;
    strcpy(cfgHome, "./OPL");

    /* past the ring's size: the newest lines stay, in order */
    for (i = 0; i < 2000; i++)
        diagLog("line %04d", i);
    len = diagCopy(buf, sizeof(buf), &wrapped);
    buf[len] = '\0';
    assert(len == DIAG_SIZE && wrapped);
    assert(strstr(buf, "line 1999\r\n") != NULL && strstr(buf, "line 0000") == NULL);
    {
        const char *a = strstr(buf, "line 1500"), *b = strstr(buf, "line 1999");
        assert(a != NULL && b != NULL && a < b);
    }
    /* a smaller copy keeps the newest bytes */
    len = diagCopy(buf, 64, &wrapped);
    buf[len] = '\0';
    assert(len == 64 && wrapped && strstr(buf, "line 1999\r\n") != NULL);

    /* DIAG.TXT: header, then the log */
    /* the default is the settings folder, not its device (CodeRabbit on OPL #1084) */
    const char *stage;
    syncResult = -EIO;
    assert(!diagSave(NULL, path, sizeof(path)) && diagLastSaveError(&stage) == EIO && !strcmp(stage, "sync"));
    syncResult = 0;
    assert(diagSave(NULL, path, sizeof(path)) == 1 && syncs == 2); /* the console is often switched off next */
    assert(!strcmp(path, "./OPL/DIAG.TXT"));
    assert(slurp(path, file, sizeof(file)) > DIAG_SIZE);
    assert(!strncmp(file, "RiptOPL test diagnostics, ", 26));
    assert(strstr(file, "longest run of missed pad reads: 7 polls; of empty reads: 3 polls\r\n"));
    assert(strstr(file, "MMCE: Game ID Slot 1\r\n") && strstr(file, "(the oldest lines have rolled out of the log)"));
    assert(strstr(file, "line 1999\r\n"));
    assert(!strstr(file, "Recent log\r\n"));
    assert(strstr(file, "Boot argv[0]: hdd0:__system:pfs:/launcher/RIPTOPL-RA-UNPAKT.ELF\r\n"
                        "Launch directory: hdd0:__system:pfs:/launcher\r\n"
                        "HDD layout: APA + MBR hybrid\r\n"
                        "Boot home reason: hybrid: exFAT, APA settings carried over\r\n"
                        "Settings home at boot: mass0:/\r\nMaster settings loaded from: pfs0:/OPL/\r\n"
                        "MMCE Game ID at boot: Slot 2\r\n"));

    dsCount = 1;
    strcpy(dsLines[0], "mass0:/  iLink");
    strcpy(dsLines[1], "stale device snapshot");
    strcpy(dsSummary[DS_HARDWARE - 1][1], "ROM version: 0170EC20030227");
    strcpy(dsSummary[DS_NEUTRINO - 1][2], "Video: 480p");
    strcpy(dsSummary[DS_EMBER - 1][4], "Controller: Analog");
    assert(diagSaveReport(NULL, path, sizeof(path), dsWriteSummary) == 1);
    assert(slurp(path, file, sizeof(file)) > DIAG_SIZE);
    assert(strstr(file, "Devices\r\nmass0:/  iLink\r\n\r\n"
                        "Hardware\r\nROM version: 0170EC20030227\r\n\r\n"
                        "Neutrino defaults\r\nVideo: 480p\r\n\r\n"
                        "Ember defaults\r\nController: Analog\r\n\r\nRecent log\r\n"));
    assert(!strstr(file, "stale device snapshot"));
    assert(strstr(file, "MMCE Game ID at boot: Slot 2\r\n"));
    diagBootLaunch(NULL, "");
    diagBootSettings(-1, "START held, settings skipped", 0);
    assert(strstr(file, "Recent log\r\n") < strstr(file, "line 1999\r\n"));
    /* The configured POPSTARTER path must survive at its full 255-byte limit. */
    {
        char gPopstarterPath[256], expected[288];
        memset(gPopstarterPath, 'x', sizeof(gPopstarterPath) - 1);
        memcpy(gPopstarterPath, "mass0:/", 7);
        memcpy(gPopstarterPath + sizeof(gPopstarterPath) - 5, ".ELF", 5);
        @POPSTARTER_ROWS@
        snprintf(expected, sizeof(expected), "POPSTARTER configured path: %s\r\n", gPopstarterPath);
        assert(diagSaveReport(NULL, path, sizeof(path), dsWriteSummary) == 1);
        assert(slurp(path, file, sizeof(file)) > DIAG_SIZE);
        assert(strstr(file, expected) && strstr(file, "POPSTARTER fallback: game device, then memory card\r\n"));
    }
    remove(path);

    /* A failed backup must prevent a destructive open, even when the alias reports ENOENT. */
    denyBackup = 1;
    {
        const char *stage = NULL;
        assert(!diagSave("mc0:/OPL", path, sizeof(path)) && !cardWrites);
        assert(diagLastSaveError(&stage) == EIO && stage != NULL && !strcmp(stage, "backup"));
    }
    denyBackup = 0;
    assert(diagSave("mc0:/OPL", path, sizeof(path)) && cardWrites == 1);
    assert(diagSave("mc0:/OPL", path, sizeof(path)) && cardWrites == 2);
    FILE *large = fopen("./OPL/DIAG.TXT", "wb");
    assert(large && fwrite(file, 1, sizeof(file), large) == sizeof(file));
    fclose(large);
    assert(!diagSave("mc0:/OPL", path, sizeof(path)) && cardWrites == 2);
    remove("./OPL/DIAG.TXT");
    /* A transient ENXIO (sceMcResChangedCard) on the first probe recovers on retry. */
    transientEnxio = 1;
    openChecks = 0;
    {
        const char *stage = "stale";
        assert(diagSave("mc0:/OPL", path, sizeof(path)) && cardWrites == 3);
        assert(diagLastSaveError(&stage) == 0 && stage == NULL);
    }
    transientEnxio = 0;
    /* A close that does fail is an error, and the report that was there comes back whole (#814). */
    {
        const char *stage = NULL;
        FILE *old = fopen("./OPL/DIAG.TXT", "wb");
        assert(old && fputs("the report before", old) >= 0 && fclose(old) == 0);
        failClose = 2; /* the backup's close works, the report's does not */
        assert(!diagSave("mc0:/OPL", path, sizeof(path)));
        assert(diagLastSaveError(&stage) == EIO && stage != NULL && !strcmp(stage, "close"));
        assert(slurp("./OPL/DIAG.TXT", file, sizeof(file)) == 17 && !strcmp(file, "the report before"));
    }
    remove("./OPL/DIAG.TXT");

    /* an unwritable folder: 0, and the path still says where */
    assert(diagSave("./no/such/dir/", path, sizeof(path)) == 0 && !strcmp(path, "./no/such/dir/DIAG.TXT"));

    /* before a launch: Debug off writes nothing; on, never to a card */
    diagSaveBeforeLaunch();
    assert(slurp("./OPL/DIAG.TXT", file, sizeof(file)) < 0);
    gEnableDebug = 1;
    strcpy(cfgDir, "mc0:");
    strcpy(cfgHome, "mc0:OPL");
    diagSaveBeforeLaunch();
    strcpy(cfgDir, "mmce0:");
    strcpy(cfgHome, "mmce0:/OPL/");
    diagSaveBeforeLaunch();
    strcpy(cfgDir, "./");
    strcpy(cfgHome, "./OPL/");
    diagSaveBeforeLaunch();
    assert(slurp("./OPL/DIAG.TXT", file, sizeof(file)) > 0);
    assert(strstr(file, "Boot argv[0]: (missing)\r\nLaunch directory: (unknown)\r\nHDD layout: not probed"));
    assert(strstr(file, "Master settings loaded from: (none, using defaults)"));
    assert(!strstr(file, "pfs0:/OPL/"));
    assert(!zeroByteWriteSeen);
    puts("diaglog ok");
    return 0;
}
'''
with tempfile.TemporaryDirectory(prefix='drive-status-') as temp:
    (Path(temp) / 'OPL').mkdir()
    run('diaglog', log_mocks + body + summary + log_main.replace('@POPSTARTER_ROWS@', popstarter_rows), temp)
    assert not (Path(temp) / 'mc0:OPL').exists() and not list(Path(temp).glob('mc*DIAG.TXT')) and not list(Path(temp).glob('mmce*'))
print('ok   the hardware log: wrap keeps the newest lines, DIAG.TXT header, launch save only with Debug and never to a card')

# ---- 2. names ----
helpers = '\n\n'.join(function(ds, s) for s in ('void dsSizeText(', 'const char *dsDriverLabel(', 'const char *dsFsName('))
# The devctl sends cluster counts; the menu multiplies in 64 bits. KB in a u32 stopped at 4 TB (an 8 TB drive: 3.9 TB).
FREE_KB = '(unsigned long long)o[0] * o[2] / 1024'
TOTAL_KB = '(unsigned long long)o[1] * o[2] / 1024'
NO_ROOM = '(unsigned long long)o[0] * o[2] < (unsigned long long)size'
assert 'dsSizeText(' + FREE_KB + ', a, sizeof(a));' in ds and 'dsSizeText(' + TOTAL_KB + ', b, sizeof(b));' in ds
assert 'if (' + NO_ROOM + ')' in function(read('src/core/filemgr.cpp'), 'static int fmRoomFor('), 'free space in bytes'
names_main = r'''
#include <stdio.h>
#include <string.h>
#include <assert.h>
''' + helpers + '''
static unsigned long long freeKb(const unsigned int *o) { return ''' + FREE_KB + '''; }
static unsigned long long totalKb(const unsigned int *o) { return ''' + TOTAL_KB + '''; }
static int noRoom(const unsigned int *o, long long size) { return ''' + NO_ROOM + '''; }
''' + r'''
int main(void)
{
    /* an 8 TB exFAT drive with 2 MB clusters, as the devctl reports it */
    static const unsigned int big[4] = {3815400u, 3815400u, 2u * 1024 * 1024, 4};
    static const unsigned int one[4] = {1u, 3815400u, 2u * 1024 * 1024, 4};
    static const unsigned int most[4] = {0xFFFFFFF5u, 0xFFFFFFF5u, 32u * 1024 * 1024, 4};
    static const unsigned int stick[4] = {975000u, 975000u, 32u * 1024, 3};
    char t[24];
    dsSizeText(totalKb(big), t, sizeof(t));
    assert(!strcmp(t, "7.2 TB"));
    dsSizeText(freeKb(big), t, sizeof(t));
    assert(!strcmp(t, "7.2 TB"));
    dsSizeText(0xFFFFFFFFULL, t, sizeof(t)); /* the old u32 KB cap */
    assert(!strcmp(t, "3.9 TB"));
    dsSizeText(totalKb(stick), t, sizeof(t));
    assert(!strcmp(t, "29.7 GB"));
    assert(freeKb(most) == 0xFFFFFFF5ULL * 32 * 1024 && totalKb(most) > 0xFFFFFFFFULL); /* no wrap at exFAT's limits */
    assert(!noRoom(big, 50LL * 1024 * 1024 * 1024) && !noRoom(big, 5LL * 1024 * 1024 * 1024 * 1024));
    assert(!noRoom(one, 2LL * 1024 * 1024) && noRoom(one, 2LL * 1024 * 1024 + 1));
    char s[24];
    dsSizeText(512, s, sizeof(s));
    assert(!strcmp(s, "512 KB"));
    dsSizeText(8 * 1024, s, sizeof(s));
    assert(!strcmp(s, "8 MB"));
    dsSizeText(1536ULL * 1024, s, sizeof(s));
    assert(!strcmp(s, "1.5 GB"));
    dsSizeText(976762584ULL, s, sizeof(s)); /* a "1 TB" drive */
    assert(!strcmp(s, "931.5 GB"));
    dsSizeText(2ULL * 1024 * 1024 * 1024 + 512ULL * 1024 * 1024, s, sizeof(s));
    assert(!strcmp(s, "2.5 TB"));
    assert(!strcmp(dsDriverLabel("usb"), "USB") && !strcmp(dsDriverLabel("sd"), "iLink") && !strcmp(dsDriverLabel("sdc"), "MX4SIO"));
    assert(!strcmp(dsDriverLabel("udp"), "UDPBD") && dsDriverLabel("ata") == NULL && !strcmp(dsDriverLabel("pccf"), "pccf"));
    assert(!strcmp(dsFsName(4), "exFAT") && !strcmp(dsFsName(3), "FAT32") && !strcmp(dsFsName(2), "FAT16") && !strcmp(dsFsName(1), "FAT12"));
    puts("names ok");
    return 0;
}
'''
with tempfile.TemporaryDirectory(prefix='drive-status-') as temp:
    run('names', names_main, temp)
print('ok   sizes (an 8 TB drive: 7.2 TB, not 3.9 TB), room for a copy, drivers and formats by name')

# ---- 3. wiring ----
scan = function(ds, 'static void dsScan(')
assert 'fileXioDopen(root)' in scan and 'bdmReadDriverName(dir, driver, sizeof(driver))' in scan, 'the driver name the safe way'
assert 'BDM_DEVCTL_VOLINFO' in scan and 'hddGetSpace(&total, &freeS)' in scan and 'HDIOC_FREESECTOR, NULL, 0, &freeCount, sizeof(freeCount)' in read('src/platform/hdd.cpp') and 'mcGetInfo(' in scan and '"mmce%d:/"' in scan
section = function(ds, 'static void dsShowSection(')
assert 'diaSetVisible(diaDriveStatus, DSTAT_LINE_FIRST + i,' in section, 'unused lines hidden'
assert 'dsRow(section, i)' in section
show = function(ds, 'void guiShowDriveStatus(')
# The scan runs on the I/O thread with a seconds count on screen; the dialog is filled after it, here.
assert 'guiRenderTextScreen' not in scan and 'diaSet' not in scan, 'no drawing or dialog writes from the I/O thread'
assert show.index('dsRunScan(&dsScan);') < show.index('dsShowSection(DS_DEVICES);'), 'the lines are set once the scan is done'
runner = function(ds, 'void dsRunScan(')
assert 'guiHandleDeferedIO(&dsScanBusy, message, IO_CUSTOM_SIMPLEACTION' in runner and '&guiWaitSecondsStatus)' in runner
assert 'if (!dsScanDone) {' in runner and 'scan();' in runner, 'a scan that could not be queued still runs'
fm = read('src/ui/guifilemgr.cpp')
fmscan = function(fm, 'static void fmScanDrives(')
assert 'guiRenderTextScreen' not in fmscan and 'dsRunScan(&fmScanDrives);' in fm, 'the File Manager drive list counts the seconds too'
assert '_l(_STR_DRIVE_STATUS_SETTINGS), configGetHomePath())' in scan, 'the settings folder, not only its device'
mmce = read('src/sources/mmcesupport.cpp')
assert mmce.count('diagSaveBeforeLaunch();') == 3, 'saved before the Game ID switch and again after its wait, on both cores'
assert '== DSTAT_SAVE_DIAG' in show
assert 'diagSaveReport(NULL, where, sizeof(where), dsWriteSummary)' in show
assert 'diaExecuteDialog(diaDriveStatus, DSTAT_SECTION, 1, dsUpdateSection)' in show
assert show.index('guiLock()') < show.index('_l(sectionIds[i])') < show.index('guiCopyNameList(sections)') < show.index('guiUnlock()')
assert 'snapshot != NULL ? snapshot : sections' in show
assert 'internalEnglish[sectionIds[i]]' in show
assert show.index('diaExecuteDialog(') < show.index('diaSetEnum(diaDriveStatus, DSTAT_SECTION, NULL)') < show.index('guiFreeNameList(snapshot)')
dialogs = read('src/ui/dialogs.cpp')
dia = function(dialogs, 'struct UIItem diaDriveStatus[] =')
assert dia.count('DSTAT_LINE_FIRST + ') == 16
assert 'DSTAT_SAVE_DIAG' in dia
assert '_STR_HINT_SAVE_DIAGNOSTICS' in dia
assert '{UI_ENUM, DSTAT_SECTION,' in dia
assert 'DSTAT_LINES 16' in read('include/drivestatus.h')
menu = read('src/ui/menusys.cpp')
assert 'MENU_DRIVE_STATUS, _STR_DRIVE_STATUS' in menu and 'guiShowDriveStatus();' in menu
yaml = read('ps2.yaml')
assert 'src/platform/diaglog.cpp' in yaml and 'src/core/diagsave.cpp, src/ui/drivestatus.cpp' in yaml

alloc = read('modules/vmc/genvmc/vmc_alloc.h')
assert re.search(r'#define BDM_DEVCTL_VOLINFO\s+0x52500002', alloc), 'the same number RIPPS2 uses'
driver = read('modules/bdm/bdmfs_fatfs/src/fs_driver.c')
vol = function(driver, 'static int fs_devctl(')
assert 'case BDM_DEVCTL_VOLINFO:' in vol
assert 'if (vol < 0 || vol > 9 || buf == NULL || buflen < 16)' in vol, 'checked before any use'
assert 'f_getfree(root, &nclst, &vfs)' in vol and 'o[3] = vfs->fs_type;' in vol
case = vol[vol.index('case BDM_DEVCTL_VOLINFO:'):vol.index('case USBMASS_DEVCTL_STOP_UNIT:')]
assert 'o[0] = nclst;' in case and 'o[1] = vfs->n_fatent - 2;' in case, 'cluster counts'
assert '0xFFFFFFFF' not in case and '1024' not in case, 'nothing clamped or cut to KB in the driver'

assert 'if (notReadyRun_ >= 4)' in read('src/core/pad.cpp') and 'diagLog("pad: %u polls in a row could not be read"' in read('src/core/pad.cpp')
mmce = read('src/sources/mmcesupport.cpp')
for line in ('diagLog("gameid %s (%s): sent"',
             'diagLog("mmce: the game\'s card ready after %d ms"', 'diagLog("launch: %s (%s) from MMCE slot %d, Game ID %s"'):
    assert line in mmce, line
launch = function(mmce, 'void MmceSource::launch(')
assert launch.index('cacheAbortMmceImageLoadsTimed') < launch.index('diagSaveBeforeLaunch();') < launch.index('deinitEx('), \
    'saved after the art reads stop and before the drives go down'
system = read('src/platform/system.cpp') + read('src/platform/sysneutrino.cpp')
for line in ('diagLog("launch: Neutrino %s', 'diagLog("launch: POPSTARTER %s, %s"', 'diagLog("launch: Ember %s, game %s"',
             'diagLog("launch: OPL core, %s, %s, logo %d, compat 0x%x"'):
    assert line in system, line
assert 'diagSaveBeforeLaunch' not in system, 'no file writes after the drives are taken down'
opl = read('src/app/opl.cpp') + read('src/app/settingsio.cpp')
assert 'diagLog("boot: the menu is up; settings from %s", configGetDir());' in opl
assert 'diagLog("settings: not saved to %s, error %d", failedPath, gLastSaveErrno);' in opl
assert 'diagLog("game settings: not saved to %s, error %d"' in menu
print('ok   wiring: main menu, dialog, VOLINFO devctl, log lines at pad, Game ID, launch, boot and save sites')
