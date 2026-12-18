/*
  Standalone internal-HDD IGR exit helper (igrexit.elf).

  Linked at 0x01E00000 (top of EE RAM) and copied there by the ModuleStorage trampoline
  emitted by igrhdd.cpp only when an IGR Path points to internal APA (hdd0:) or exFAT/FAT32
  (ata:/ata0:) HDD. Resets the IOP cleanly, decompresses the lazy IRX pack from ModuleStorage
  into scratch RAM at 0x01E40000, loads the HDD stack, loads the target ELF via fileXio into
  0x00100000..0x01DF0000, resets the IOP cleanly, and jumps into the target ELF.
*/

#include <kernel.h>
#include <iopcontrol.h>
#include <iopheap.h>
#include <loadfile.h>
#include <ps2sdkapi.h>
#include <sifrpc.h>
#include <sbv_patches.h>
#include <fileXio_rpc.h>
#include <fileio.h>
#include <hdd-ioctl.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>

#include "igrexit.h"
#include "igrexit_path.h"
#include "opl-hdd-ioctl.h"

/* Minimal libcglue/fileXio hooks to keep newlib stdio out of this helper (mirrors elfldr/loader.c). */
void _libcglue_init(void) {}
void _libcglue_deinit(void) {}
void _libcglue_args_parse(int argc, char **argv)
{
    (void)argc;
    (void)argv;
}
void _libcglue_timezone_update(void) {}
void _libcglue_rtc_update(void) {}
void _ps2sdk_fileXio_init(void) {}
void _ps2sdk_fileXio_deinit(void) {}
void _ps2sdk_fileXio_set_block_size(int size)
{
    (void)size;
}

#define LINKER_ONLY __attribute__((noinline, section(".discard.linker_only")))
LINKER_ONLY int printf(const char *format, ...)
{
    __asm__ __volatile__("");
    (void)format;
    return 0;
}
LINKER_ONLY int snprintf(char *str, size_t size, const char *format, ...)
{
    __asm__ __volatile__("");
    (void)str;
    (void)size;
    (void)format;
    return 0;
}
LINKER_ONLY int puts(const char *s)
{
    __asm__ __volatile__("");
    (void)s;
    return 0;
}
LINKER_ONLY int open(const char *path, int flags, ...)
{
    __asm__ __volatile__("");
    (void)path;
    (void)flags;
    return -1;
}
LINKER_ONLY int close(int fd)
{
    __asm__ __volatile__("");
    (void)fd;
    return -1;
}
LINKER_ONLY off_t lseek(int fd, off_t offset, int whence)
{
    __asm__ __volatile__("");
    (void)fd;
    (void)offset;
    (void)whence;
    return -1;
}

DISABLE_PATCHED_FUNCTIONS();
DISABLE_EXTRA_TIMERS_FUNCTIONS();
PS2_DISABLE_AUTOSTART_PTHREAD();

#define ELF_MAGIC            0x464c457fu
#define ELF_PT_LOAD          1u
#define ELF_PT_MIPS_REGINFO  0x70000000u
#define ELF_SHT_MIPS_REGINFO 0x70000006u
#define TARGET_MEM_START     0x00100000u
#define TARGET_MEM_END       IGREXIT_HANDOFF_ADDR
#define IGREXIT_GS_BGCOLOUR  (*(volatile u32 *)0x120000E0)

typedef struct
{
    u32 ri_gprmask;
    u32 ri_cprmask[4];
    s32 ri_gp_value;
} elf_reginfo_t;

typedef struct
{
    u32 name;
    u32 type;
    u32 flags;
    u32 addr;
    u32 offset;
    u32 size;
    u32 link;
    u32 info;
    u32 addralign;
    u32 entsize;
} elf_sheader_t;

typedef struct
{
    u8 ident[16];
    u16 type;
    u16 machine;
    u32 version;
    u32 entry;
    u32 phoff;
    u32 shoff;
    u32 flags;
    u16 ehsize;
    u16 phentsize;
    u16 phnum;
    u16 shentsize;
    u16 shnum;
    u16 shstrndx;
} elf_header_t;

typedef struct
{
    u32 type;
    u32 offset;
    void *vaddr;
    u32 paddr;
    u32 filesz;
    u32 memsz;
    u32 flags;
    u32 align;
} elf_pheader_t;

static void wipeTargetMem(void)
{
    u32 addr;
    for (addr = TARGET_MEM_START; addr < TARGET_MEM_END; addr += 64u) {
        __asm__ __volatile__(
            "\tsq $0, 0(%0) \n"
            "\tsq $0, 16(%0) \n"
            "\tsq $0, 32(%0) \n"
            "\tsq $0, 48(%0) \n" ::"r"(addr));
    }
}

static int readAll(int fd, void *buf, u32 size)
{
    u8 *p = (u8 *)buf;
    while (size > 0u) {
        int chunk = (size > 0x10000u) ? 0x10000 : (int)size;
        int got = fileXioRead(fd, p, chunk);
        if (got <= 0)
            return -1;
        p += (u32)got;
        size -= (u32)got;
    }
    return 0;
}

static int loadElfViaFileXio(const char *path, u32 *entry, u32 *gp)
{
    elf_header_t eh;
    elf_pheader_t ph;
    int fd, i, loaded = 0, entryInLoad = 0;

    *entry = 0;
    *gp = 0;

    fd = fileXioOpen(path, FIO_O_RDONLY);
    if (fd < 0)
        return -1;

    if (readAll(fd, &eh, sizeof(eh)) != 0 || _lw((u32)&eh.ident) != ELF_MAGIC ||
        eh.phnum == 0 || eh.phentsize != sizeof(elf_pheader_t)) {
        fileXioClose(fd);
        return -1;
    }

    for (i = 0; i < eh.phnum; i++) {
        if (fileXioLseek(fd, (int)(eh.phoff + (u32)i * sizeof(elf_pheader_t)), SEEK_SET) < 0 ||
            readAll(fd, &ph, sizeof(ph)) != 0) {
            fileXioClose(fd);
            return -1;
        }
        if (ph.type == ELF_PT_MIPS_REGINFO && ph.filesz >= sizeof(elf_reginfo_t)) {
            elf_reginfo_t reginfo;
            if (fileXioLseek(fd, (int)ph.offset, SEEK_SET) >= 0 &&
                readAll(fd, &reginfo, sizeof(reginfo)) == 0) {
                *gp = (u32)reginfo.ri_gp_value;
            }
            continue;
        }
        if (ph.type != ELF_PT_LOAD || ph.memsz == 0u)
            continue;
        if (ph.filesz > ph.memsz || (u32)ph.vaddr < TARGET_MEM_START ||
            ph.memsz > (TARGET_MEM_END - TARGET_MEM_START) ||
            (u32)ph.vaddr > (TARGET_MEM_END - ph.memsz)) {
            fileXioClose(fd);
            return -1;
        }
        if (ph.filesz > 0u) {
            if (fileXioLseek(fd, (int)ph.offset, SEEK_SET) < 0 ||
                readAll(fd, ph.vaddr, ph.filesz) != 0) {
                fileXioClose(fd);
                return -1;
            }
        }
        if (ph.memsz > ph.filesz)
            memset((u8 *)ph.vaddr + ph.filesz, 0, ph.memsz - ph.filesz);
        if (ph.filesz >= 4u && eh.entry >= (u32)ph.vaddr && (eh.entry - (u32)ph.vaddr) <= (ph.filesz - 4u))
            entryInLoad = 1;
        loaded++;
    }

    if (*gp == 0u && eh.shoff != 0u && eh.shnum != 0 && eh.shentsize == sizeof(elf_sheader_t)) {
        for (i = 0; i < eh.shnum; i++) {
            elf_sheader_t sh;
            if (fileXioLseek(fd, (int)(eh.shoff + (u32)i * sizeof(elf_sheader_t)), SEEK_SET) < 0 ||
                readAll(fd, &sh, sizeof(sh)) != 0)
                break;
            if (sh.type == ELF_SHT_MIPS_REGINFO && sh.size >= sizeof(elf_reginfo_t)) {
                elf_reginfo_t reginfo;
                if (fileXioLseek(fd, (int)sh.offset, SEEK_SET) >= 0 &&
                    readAll(fd, &reginfo, sizeof(reginfo)) == 0) {
                    *gp = (u32)reginfo.ri_gp_value;
                }
                break;
            }
        }
    }

    fileXioClose(fd);
    if (!loaded || !entryInLoad || eh.entry < TARGET_MEM_START || eh.entry >= TARGET_MEM_END || (eh.entry & 3u) != 0u)
        return -1;
    *entry = eh.entry;
    return 0;
}

static void igrWaitMs(u32 ms)
{
    while (ms-- > 0u) {
        u32 start, now;
        __asm__ __volatile__("mfc0 %0, $9"
                             : "=r"(start));
        do {
            __asm__ __volatile__("mfc0 %0, $9"
                                 : "=r"(now));
        } while ((u32)(now - start) < 294912u);
    }
}

static void resetIopToRom(void)
{
    while (!SifIopReset("", 0))
        ;
    while (!SifIopSync())
        ;
}

static int execIrx(u8 *buf, u32 size, u32 arglen, const char *args)
{
    int modret = 0;
    int id = SifExecModuleBuffer(buf, size, arglen, args, &modret);
    if (id < 0 || modret != 0)
        return -1;
    return 0;
}

static int buildPrefixedPath(char *out, size_t outSize, const char *prefix, const char *relPath)
{
    size_t pLen = strlen(prefix);
    size_t rLen = strlen(relPath);
    if (pLen + rLen + 1 > outSize)
        return -1;
    memcpy(out, prefix, pLen);
    memcpy(out + pLen, relPath, rLen);
    out[pLen + rLen] = '\0';
    return 0;
}

static void failAndExit(u32 enableDebug, int sifStarted)
{
    if (enableDebug) {
        IGREXIT_GS_BGCOLOUR = 0x0000FFu;
        igrWaitMs(500u);
    }
    if (sifStarted) {
        SifLoadFileExit();
        SifExitIopHeap();
        resetIopToRom();
        SifExitRpc();
    }
    Exit(0);
}

int main(void)
{
    const igrexit_handoff_t *ho = (const igrexit_handoff_t *)IGREXIT_HANDOFF_ADDR;
    const igrexit_hdr_t *h;
    u8 *scratch = (u8 *)IGREXIT_IRX_SCRATCH;
    u8 *irxPtrs[IGREXIT_MAX_IRX];
    u32 i, sum = 0, entry = 0, gp = 0;
    int mode = IGR_HDD_MODE_NONE;
    char exitPath[IGREXIT_PATH_MAX], part[48], relPath[IGREXIT_PATH_MAX], canonical[IGREXIT_PATH_MAX], loadPath[IGREXIT_PATH_MAX + 16];
    u32 enableDebug = 0;
    int ok = 0;

    if (ho->hdrAddr < 0x00097000u || ho->hdrAddr >= 0x000D0000u ||
        (ho->hdrAddr & 3u) != 0u || (0x000D0000u - ho->hdrAddr) < (u32)sizeof(igrexit_hdr_t))
        failAndExit(0, 0);

    h = (const igrexit_hdr_t *)ho->hdrAddr;
    if (h->magic != IGREXIT_MAGIC || h->version != IGREXIT_VERSION ||
        h->irxCount == 0u || h->irxCount > IGREXIT_MAX_IRX ||
        h->irxRawSize == 0u || h->irxRawSize > IGREXIT_IRX_SCRATCH_MAX ||
        h->irxCompSize == 0u)
        failAndExit(0, 0);

    {
        u32 avail = 0x000D0000u - ho->hdrAddr - (u32)sizeof(igrexit_hdr_t);
        if (h->elfFilesz > avail || h->irxCompSize > avail - h->elfFilesz)
            failAndExit(0, 0);
    }

    enableDebug = h->enableDebug;
    {
        size_t n = 0;
        while (n + 1 < sizeof(exitPath) && h->exitPath[n] != '\0') {
            exitPath[n] = h->exitPath[n];
            n++;
        }
        exitPath[n] = '\0';
    }

    for (i = 0; i < h->irxCount; i++) {
        u32 padded;
        if (h->irxSizes[i] == 0u || h->irxSizes[i] > IGREXIT_IRX_SCRATCH_MAX)
            failAndExit(enableDebug, 0);
        padded = (h->irxSizes[i] + (IGREXIT_IRX_ALIGN - 1u)) & ~(IGREXIT_IRX_ALIGN - 1u);
        if (padded > h->irxRawSize || sum > h->irxRawSize - padded)
            failAndExit(enableDebug, 0);
        irxPtrs[i] = scratch + sum;
        sum += padded;
    }
    if (sum != h->irxRawSize)
        failAndExit(enableDebug, 0);

    if (igrParseHddPath(exitPath, &mode, part, (int)sizeof(part),
                        relPath, (int)sizeof(relPath),
                        canonical, (int)sizeof(canonical)) != 0 ||
        (u32)mode != h->mode)
        failAndExit(enableDebug, 0);

    if (igrLz4Decompress((const u8 *)(h + 1) + h->elfFilesz, (int)h->irxCompSize,
                         scratch, (int)h->irxRawSize) != (int)h->irxRawSize)
        failAndExit(enableDebug, 0);

    FlushCache(0);

    SifInitRpc(0);
    resetIopToRom();
    SifInitRpc(0);
    SifLoadFileInit();
    SifInitIopHeap();
    sbv_patch_enable_lmb();

    if (mode == IGR_HDD_MODE_APA) {
        /* APA stack: 0=iomanx, 1=filexio, 2=ps2dev9, 3=bdm, 4=ps2atad, 5=xhdd, 6=ps2hdd, 7=ps2fs */
        static char hddarg[] = "-o\0"
                               "2\0"
                               "-n\0"
                               "8";
        static char pfsarg[] = "-m\0"
                               "1\0"
                               "-o\0"
                               "2\0"
                               "-n\0"
                               "8";
        static u8 sectorData[1024] __attribute__((aligned(64)));
        int attempt, diskSafe = 0, mounted = 0;

        if (h->irxCount != 8u)
            failAndExit(enableDebug, 1);

        if (execIrx(irxPtrs[0], h->irxSizes[0], 0, NULL) < 0 ||
            execIrx(irxPtrs[1], h->irxSizes[1], 0, NULL) < 0 ||
            execIrx(irxPtrs[2], h->irxSizes[2], 0, NULL) < 0 ||
            execIrx(irxPtrs[3], h->irxSizes[3], 0, NULL) < 0 ||
            execIrx(irxPtrs[4], h->irxSizes[4], 0, NULL) < 0 ||
            execIrx(irxPtrs[5], h->irxSizes[5], 0, NULL) < 0)
            failAndExit(enableDebug, 1);

        if (fileXioInit() < 0)
            failAndExit(enableDebug, 1);

        /* Match hddsupport.cpp / NHDDL settle before probing xhdd0: / loading ps2hdd. */
        igrWaitMs(1000u);

        /* Safeguard: verify LBA 0-1 hold a valid non-GPT APA header before starting ps2hdd
           (ps2hdd startup writes APA journal metadata at LBA 8, which corrupts GPT media). */
        for (attempt = 0; attempt < 8; attempt++) {
            if (fileXioDevctl("xhdd0:", ATA_DEVCTL_READ_PARTITION_SECTOR, NULL, 0,
                              sectorData, sizeof(sectorData)) >= 0) {
                diskSafe = igrIsSafeApaDisk(sectorData);
                break;
            }
            igrWaitMs(250u);
        }
        if (!diskSafe) {
            fileXioExit();
            failAndExit(enableDebug, 1);
        }

        if (execIrx(irxPtrs[6], h->irxSizes[6], sizeof(hddarg), hddarg) < 0 ||
            execIrx(irxPtrs[7], h->irxSizes[7], sizeof(pfsarg), pfsarg) < 0) {
            fileXioExit();
            failAndExit(enableDebug, 1);
        }

        for (attempt = 0; attempt < 12; attempt++) {
            if (fileXioMount("pfs0:", part, FIO_MT_RDONLY) >= 0) {
                mounted = 1;
                break;
            }
            igrWaitMs(250u);
        }

        if (mounted && buildPrefixedPath(loadPath, sizeof(loadPath), "pfs0:", relPath) == 0) {
            wipeTargetMem();
            FlushCache(0);
            if (loadElfViaFileXio(loadPath, &entry, &gp) == 0)
                ok = 1;
        }

        if (mounted) {
            fileXioDevctl("pfs:", PDIOC_CLOSEALL, NULL, 0, NULL, 0);
            fileXioSync("pfs0:", FXIO_WAIT);
            fileXioUmount("pfs0:");
        }
        fileXioExit();
    } else if (mode == IGR_HDD_MODE_ATA) {
        /* ATA exFAT/FAT32 stack: 0=iomanx, 1=filexio, 2=ps2dev9, 3=bdm, 4=bdmfs_fatfs, 5=ps2atad, 6=xhdd */
        int attempt, found = 0, ataReady = 0;

        if (h->irxCount != 7u)
            failAndExit(enableDebug, 1);

        if (execIrx(irxPtrs[0], h->irxSizes[0], 0, NULL) < 0 ||
            execIrx(irxPtrs[1], h->irxSizes[1], 0, NULL) < 0 ||
            execIrx(irxPtrs[2], h->irxSizes[2], 0, NULL) < 0 ||
            execIrx(irxPtrs[3], h->irxSizes[3], 0, NULL) < 0 ||
            execIrx(irxPtrs[4], h->irxSizes[4], 0, NULL) < 0 ||
            execIrx(irxPtrs[5], h->irxSizes[5], 0, NULL) < 0 ||
            execIrx(irxPtrs[6], h->irxSizes[6], 0, NULL) < 0)
            failAndExit(enableDebug, 1);

        if (fileXioInit() < 0)
            failAndExit(enableDebug, 1);

        for (attempt = 0; attempt < 20 && !found; attempt++) {
            int fd = fileXioOpen(canonical, FIO_O_RDONLY);
            if (fd >= 0) {
                fileXioClose(fd);
                found = 1;
                break;
            }
            if (!ataReady &&
                fileXioDevctl("xhdd0:", ATA_DEVCTL_IS_48BIT, NULL, 0, NULL, 0) >= 0)
                ataReady = 1;
            igrWaitMs(250u);
        }

        if (found) {
            wipeTargetMem();
            FlushCache(0);
            if (loadElfViaFileXio(canonical, &entry, &gp) == 0)
                ok = 1;
        }
        fileXioExit();
    }

    if (!ok || entry == 0u)
        failAndExit(enableDebug, 1);

    SifLoadFileExit();
    SifExitIopHeap();
    resetIopToRom();
    SifExitRpc();

    FlushCache(0);
    FlushCache(2);

    {
        char *argv[2];
        argv[0] = canonical;
        argv[1] = NULL;
        ExecPS2((void *)entry, (void *)gp, 1, argv);
    }

    Exit(0);
    return 0;
}
