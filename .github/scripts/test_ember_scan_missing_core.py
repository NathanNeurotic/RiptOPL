"""A missing ember.elf must not hide games; explicit scan I/O failures preserve the last good list.

Aislinn (October 2026) asked for a useful error when a PS1 prerequisite is missing. The silent case
was the scan: cueScanDir returned 0 as soon as ember.elf would not open, so a missing or misnamed core
made every Ember game vanish with no message anywhere. The games now still list, and launching one
names the missing file.

What must NOT change is the FifthFox iLink guarantee the core check was added for: on a device whose
driver does not report ENOENT (mmceman collapses every failure into a bare -1), a device with a POPS
library and no EMBER folder must read as "nothing here" (0), never as an unreadable device (-1) --
-1 makes ps1FillGameList keep the whole last-good PS1 list, POPSTARTER rows included.

This compiles cueScanDir and its helpers from src/sources/cuesupport.cpp against a fake filesystem and
checks both rules, plus that every launch leg names the path it looked for (host::ui().missingFile).
Ported from the original's test of the same name.

The scan also skips folders that hold no launchable image (a top-level *.cue/*.exe/*.bin -- what
Ember's io_find_disc accepts): empty folders and the group-VMC folders game installers drop into
EMBER/games/ otherwise show up as dead rows (CosmicScale, October 2026). The fixture's "empty_"
folders model those; the image check rides the per-folder probe the scan already performs.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
failures = []


def read(rel):
    return (root / rel).read_text(encoding='utf-8').replace('\r\n', '\n')


def function_text(source, where, signature):
    match = re.search(r'^' + re.escape(signature) + r'[^;{]*\)\s*\{', source, re.M)
    if match is None:
        failures.append('%s: %s...) not found' % (where, signature))
        return ''
    end = source.index('\n}', match.start())
    return source[match.start():end] + '\n}\n'


def defines(source, where, names):
    out = []
    for name in names:
        match = re.search(r'^#define ' + name + r'\s+(\S+)', source, re.M)
        if match is None:
            failures.append('%s: #define %s not found' % (where, name))
            continue
        out.append('#define %s %s' % (name, match.group(1)))
    return '\n'.join(out) + '\n'


cue = read('src/sources/cuesupport.cpp')
header = read('include/cuesupport.h')
supportbase = read('include/supportbase.h')

constants = defines(header, 'include/cuesupport.h', (
    'CUE_NAME_MAX', 'CUE_NAME_LAUNCH_MAX',
    'EMBER_FOLDER_DEFAULT', 'EMBER_ELF_NAME', 'EMBER_GAMES_FOLDER'))
constants += defines(supportbase, 'include/supportbase.h', ('ISO_GAME_NAME_MAX',))

entry = re.search(r'^typedef struct\s*\{[^}]*\} cue_entry_t;', header, re.M)
if entry is None:
    failures.append('include/cuesupport.h: cue_entry_t not found')

functions = ''.join(function_text(cue, 'src/sources/cuesupport.cpp', sig) for sig in (
    'static char cueSep(',
    'static const char *cueEmberFolder(',
    'static int cueResolveEmberFile(',
    'int cueResolveEmber(',
    'static void cueBuildGamesDir(',
    'int cueNameLaunchable(',
    'static int cueNameIsDiscImage(',
    'static int cueEntryIsGame(',
    'int cueScanDir(',
))
functions += function_text(read('src/sources/hddsupport.cpp'), 'src/sources/hddsupport.cpp', 'static const char *hddEmberRoot(')

# cueNameIsDiscImage matches against the same extension table the scan uses -- extract it verbatim
# so the fixture can never drift from what Ember accepts.
exts = re.search(r'^static const char \*const cueDiscExts\[\] = \{[^}]*\};', cue, re.M)
if exts is None:
    failures.append('src/sources/cuesupport.cpp: cueDiscExts table not found')
else:
    functions = exts.group(0) + '\n\n' + functions

# Every launch leg must name the file it looked for, not just say "Missing ember.elf" -- and with the
# buffer that holds THAT file's path (CodeRabbit, #836: rejecting the old calls alone would also pass a
# leg that dropped its dialog or passed the wrong buffer).
EXPECTED = {
    'src/sources/bdmlaunch.cpp': ['host::ui().missingFile(_l(_STR_EMBER_NOT_FOUND), emberElf)',
                         'host::ui().missingFile(_l(_STR_EMBER_BIOS_MISSING), biosPath)',
                         'vcdDescribePopstarterLookup(vcdPrefix, vcdElf, sizeof(vcdElf))',
                         'host::ui().missingFile(_l(_STR_POPSTARTER_NOT_FOUND), vcdElf)'],
    'src/sources/ethsupport.cpp': ['host::ui().missingFile(_l(_STR_EMBER_NOT_FOUND), emberElf)',
                         'host::ui().missingFile(_l(_STR_EMBER_BIOS_MISSING), biosPath)',
                         'vcdDescribePopstarterLookup(gEthSupport.prefix(), vcdElf, sizeof(vcdElf))',
                         'host::ui().missingFile(_l(_STR_POPSTARTER_NOT_FOUND), vcdElf)'],
    'src/sources/mmcesupport.cpp': ['host::ui().missingFile(_l(_STR_EMBER_NOT_FOUND), emberElf)',
                          'host::ui().missingFile(_l(_STR_EMBER_BIOS_MISSING), biosPath)',
                          'vcdDescribePopstarterLookup(ps1Root, vcdElf, sizeof(vcdElf))',
                          'host::ui().missingFile(_l(_STR_POPSTARTER_NOT_FOUND), vcdElf)'],
    'src/sources/udpfssupport.cpp': ['host::ui().missingFile(_l(_STR_EMBER_NOT_FOUND), emberElf)',
                           'host::ui().missingFile(_l(_STR_EMBER_BIOS_MISSING), biosPath)'],
    'src/sources/hddsupport.cpp': ['hddShowEmberMissing(_STR_EMBER_NOT_FOUND, mountSrc, emberElf)',
                         'hddShowEmberMissing(_STR_EMBER_BIOS_MISSING, mountSrc, biosPath)',
                         'host::ui().missingFile(_l(_STR_ERR_FILE_INVALID), mountSrc)',
                         'vcdDescribePopstarterLookup("hdd0:__common/", vcdElf, sizeof(vcdElf))',
                         'host::ui().missingFile(_l(_STR_POPSTARTER_NOT_FOUND), vcdElf)'],
}
for rel, calls in EXPECTED.items():
    text = read(rel)
    if re.search(r'msgBox\(_l\(_STR_(EMBER_NOT_FOUND|EMBER_BIOS_MISSING|POPSTARTER_NOT_FOUND)\)', text):
        failures.append('%s: a PS1 "missing" message still shows no path (use host::ui().missingFile)' % rel)
    for call in calls:
        if call not in text:
            failures.append('%s: expected %s' % (rel, call))
# A partition that would not mount was never searched: it must not claim the ELF is missing.
if 'host::ui().missingFile(_l(_STR_EMBER_NOT_FOUND), mountSrc)' in read('src/sources/hddsupport.cpp'):
    failures.append('src/sources/hddsupport.cpp: a failed partition mount must not say "Missing ember.elf"')

HARNESS = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <sys/stat.h>

/* Everything the scan touches is faked. Renamed so nothing collides with the host's own headers. */
#undef errno
static int fake_errno;
#define errno fake_errno
#define LOG(...) ((void)0)
#define O_RDONLY 0
#define open fake_open
#define close fake_close
#define opendir fake_opendir
#define readdir fake_readdir
#define closedir fake_closedir
#define stat(...) fake_stat(__VA_ARGS__)
#define DIR fake_DIR
#define dirent fake_dirent

@CONSTANTS@
@ENTRY@

#define DT_REG 8
struct dirent { char d_name[256]; unsigned char d_type; };
typedef struct { int isGames; int hasImage; int isTomba; int isMultiTrack; int pos; } DIR;

static const char *coreFile;           /* the one path open() accepts; NULL = ember.elf missing */
static int gamesOpens;                 /* does EMBER/games open at all? */
static int gamesErrno;                 /* errno when it does not */
static const char *const *gameNames;   /* its entries; "file_*" are files, "empty_*" folders hold no image */
static int childOpenError, parentReadError, childReadError;
static int statProbeFailure;
static int multiTrackReads;
static DIR gamesDir, probeDir;
static struct dirent ent, probeEnt;    /* separate storage: a probe reads WHILE the games dir is mid-enumeration */
#define GAMES_PATH "mass0:/EMBER/games"

static int coreProbes;
static int open(const char *path, int flags) { (void)flags; ++coreProbes; return coreFile != NULL && !strcmp(path, coreFile) ? 3 : -1; }
static int close(int fd) { (void)fd; return 0; }
static int fake_stat(const char *path, struct stat *st)
{
    if (statProbeFailure) { errno=EIO; return -1; }
    memset(st,0,sizeof(*st));
    st->st_mode = strstr(path,"/file_") ? S_IFREG : S_IFDIR;
    return 0;
}
static const char *apaGames;           /* the games folder on the mounted APA partition */
static int apaError;
typedef struct { int unused; } iox_stat_t;
static int fileXioGetStat(const char *path, iox_stat_t *st)
{
    (void)st;
    return apaError ? -EIO : apaGames != NULL && !strncmp(path, "pfs", 3) && !strcmp(path + 4, apaGames + 4) ? 0 : -ENOENT;
}
static DIR *opendir(const char *path)
{
    size_t n = strlen(GAMES_PATH);
    if (!strncmp(path, "pfs1:", 5)) {
        errno = apaError ? EIO : strstr(path, "/file_") ? ENOTDIR : ENOENT;
        if (apaError || apaGames == NULL || strncmp(path, apaGames, strlen(apaGames)) || strstr(path, "/file_"))
            return NULL;
        DIR *found = strcmp(path, apaGames) ? &probeDir : &gamesDir;
        memset(found, 0, sizeof(*found));
        found->isGames = found == &gamesDir;
        found->hasImage = strstr(path, "/empty_") == NULL;
        return found;
    }
    if (!strcmp(path, GAMES_PATH) || !strcmp(path, "mmce0:/EMBER/games")) {
        if (!gamesOpens) {
            errno = gamesErrno;
            return NULL;
        }
        gamesDir.isGames = 1;
        gamesDir.pos = 0;
        return &gamesDir;
    }
    if (!strncmp(path, GAMES_PATH "/", n + 1) && strncmp(path + n + 1, "file_", 5) != 0) {
        if (childOpenError) { errno=EIO; return NULL; }
        probeDir.isGames = 0;
        probeDir.hasImage = strncmp(path + n + 1, "empty_", 6) != 0;
        probeDir.isTomba = strcmp(path + n + 1, "Tomba!") == 0;
        probeDir.isMultiTrack = strcmp(path + n + 1, "MultiTrack") == 0;
        probeDir.pos = 0;
        return &probeDir; /* a game folder answers its probe */
    }
    /* Real BDM fs_dopen negates FR_NO_PATH (5), which newlib exposes as EIO. */
    errno = strstr(path,"/file_") ? EIO : ENOENT;
    return NULL;
}
static struct dirent *readdir(DIR *d)
{
    if ((d->isGames && parentReadError && d->pos >= (parentReadError==2 ? 3 : 0)) || (!d->isGames && childReadError)) { errno=EIO; return NULL; }
    if (!d->isGames) {
        if (d->isMultiTrack) {
            multiTrackReads++;
            if (d->pos == 3)
                return NULL;
            snprintf(probeEnt.d_name, sizeof(probeEnt.d_name), "%s", d->pos++ < 2 ? "track.bin" : "game.cue");
            return &probeEnt;
        }
        /* a folder probe: the folder holds "game.cue" unless it is an empty_ folder */
        if (!d->hasImage || d->pos != 0)
            return NULL;
        d->pos++;
        snprintf(probeEnt.d_name, sizeof(probeEnt.d_name), "%s", d->isTomba ? "CDROM.CUE" : "game.cue");
        return &probeEnt;
    }
    if (gameNames == NULL || gameNames[d->pos] == NULL)
        return NULL;
    snprintf(ent.d_name, sizeof(ent.d_name), "%s", gameNames[d->pos++]);
    return &ent;
}
static int closedir(DIR *d) { (void)d; return 0; }

@FUNCTIONS@

static int fails;
static const char *const games[] = {".", "..", "Alpha", "Beta", "empty_GroupVMC", "file_readme.txt", NULL};
static const char *const vaporGames[] = {"Tomba!", NULL};
static const char *const multiTrackGames[] = {"MultiTrack", NULL};

static void expect(const char *what, const char *core, int opens, int err, int want, const char *prefix)
{
    cue_entry_t *list = NULL;
    coreFile = core;
    gamesOpens = opens;
    gamesErrno = err;
    gameNames = games;
    coreProbes = 0;
    int got = cueScanDir(prefix, &list);
    if ((!opens && strncmp(prefix, "mass", 4) && (err == 0 || err == EPERM)) ? coreProbes == 0 : coreProbes != 0) {
        printf("FAIL %s: unexpected core probes %d\n", what, coreProbes);
        fails++;
    }
    if (got != want) {
        printf("FAIL %s: cueScanDir returned %d, expected %d\n", what, got, want);
        fails++;
    } else if (want > 0 && (list == NULL || strcmp(list[0].name, "Alpha") || strcmp(list[1].name, "Beta"))) {
        printf("FAIL %s: the two game folders were not listed\n", what);
        fails++;
    }
    if (want <= 0 && list != NULL) { puts("FAIL: incomplete scan published rows");fails++; }
    free(list);
}

int main(void)
{
    const char *core = "mass0:/EMBER/ember.elf";

    expect("core present, games listed", core, 1, 0, 2, "mass0:/");
    expect("core MISSING still lists the game folders", NULL, 1, 0, 2, "mass0:/");
    expect("FatFs missing path is empty", NULL, 0, 5, 0, "mass0:/");
    expect("FatFs missing file is empty", core, 0, 4, 0, "mass0:/");
    expect("FatFs internal error preserves list", core, 0, 2, -1, "mass0:/");
    expect("FatFs disk error preserves list", NULL, 0, 1, -1, "mass0:/");
    expect("legacy driver ambiguous missing core remains empty", NULL, 0, EPERM, 0, "mmce0:/");
    expect("POSIX missing path is empty", NULL, 0, ENOENT, 0, "mmce0:/");
    expect("POSIX I/O error preserves list", NULL, 0, EIO, -1, "mmce0:/");

    childOpenError=1; expect("child open EIO",core,1,0,-1, "mass0:/"); childOpenError=0;
    parentReadError=1; expect("parent readdir EIO",core,1,0,-1, "mass0:/"); parentReadError=0;
    parentReadError=2; expect("parent EIO after one good game",core,1,0,-1, "mass0:/"); parentReadError=0;
    childReadError=1; expect("child readdir EIO",core,1,0,-1, "mass0:/"); childReadError=0;
    /* RiptOPL #594: an entry that neither opens nor stats (BDM FatFs lists an exFAT name outside its
     * code page as "?") is skipped; the folders that do open still list. */
    statProbeFailure=1; expect("an entry that neither opens nor stats is skipped",core,1,0,2, "mass0:/"); statProbeFailure=0;

    /* Exact USB layout reported by Vapor: mass0:/EMBER/games/Tomba!/CDROM.CUE,
     * with an uppercase disc suffix and an exclamation mark in the folder name. */
    coreFile = core;
    gamesOpens = 1;
    gamesErrno = 0;
    gameNames = vaporGames;
    cue_entry_t *vaporList = NULL;
    int vaporCount = cueScanDir("mass0:/", &vaporList);
    if (vaporCount != 1 || vaporList == NULL || strcmp(vaporList[0].name, "Tomba!")) {
        printf("FAIL USB Ember layout Tomba!/CDROM.CUE: got %d rows\n", vaporCount);
        fails++;
    }
    free(vaporList);
    gameNames = multiTrackGames;
    cue_entry_t *multiTrackList = NULL;
    int multiTrackCount = cueScanDir("mass0:/", &multiTrackList);
    if (multiTrackCount != 1 || multiTrackList == NULL ||
        multiTrackList[0].image != CUE_IMAGE_PENDING || multiTrackReads != 1) {
        puts("FAIL: a BIN should confirm the row without enumerating the remaining tracks");
        fails++;
    }
    free(multiTrackList);
    /* Large libraries are no longer clipped at 2048 folders. */
    static char largeNames[2200][24];
    static const char *largeGames[2201];
    for (int i = 0; i < 2200; i++) {
        snprintf(largeNames[i], sizeof(largeNames[i]), "Game%04d", i);
        largeGames[i] = largeNames[i];
    }
    gameNames = largeGames;
    cue_entry_t *large = NULL;
    int largeCount = cueScanDir("mass0:/", &large);
    if (largeCount != 2200 || large == NULL || strcmp(large[2199].name, "Game2199")) {
        printf("FAIL large Ember list: got %d rows\n", largeCount);
        fails++;
    }
    free(large);
    /* Issue 842: an __.EMBER partition holds an EMBER folder, or is that folder itself. */
    gameNames = games;
    const struct { const char *games; int error, want; const char *scan, *live; } apa[] = {
        {"pfs1:/EMBER/games", 0, 2, "pfs1:/", "pfs0:/"},
        {"pfs1:/games", 0, 2, "pfs1:", "pfs0:"},
        {NULL, 0, 0, "pfs1:", "pfs0:"},
    };
    for (size_t i = 0; i < sizeof(apa) / sizeof(apa[0]); i++) {
        cue_entry_t *list = NULL;
        apaGames = apa[i].games;
        apaError = apa[i].error;
        int got = cueScanDir(hddEmberRoot(0), &list);
        if (got != apa[i].want || strcmp(hddEmberRoot(0), apa[i].scan) || strcmp(hddEmberRoot(1), apa[i].live)) {
            printf("FAIL APA row %d: got %d, roots %s and %s\n", (int)i, got, hddEmberRoot(0), hddEmberRoot(1));
            fails++;
        }
        free(list);
    }
    /* A partition that cannot be asked right now may be of either kind. */
    apaError = 1;
    if (hddEmberRoot(0) != NULL || hddEmberRoot(1) != NULL) {
        puts("FAIL: a failed look at the partition was taken for a layout");
        fails++;
    }
    return fails ? 1 : 0;
}
'''

if not failures:
    program = (HARNESS.replace('@CONSTANTS@', constants)
               .replace('@ENTRY@', 'typedef unsigned char u8;\n' + re.search(r'^enum \{\s*CUE_IMAGE_NONE[^}]*\};', header, re.M)[0] + '\n' + entry.group(0))
               .replace('@FUNCTIONS@', functions))
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / 'scan.c'
        exe = Path(tmp) / ('scan' + ('.exe' if sys.platform == 'win32' else ''))
        src.write_text(program, encoding='utf-8')
        # -Wno-format-truncation: the scan length-checks a name before copying it, which GCC cannot see.
        build = subprocess.run(['gcc', '-std=gnu99', '-Wall', '-Werror', '-Wno-unused-function', '-Wno-format-truncation',
                                '-o', str(exe), str(src)],
                               capture_output=True, text=True, check=False)
        if build.returncode != 0:
            failures.append('scan harness did not compile:\n' + build.stderr)
        else:
            run = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
            if run.returncode != 0:
                failures.extend(run.stdout.strip().splitlines() or ['scan harness exited %d' % run.returncode])

# What the user actually reads: the helpers that format the second line, compiled from the source.
host_cpp = read('src/app/host.cpp')
_m = host_cpp.index('    void missingFile(const char *message, const char *path) override\n    {')
_b = host_cpp.index('\n    {', _m)
gui = ('static void guiMsgBoxMissing(const char *message, const char *path)\n' +
       host_cpp[_b + 1:host_cpp.index('\n    }\n', _b) + 6].replace('\n    ', '\n') + '\n')
hdd = read('src/sources/hddsupport.cpp')
vcd = read('src/sources/vcdsupport.cpp')
vcd_defines = defines(read('include/system.h'), 'include/system.h', ('POPS_FOLDER',))
MESSAGES = r'''
#include <stdio.h>
#include <string.h>
struct UIItem;
#define APA_IDMAX 32
@DEFINES@
static char gPopstarterPath[256];
static char shown[512];
static int boxes;
static int guiMsgBox(const char *text, int addAccept, struct UIItem *ui) { (void)addAccept; (void)ui; boxes++; snprintf(shown, sizeof(shown), "%s", text); return 0; }
static char *_l(int id) { static char t[32]; snprintf(t, sizeof(t), "MSG%d", id); return t; }
@FUNCTIONS@
static int fails;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL %s: got [%s]\n", m, shown); fails++; } } while (0)
int main(void)
{
    char out[256];
    guiMsgBoxMissing("Missing ember.elf", "mass0:/EMBER/ember.elf");
    CHECK(!strcmp(shown, "Missing ember.elf\nmass0:/EMBER/ember.elf"), "message, then the path on its own line");
    guiMsgBoxMissing("Missing ember.elf", "");
    CHECK(!strcmp(shown, "Missing ember.elf"), "an empty path shows the bare message");
    guiMsgBoxMissing("Missing ember.elf", NULL);
    CHECK(!strcmp(shown, "Missing ember.elf"), "a NULL path shows the bare message");
    guiMsgBoxMissing("100% sure %s", "mass0:/x");
    CHECK(!strcmp(shown, "100% sure %s\nmass0:/x"), "the translated label is text, never a format");
    hddShowEmberMissing(7, "hdd0:__.EMBER", "pfs0:/EMBER/ember.elf");
    CHECK(!strcmp(shown, "MSG7\nhdd0:__.EMBER/EMBER/ember.elf"), "the HDD names the partition, not pfs0:");
    hddShowEmberMissing(7, "hdd0:__.EMBER0", "pfs0:/ember.elf");
    CHECK(!strcmp(shown, "MSG7\nhdd0:__.EMBER0/ember.elf"), "a partition that is the Ember folder itself");
    vcdDescribePopstarterLookup("mass0:/", out, sizeof(out));
    snprintf(shown, sizeof(shown), "%s", out);
    CHECK(!strcmp(out, "mass0:/POPS/POPSTARTER.ELF"), "POPSTARTER is looked for in the device's POPS folder");
    vcdDescribePopstarterLookup("hdd0:__common/", out, sizeof(out));
    snprintf(shown, sizeof(shown), "%s", out);
    CHECK(!strcmp(out, "hdd0:__common/POPS/POPSTARTER.ELF"), "the HDD's POPSTARTER home is __common");
    snprintf(gPopstarterPath, sizeof(gPopstarterPath), "mc0:/MINE/POPSTARTER.ELF");
    vcdDescribePopstarterLookup("mass0:/", out, sizeof(out));
    snprintf(shown, sizeof(shown), "%s", out);
    CHECK(!strcmp(out, "mc0:/MINE/POPSTARTER.ELF"), "a custom POPSTARTER.ELF Path is the one named");
    return fails ? 1 : 0;
}
'''
helpers = (gui + 'namespace host {\nstruct Ui { void missingFile(const char *m, const char *p) { guiMsgBoxMissing(m, p); } };\nstatic Ui &ui() { static Ui u; return u; }\n}\n' +
           function_text(hdd, 'src/sources/hddsupport.cpp', 'static void hddShowEmberMissing(') +
           function_text(vcd, 'src/sources/vcdsupport.cpp', 'static char vcdSep(') +
           function_text(vcd, 'src/sources/vcdsupport.cpp', 'void vcdDescribePopstarterLookup('))
if not failures:
    program = MESSAGES.replace('@DEFINES@', vcd_defines).replace('@FUNCTIONS@', helpers)
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / 'messages.cpp'
        exe = Path(tmp) / ('messages' + ('.exe' if sys.platform == 'win32' else ''))
        src.write_text(program, encoding='utf-8')
        build = subprocess.run(['g++', '-Wall', '-Werror', '-Wno-unused-function', '-Wno-format-truncation',
                                '-o', str(exe), str(src)], capture_output=True, text=True, check=False)
        if build.returncode != 0:
            failures.append('message harness did not compile:\n' + build.stderr)
        else:
            run = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
            if run.returncode != 0:
                failures.extend(run.stdout.strip().splitlines() or ['message harness exited %d' % run.returncode])

if failures:
    print('\n'.join(failures))
    sys.exit(1)
print('ember scan: missing core still lists games, legacy missing folders stay empty, explicit read errors fail safely; image-less folders are skipped; launch messages name the path')
