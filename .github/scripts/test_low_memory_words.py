#!/usr/bin/env python3
"""Two words of low memory are 0 when Street Fighter Alpha Anthology or Vampire: Darkstalkers Collection starts.

The games put (word at 0x80000 | word at 0xC0000) into a header of their data and hang when anything but 0 is there
(issue #434, found by pcm720). Nobody clears the first one before a game starts. The second one is in the module
storage of the OPL core.

Runs the real storage code of sysLaunchLoaderElf() with sendIrxKernelRAM() at the console's own addresses, in the
three kinds of editions, for every device, with modules of many sizes. For the discs of these games both places must stay
empty, whatever else the launch puts into the storage. For every other disc the storage must be what it was, without a gap,
and 0x80000 must be left alone: a loader may still have code there.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def read(path):
    return (ROOT / path).read_text(encoding='utf-8').replace('\r\n', '\n')


def cut(source, start, end, keep=0):
    if start not in source:
        sys.exit('%r not found' % start)
    at = source.index(start)
    return source[at:source.index(end, at) + keep]


def function(source, start):
    return cut(source, start, '\n}\n', 3)


system = read('src/platform/system.cpp')
send = function(system, 'static unsigned int sendIrxKernelRAM(')
launch = cut(system, 'void sysLaunchLoaderElf(', '\n}\n', 3)
end = '    ModuleStorageEnd = (void *)((u8 *)ModuleStorage + ModuleStorageSize);\n'
storage = cut(launch, '    // Wipe the low user memory region', end, len(end))

# Every module the function can take: "size_<name>" and "<name>".
modules = sorted(set(re.findall(r'\bsize_(\w+_irx)\b', send)) - {'cdvdman_irx', 'mcemu_irx', 'cdvdfsv_irx', 'eesync_irx'})
defines = '\n'.join(re.findall(r'^(?:#define\s+CORE_IRX_|constexpr int CORE_IRX_).*$', system, re.M))
overlay = read('ee_core/include/igrovl.h')

HARNESS = r'''
#include <algorithm>
#include <initializer_list>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "ee_core/include/modules.h"

#define LOG(...)        ((void)0)
#define DI()            ((void)0)
#define EI()            ((void)0)
#define COMPAT_MODE_6   0x20
#define OPL_MOD_STORAGE 0x00097000
#define PADEMU_SOURCE_NET 2
@DEFINES@
@OVERLAY@
#define EECORE_IGR_STACK_BYTES 0x1000
enum { IGR_HDD_MODE_NONE, IGR_HDD_MODE_APA };

#ifdef RETROACHIEVEMENTS
#define RA 1
#else
#define RA 0
#endif
#ifdef IGR_MENU
#define MENU 1
#else
#define MENU 0
#endif

#define WORD_LOW  0x80000
#define WORD_HIGH 0xC0000
#define CLEAR     0x100

/* The modules. No byte of one is 0, so that anything over the words shows. */
#define ROOM 0x20000
@MODULES@
static struct { const char *name; u8 *data; int *size; } all[] = {@TABLE@};
static u8 cdvdman_irx[ROOM], mcemu_irx[ROOM], ioprp[ROOM * 2];
static int size_cdvdman_irx, size_mcemu_irx, size_IOPRP_img, size_cdvdfsv_irx, size_eesync_irx;
static int gEnablePadEmu, gPadEmuSettings, gMMCEIGRSlot, gIgrMenu, gRATelemetry, gEnableDebug;
static char gExitPath[64];
static u32 gSysUdpfsBdServerIp;
static int gSysOnlinePlay;
#define NET_ADAPTER_USB_RNDIS 1
static int gNetAdapter;
static unsigned char gSysUsbNet;

/* What the launch put into the storage behind the modules. */
struct Block { const char *name; const u8 *at; unsigned int size; u8 seed; };
static Block blocks[64];
static int blockCount, rest[6];

static void fill(u8 *at, unsigned int size, u8 seed)
{
    for (unsigned int i = 0; i < size; i++)
        at[i] = (u8)(seed + i * 7) | 1;
}

static unsigned int place(const char *name, void *at, unsigned int room, unsigned int size)
{
    if (size == 0 || size > room)
        return 0;
    const u8 seed = (u8)(0x40 + blockCount * 2);
    fill((u8 *)at, size, seed);
    blocks[blockCount++] = {name, (u8 *)at, size, seed};
    return size;
}

static unsigned int patch_IOPRP_image(void *image, void *cdvdman, unsigned int size)
{
    memcpy(image, ioprp, size_IOPRP_img + size);
    return size_IOPRP_img + size;
}
static unsigned int patch_IOPRP_image_disc_size(void) { return size_IOPRP_img; }
static unsigned int patch_IOPRP_image_disc(void *image) { return patch_IOPRP_image(image, NULL, 0); }
static unsigned int addIopPatch(const char *, const char *, irxptr_t *) { return 0; }
static int sysModeIsNetBlock(const char *mode) { return !strcmp(mode, "BDM_UDP_MODE") || !strcmp(mode, "BDM_UFS_MODE") || !strcmp(mode, "UDPFS_MODE"); }
static int sysModeHasNoRATelemetry(const char *mode) { return !strcmp(mode, "BDM_CF_MODE") || !strcmp(mode, "BDM_UDP_MODE"); }

static struct Launch
{
    int raWatchCount() { return rest[0]; }
    unsigned int raWorkBytes(void *at, unsigned int) { return place("RetroAchievements work area", at, 0x100000, rest[0]); }
    unsigned int igrCheatsPlace(void *at, unsigned int room) { return at ? place("cheats of the in-game menu", at, room, rest[1]) : 0; }
    unsigned int pnachBlobPlace(void *at, unsigned int room) { return at ? place("PNACH code", at, room, rest[2]) : 0; }
    const u8 *igrRaHunt(const char *, int *count, int *bytes, int *total, int *unlocked)
    {
        static u8 hunt[0x1000];
        const u8 seed = (u8)(0x40 + blockCount * 2);
        fill(hunt, sizeof(hunt), seed);
        *count = rest[3] ? 1 : 0;
        *bytes = rest[3];
        *total = 2;
        *unlocked = 1;
        return hunt;
    }
} services;
namespace host { static Launch &launch() { return services; } }

static int sysPlaceIgrOverlay(void) { return 1; }
static int igrClassifyHddPath(const char *path) { return strncmp(path, "hdd0:", 5) ? IGR_HDD_MODE_NONE : IGR_HDD_MODE_APA; }
static int sysBuildIgrHddBlob(const char *, int, void *at, unsigned int room, unsigned int *size)
{
    *size = place("exit program", at, room, rest[5]);
    return *size ? 1 : -2;
}

@SYSEXEC@
@LOCATIONS@
@RESERVE@
@SEND@

static u8 *storageStart, *storageEnd;

/* The part of sysLaunchLoaderElf() that fills the storage, as it is. */
static void launchGame(const char *filename, const char *mode_str, unsigned int compatflags)
{
    unsigned int modules, ModuleStorageSize;
    void *ModuleStorage, *ModuleStorageEnd;
    int size_cdvdman = size_cdvdman_irx;
    void **cdvdman_irx = (void **)::cdvdman_irx, **mcemu_irx = (void **)::mcemu_irx;
    (void)size_cdvdman;
@STORAGE@
#ifdef IGR_OVERLAY
    if (raHunt)
        blocks[blockCount++] = {"locked achievements", raHunt, (unsigned int)raHuntBytes, (u8)(raHunt[0] & ~1)};
#endif
    if (igrStack)
        place("IGR stack", igrStack, EECORE_IGR_STACK_BYTES, EECORE_IGR_STACK_BYTES);
    std::sort(blocks, blocks + blockCount, [](const Block &a, const Block &b) { return a.at < b.at; });
    storageStart = (u8 *)ModuleStorage;
    storageEnd = (u8 *)ModuleStorageEnd;
}

static const char *what;
static int step;
#define CHECK(condition, ...)                                 \
    do {                                                      \
        if (!(condition)) {                                   \
            printf("%s, step %d: ", what, step);              \
            printf(__VA_ARGS__);                              \
            printf("\n");                                     \
            exit(1);                                          \
        }                                                     \
    } while (0)

static bool empty(unsigned int from)
{
    for (unsigned int i = 0; i < CLEAR; i++)
        if (((u8 *)(uintptr_t)from)[i])
            return false;
    return true;
}

/* Every module is whole, in the table's order, aligned for the DMA, and nothing lies over anything else. */
static const u8 *checkContents(unsigned int *modulesSize)
{
    const irxtab_t *table = (const irxtab_t *)storageStart;
    const u8 *at = (const u8 *)(table->modules + table->count);

    *modulesSize = (unsigned int)((at - storageStart + 15) & ~15);
    CHECK(table->count >= 4, "only %d modules", table->count);
    for (int i = 0; i < table->count; i++) {
        const irxptr_t *m = &table->modules[i];
        const unsigned int size = GET_OPL_MOD_SIZE(m->info);
        const u8 *data = (const u8 *)m->ptr, *from = i == 1 ? ioprp : NULL;
        for (const auto &a : all)
            if (a.data[0] == data[0] && a.data[1] == data[1] && a.data[2] == data[2] && *a.size == (int)size)
                from = a.data;
        if (from == NULL)
            from = mcemu_irx;
        CHECK((uintptr_t)data % 16 == 0, "module %d is not aligned", i);
        CHECK(data >= at, "module %d starts inside the one before it", i);
        CHECK(!memcmp(data, from, size), "module %d is damaged", i);
        at = data + size;
        *modulesSize += (size + 15) & ~15;
    }
    for (int i = 0; i < blockCount; i++) {
        CHECK((uintptr_t)blocks[i].at % 64 == 0, "the %s is not aligned", blocks[i].name);
        CHECK(blocks[i].at >= at, "the %s starts inside what is before it", blocks[i].name);
        for (unsigned int j = 0; j < blocks[i].size; j++)
            CHECK(blocks[i].at[j] == (u8)((u8)(blocks[i].seed + j * 7) | 1), "the %s is damaged", blocks[i].name);
        at = blocks[i].at + blocks[i].size;
    }
    CHECK(at <= storageEnd, "the storage ends at %p, the launch data at %p", storageEnd, at);
    return at;
}

static void run(const char *disc, const char *mode, bool reads)
{
    static char name[96];
    snprintf(name, sizeof(name), "%s, %s", disc, mode);
    what = name;
    blockCount = 0;
    memset((void *)WORD_LOW, 0xEE, 0x80000);
    launchGame(disc, mode, 0);

    unsigned int size;
    const u8 *end = checkContents(&size);
    if (reads) {
        CHECK(empty(WORD_LOW), "0x80000 is not 0");
        CHECK(empty(WORD_HIGH), "0xC0000 is not 0");
        CHECK(((u8 *)WORD_LOW)[CLEAR] == 0xEE, "more than the %d bytes at 0x80000 are gone", CLEAR);
        /* Only the exit program for the internal HDD is too big for what is left behind the word. */
        if (storageStart + size <= (u8 *)WORD_HIGH)
            CHECK(blockCount == (rest[0] && RA && !sysModeHasNoRATelemetry(mode)) + (rest[1] && MENU) + (rest[2] > 0) + (rest[3] && RA && gIgrMenu) + 1,
                  "%d item(s) behind the modules, which end at %p; the last one ends at %p", blockCount, storageStart + size, end);
        return;
    }
    for (unsigned int i = 0; i < 0x4000; i++)
        CHECK(((u8 *)WORD_LOW)[i] == 0xEE, "0x%x has been changed", WORD_LOW + i);
    /* no gap: the modules follow each other, and so does the rest at the next multiple of 64 */
    size = (size + 63) & ~63;
    for (int i = 0; i < blockCount; i++) {
        CHECK(blocks[i].at == storageStart + size, "the %s is at %p, not at %p", blocks[i].name, blocks[i].at, storageStart + size);
        size += (blocks[i].size + 63) & ~63;
    }
}

int main(void)
{
    static const char *const modes[] = {"BDM_USB_MODE", "BDM_ILK_MODE", "BDM_M4S_MODE", "BDM_ATA_MODE", "ETH_MODE", "HTTP_MODE",
                                        "MMCE_MODE", "BDM_UDP_MODE", "BDM_UFS_MODE", "UDPFS_MODE", "HDD_MODE"};
    /* the last two are the budget editions of the two before them */
    static const char *const discs[] = {"SLUS_213.17", "SLES_540.85", "SLPM_664.09", "SLPM_659.98", "SLPM_668.54", "SLPM_666.37"};
    static const char *const others[] = {"SLUS_213.18", "SLUS_209.77", "SLPM_659.9"};

    for (uintptr_t base : {(uintptr_t)WORD_LOW, (uintptr_t)0x01fc7000})
        if (mmap((void *)base, 0x80000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) != (void *)base) {
            perror("mmap");
            return 1;
        }
    int seed = 1;
    for (auto &a : all)
        fill(a.data, ROOM, (u8)(seed += 2));
    fill(cdvdman_irx, ROOM, (u8)(seed += 2));
    fill(mcemu_irx, ROOM, (u8)(seed += 2));
    fill(ioprp, sizeof(ioprp), (u8)(seed += 2));

    /* The edges, and a launch that does not know its disc. */
    what = "edges";
    const struct { const char *disc; uintptr_t at; unsigned int size; uintptr_t to; } edges[] = {
        {"SLUS_213.17", 0xBF000, 0x1000, 0xBF000}, {"SLUS_213.17", 0xBF000, 0x1001, 0xC0100}, {"SLUS_213.17", 0xC0000, 1, 0xC0100},
        {"SLUS_213.17", 0xC00FF, 1, 0xC0100}, {"SLUS_213.17", 0xC0100, 0x1000, 0xC0100}, {"SLUS_213.18", 0xBF000, 0x2000, 0xBF000},
        {NULL, 0xBF000, 0x2000, 0xBF000}, {"", 0xBF000, 0x2000, 0xBF000}};
    for (const auto &e : edges) {
        step = &e - edges;
        void *to = sysSkipLowWords(e.disc, (void *)e.at, e.size);
        CHECK(to == (void *)e.to, "%u bytes at 0x%x go to %p", e.size, (unsigned int)e.at, to);
    }
    memset((void *)WORD_LOW, 0xEE, CLEAR);
    sysClearLowWords(NULL);
    CHECK(*(u8 *)WORD_LOW == 0xEE, "cleared for a disc without an ID");

    int modes_run = 0;
    for (const char *mode : modes) {
        for (step = 0; step < 96; step++) {
            /* Modules of ordinary sizes. The disc image's grows, and moves all that follows over the words. */
            int n = step;
            for (auto &a : all)
                *a.size = 0x900 + (n = (n * 5 + 3) % 32) * 0x90 + n % 13;
            size_cdvdman_irx = 0x5000;
            size_cdvdfsv_irx = size_eesync_irx = 0x1000;
            size_IOPRP_img = 0x2000 + step * 0x5b0;
            size_mcemu_irx = step % 3 ? 0x2ff1 : 0;
            gEnablePadEmu = step / 3 % 2;
            gPadEmuSettings = 1;
            gMMCEIGRSlot = step / 5 % 2;
            gIgrMenu = step / 7 % 2;
            gRATelemetry = step / 11 % 2;
            rest[0] = step % 4 ? 0x1f00 * (step % 4) : 0;
            rest[1] = step % 5 * 0x700;
            rest[2] = step % 6 * 0x500;
            rest[3] = step % 2 ? 0x7c0 : 0;
            rest[5] = step / 2 % 2 ? 92224 : 111936; /* the smallest and the largest exit helper of the builds */
            strcpy(gExitPath, step % 8 < 4 ? "hdd0:__system:pfs:/launcher/RIPTOPL.ELF" : "Browser");

            for (const char *disc : discs)
                run(disc, mode, true);
            for (const char *disc : others)
                run(disc, mode, false);
            modes_run++;
        }
    }
    printf("%d launches of each disc\n", modes_run);
    return 0;
}
'''

EDITIONS = {
    'without extras': [],
    'riptopl': ['-DPADEMU', '-DIGR_MENU'],
    'ra': ['-DPADEMU', '-DIGR_MENU', '-DRETROACHIEVEMENTS', '-DIGR_OVERLAY'],
}

sysexec = re.sub(r'^#include .*$', '', read('include/sysexec.h'), flags=re.M)
program = HARNESS
for key, text in {
    '@DEFINES@': defines,
    '@OVERLAY@': '\n'.join(re.findall(r'^#define IGROVL_(?:BASE|SIZE)\s+0x\w+', overlay, re.M)),
    '@MODULES@': '\n'.join('static u8 %s[ROOM] __attribute__((aligned(16)));\nstatic int size_%s;' % (m, m) for m in modules),
    '@TABLE@': ', '.join('{"%s", %s, &size_%s}' % (m, m, m) for m in modules),
    '@SYSEXEC@': sysexec,
    '@LOCATIONS@': cut(system, 'typedef struct\n{\n    const char *game;\n    void *addr;\n} modStorageSetting_t;', '\n}\n', 3),
    '@RESERVE@': function(system, 'static void *sysReserveIgrStack('),
    '@SEND@': send,
    '@STORAGE@': storage,
}.items():
    if not text:
        sys.exit('nothing found for %s' % key)
    program = program.replace(key, text)

KERNEL = r'''
#include <stdint.h>
typedef unsigned char u8;
typedef unsigned int u32;
typedef int s32;
static inline void LoadExecPS2(const char *, int, char **) {}
static inline int ExecPS2(void *, void *, int, char **) { return 0; }
template <typename... Args> static void leaveInThread1(Args...) {}
'''

failures = 0
with tempfile.TemporaryDirectory() as directory:
    path = Path(directory)
    (path / 'words.cpp').write_text(KERNEL + program, encoding='utf-8')
    for edition, flags in EDITIONS.items():
        # The addresses are the console's, so its casts from pointers to 32-bit numbers lose nothing here.
        subprocess.run(['g++', '-std=c++17', '-O1', '-fpermissive', '-w', *flags, '-I', str(ROOT), str(path / 'words.cpp'),
                        '-o', str(path / 'words')], check=True)
        done = subprocess.run([str(path / 'words')], stdout=subprocess.PIPE, text=True, timeout=120)
        print('%s: %s' % (edition, done.stdout.strip() or 'exit %d' % done.returncode))
        failures += done.returncode != 0

if failures:
    sys.exit('FAIL: launch data where a game expects empty memory')
print('low memory words: OK')
