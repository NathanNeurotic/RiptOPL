"""Host unit and contract tests for lazy internal-HDD IGR exit support."""

from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[2]


def find_cxx():
    for name in ("g++", "clang++", "c++"):
        path = shutil.which(name)
        if path:
            return path
    raise RuntimeError("No host C++ compiler found on PATH")


def check_static_contracts():
    padhook = (ROOT / "ee_core/src/padhook.c").read_text(encoding="utf-8")
    igrexit = (ROOT / "igrexit/loader.c").read_text(encoding="utf-8")
    system = (ROOT / "src/platform/system.cpp").read_text(encoding="utf-8")
    supportbase = (ROOT / "src/sources/supportbase.cpp").read_text(encoding="utf-8")
    base_yml = (ROOT / "lng/tmpl/_base.yml").read_text(encoding="utf-8")

    exit_fn = padhook[padhook.index("static void IGR_Leave("):padhook.index("void IGR_Exit(")]
    assert "ExecPS2(config->igrExitEntry ? config->igrExitEntry : IGR_ExitElfEntry, &_gp, 0, NULL);" in exit_fn, (
        "IGR_Leave must jump to config->igrExitEntry when set, else IGR_ExitElfEntry"
    )
    assert "wipeTargetMem();" in igrexit, "igrexit/loader.c must wipe target user RAM before loading the target ELF"

    assert "DDIOC_OFF" not in igrexit, "igrexit/loader.c must never call DDIOC_OFF (3rd-party HDD adapters)"
    assert "TARGET_MEM_END       IGREXIT_HANDOFF_ADDR" in igrexit, (
        "igrexit/loader.c must bound loaded target ELF segments below IGREXIT_HANDOFF_ADDR"
    )
    assert 'static char pfsarg[] = "-m\\0"' in igrexit, (
        "igrexit/loader.c pfsarg must have no leading empty NUL string"
    )
    assert "/* APA stack: 0=iomanx, 1=filexio, 2=ps2dev9, 3=bdm, 4=ps2atad, 5=xhdd, 6=ps2hdd, 7=ps2fs */" in igrexit
    assert "IGREXIT_IRX_ALIGN" in igrexit, "igrexit/loader.c must derive 64-byte aligned IRX pointers for SIF DMA"

    main_body = igrexit[igrexit.index("int main(void)"):]
    reset_pos = main_body.index("resetIopToRom();")
    lmb_pos = main_body.index("sbv_patch_enable_lmb();")
    first_irx = main_body.index("execIrx(")
    assert reset_pos < lmb_pos < first_irx, (
        "igrexit/loader.c must reset IOP to ROM, then apply sbv_patch_enable_lmb(), before loading any IRX"
    )
    assert "if (!loaded || !entryInLoad ||" in igrexit, (
        "igrexit/loader.c must require target ELF entry inside a file-backed PT_LOAD segment"
    )
    apa_body = main_body[main_body.index("mode == IGR_HDD_MODE_APA"):main_body.index("mode == IGR_HDD_MODE_ATA")]
    ps2hdd_load = apa_body.index("execIrx(irxPtrs[6]")
    assert apa_body.index("ATA_DEVCTL_READ_PARTITION_SECTOR") < ps2hdd_load, (
        "igrexit/loader.c must read LBA 0-1 via xhdd0: before loading ps2hdd"
    )
    assert apa_body.index("igrIsSafeApaDisk(") < ps2hdd_load, (
        "igrexit/loader.c must validate non-GPT APA header before loading ps2hdd"
    )
    assert "ATA_DEVCTL_IS_48BIT" in main_body and '"xhdd0:"' in main_body, (
        "igrexit/loader.c ATA mode must probe xhdd0: with ATA_DEVCTL_IS_48BIT"
    )
    ata_body = main_body[main_body.index("mode == IGR_HDD_MODE_ATA"):]
    assert "if (h->irxCount != 7u)" in ata_body, (
        "igrexit/loader.c ATA mode must always require the 7-IRX stack with xhdd"
    )
    assert '"mass1:"' not in main_body and '"mass2:"' not in main_body and '"mass3:"' not in main_body, (
        "igrexit/loader.c ATA mode must open ata0: directly and never scan other massN: volumes"
    )

    assert igrexit.index("SifExitRpc();") < igrexit.index("Exit(0);"), (
        "igrexit/loader.c must call SifExitRpc() on failure before Exit(0)"
    )
    exec_pos = igrexit.index("ExecPS2((void *)entry")
    assert igrexit.rindex("SifExitRpc();", 0, exec_pos) > igrexit.rindex("resetIopToRom();", 0, exec_pos), (
        "igrexit/loader.c must call SifExitRpc() after resetIopToRom() and before ExecPS2()"
    )

    assert "if (id < 0 || modret != 0)" in igrexit, "igrexit/loader.c execIrx must reject MODULE_NO_RESIDENT_END"
    assert "igrClassifyHddPath(gExitPath) != IGR_HDD_MODE_NONE" in system
    assert "config->igrExitEntry = igrExitEntry;" in system
    assert "sbHddPathAlreadyWarned" in supportbase and "sbRememberWarnedHddPath" in supportbase
    missing_block = base_yml[base_yml.index("label: IGR_HDD_DRIVERS_MISSING"):]
    assert "ata0:/" not in missing_block, (
        "IGR_HDD_DRIVERS_MISSING must not suggest ata0:/ since modular Lite builds can omit ATA drivers too"
    )

    sys.path.insert(0, str(ROOT / "tools"))
    try:
        import lite_devices as lite
    finally:
        sys.path.pop(0)
    assert "igrexit" in lite.DEVICES["hdd"]["keep"], "igrexit must be classified as an HDD-only module in lite_devices.py"
    embed = ["igrexit", "xhdd", "ps2hdd_osd", "fs-osd", "dev9", "ata_bd"]
    for keep_dev in ("hdd", "H", "NHXISM"):
        assert "igrexit" not in lite.dropped(embed, keep_dev), f"igrexit must be kept in Lite {keep_dev}"
    for drop_dev in ("usb", "mmce", "CORE", "N", "M"):
        assert "igrexit" in lite.dropped(embed, drop_dev), f"igrexit must be dropped from non-HDD Lite {drop_dev}"


HARNESS = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;
#define _TAMTYPES_H_

#include "include/igrexit.h"
#include "include/igrexit_path.h"
#include "include/igrhdd.h"

/* Mock embedded IRXs (deliberately non-16-byte-aligned sizes) and helper ELF. */
extern "C" {
unsigned char iomanx_irx[4091];
int size_iomanx_irx = sizeof(iomanx_irx);
unsigned char filexio_irx[3075];
int size_filexio_irx = sizeof(filexio_irx);
unsigned char ps2dev9_irx[5117];
int size_ps2dev9_irx = sizeof(ps2dev9_irx);
unsigned char bdm_irx[6141];
int size_bdm_irx = sizeof(bdm_irx);
unsigned char ps2atad_irx[5119];
int size_ps2atad_irx = sizeof(ps2atad_irx);
unsigned char ps2hdd_irx[10237];
int size_ps2hdd_irx = sizeof(ps2hdd_irx);
unsigned char ps2fs_irx[16381];
int size_ps2fs_irx = sizeof(ps2fs_irx);
unsigned char bdmfs_fatfs_irx[12283];
int size_bdmfs_fatfs_irx = sizeof(bdmfs_fatfs_irx);
unsigned char xhdd_irx[2595];
int size_xhdd_irx = sizeof(xhdd_irx);
}

unsigned char igrexit_irx[4096];
unsigned int size_igrexit_irx = sizeof(igrexit_irx);

/* Redirect extern_irx.h array names to our contiguous byte buffers via include shim. */
static void initMockIrx(unsigned char *buf, size_t len, unsigned char seed)
{
    for (size_t i = 0; i < len; i++) {
        buf[i] = (i % 16 < 10) ? (unsigned char)(seed + (i & 3)) : (unsigned char)((i * 37u + seed) & 0xFFu);
    }
}

static void initMockIgrexitElf(void)
{
    memset(igrexit_irx, 0, sizeof(igrexit_irx));
    /* Minimal valid 32-bit MIPS ELF with one PT_LOAD at IGREXIT_BASE. */
    struct {
        u8 ident[16];
        u16 type, machine;
        u32 version, entry, phoff, shoff, flags;
        u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
    } eh = {};
    struct {
        u32 type, offset, vaddr, paddr, filesz, memsz, flags, align;
    } ph = {};

    eh.ident[0] = 0x7f; eh.ident[1] = 'E'; eh.ident[2] = 'L'; eh.ident[3] = 'F';
    eh.entry = IGREXIT_BASE + 0x40u;
    eh.phoff = 0x40u;
    eh.phentsize = sizeof(ph);
    eh.phnum = 1;

    ph.type = 1u;
    ph.offset = 0x80u;
    ph.vaddr = IGREXIT_BASE;
    ph.paddr = IGREXIT_BASE;
    ph.filesz = 2048u;
    ph.memsz = 4096u;

    memcpy(igrexit_irx, &eh, sizeof(eh));
    memcpy(igrexit_irx + eh.phoff, &ph, sizeof(ph));
    initMockIrx(igrexit_irx + ph.offset, ph.filesz, 0xA5);
}

static void testPathParser(void)
{
    int mode = -1;
    char part[64], rel[256], canon[256];

    /* Non-HDD paths */
    assert(igrClassifyHddPath(NULL) == IGR_HDD_MODE_NONE);
    assert(igrClassifyHddPath("") == IGR_HDD_MODE_NONE);
    assert(igrClassifyHddPath("Browser") == IGR_HDD_MODE_NONE);
    assert(igrClassifyHddPath("mc0:/APP_RIPTOPL/RIPTOPL.ELF") == IGR_HDD_MODE_NONE);
    assert(igrClassifyHddPath("mass:/OPL/RIPTOPL.ELF") == IGR_HDD_MODE_NONE);
    assert(igrParseHddPath("mc0:/BOOT/BOOT.ELF", &mode, part, sizeof(part), rel, sizeof(rel), canon, sizeof(canon)) == 1);
    assert(mode == IGR_HDD_MODE_NONE);

    /* Valid APA forms */
    assert(igrParseHddPath("hdd0:__system:pfs:/launcher/RIPTOPL.ELF", &mode, part, sizeof(part), rel, sizeof(rel), canon, sizeof(canon)) == 0);
    assert(mode == IGR_HDD_MODE_APA);
    assert(strcmp(part, "hdd0:__system") == 0);
    assert(strcmp(rel, "/launcher/RIPTOPL.ELF") == 0);
    assert(strcmp(canon, "hdd0:__system:pfs:/launcher/RIPTOPL.ELF") == 0);

    assert(igrParseHddPath("HDD0:+OPL:PFS:APPS/RIPTOPL.ELF", &mode, part, sizeof(part), rel, sizeof(rel), canon, sizeof(canon)) == 0);
    assert(mode == IGR_HDD_MODE_APA);
    assert(strcmp(part, "hdd0:+OPL") == 0);
    assert(strcmp(rel, "/APPS/RIPTOPL.ELF") == 0);
    assert(strcmp(canon, "hdd0:+OPL:pfs:/APPS/RIPTOPL.ELF") == 0);

    assert(igrParseHddPath("hdd0:__sysconf:pfs0:/FMCB/BOOT.ELF", &mode, part, sizeof(part), rel, sizeof(rel), canon, sizeof(canon)) == 0);
    assert(strcmp(part, "hdd0:__sysconf") == 0);
    assert(strcmp(rel, "/FMCB/BOOT.ELF") == 0);
    assert(strcmp(canon, "hdd0:__sysconf:pfs:/FMCB/BOOT.ELF") == 0);

    assert(igrParseHddPath("hdd0:/__system/launcher/RIPTOPL.ELF", &mode, part, sizeof(part), rel, sizeof(rel), canon, sizeof(canon)) == 0);
    assert(strcmp(part, "hdd0:__system") == 0);
    assert(strcmp(rel, "/launcher/RIPTOPL.ELF") == 0);
    assert(strcmp(canon, "hdd0:__system:pfs:/launcher/RIPTOPL.ELF") == 0);

    assert(igrParseHddPath("hdd0:__system:pfs:\\launcher\\RIPTOPL.ELF", &mode, part, sizeof(part), rel, sizeof(rel), canon, sizeof(canon)) == 0);
    assert(strcmp(canon, "hdd0:__system:pfs:/launcher/RIPTOPL.ELF") == 0);

    /* Valid ATA forms */
    assert(igrParseHddPath("ata0:/APPS/APP_RIPTOPL/RIPTOPL.ELF", &mode, part, sizeof(part), rel, sizeof(rel), canon, sizeof(canon)) == 0);
    assert(mode == IGR_HDD_MODE_ATA);
    assert(part[0] == '\0');
    assert(strcmp(rel, "/APPS/APP_RIPTOPL/RIPTOPL.ELF") == 0);
    assert(strcmp(canon, "ata0:/APPS/APP_RIPTOPL/RIPTOPL.ELF") == 0);

    assert(igrParseHddPath("ATA:APPS\\RIPTOPL.ELF", &mode, part, sizeof(part), rel, sizeof(rel), canon, sizeof(canon)) == 0);
    assert(mode == IGR_HDD_MODE_ATA);
    assert(strcmp(rel, "/APPS/RIPTOPL.ELF") == 0);
    assert(strcmp(canon, "ata0:/APPS/RIPTOPL.ELF") == 0);

    /* Malformed HDD paths */
    assert(igrParseHddPath("hdd0:", &mode, part, sizeof(part), rel, sizeof(rel), canon, sizeof(canon)) == -1);
    assert(igrParseHddPath("hdd0:__system", &mode, part, sizeof(part), rel, sizeof(rel), canon, sizeof(canon)) == -1);
    assert(igrParseHddPath("hdd0::pfs:/a.elf", &mode, part, sizeof(part), rel, sizeof(rel), canon, sizeof(canon)) == -1);
    assert(igrParseHddPath("hdd0:__system:pfs:/", &mode, part, sizeof(part), rel, sizeof(rel), canon, sizeof(canon)) == -1);
    assert(igrParseHddPath("hdd0:__system:pfs:/dir/", &mode, part, sizeof(part), rel, sizeof(rel), canon, sizeof(canon)) == -1);
    assert(igrParseHddPath("hdd0:__system:bad:/a.elf", &mode, part, sizeof(part), rel, sizeof(rel), canon, sizeof(canon)) == -1);
    assert(igrParseHddPath("ata0:", &mode, part, sizeof(part), rel, sizeof(rel), canon, sizeof(canon)) == -1);
    assert(igrParseHddPath("ata0:/", &mode, part, sizeof(part), rel, sizeof(rel), canon, sizeof(canon)) == -1);
    assert(igrParseHddPath("ata0:/APPS/", &mode, part, sizeof(part), rel, sizeof(rel), canon, sizeof(canon)) == -1);

    /* Canonical path length boundary (must be enforced even when canonicalOut == NULL) */
    {
        char ataOk[256], ataTooLong[256];
        memcpy(ataOk, "ata:/", 5);
        memset(ataOk + 5, 'a', 249);
        ataOk[5 + 249] = '\0'; /* canonical "ata0:/" + 249 = 255 + NUL = 256 */
        assert(igrParseHddPath(ataOk, &mode, NULL, 0, NULL, 0, NULL, 0) == 0);
        assert(igrParseHddPath(ataOk, &mode, part, sizeof(part), rel, sizeof(rel), canon, sizeof(canon)) == 0);
        assert(strlen(canon) == 255);

        memcpy(ataTooLong, "ata:/", 5);
        memset(ataTooLong + 5, 'a', 250);
        ataTooLong[5 + 250] = '\0'; /* canonical "ata0:/" + 250 = 256 + NUL = 257 > 256 */
        assert(igrParseHddPath(ataTooLong, &mode, NULL, 0, NULL, 0, NULL, 0) == -1);
        assert(igrParseHddPath(ataTooLong, &mode, part, sizeof(part), rel, sizeof(rel), canon, sizeof(canon)) == -1);

        char apaOk[256], apaTooLong[256];
        /* "hdd0:/__system/" -> canonical "hdd0:__system:pfs:/" (19 bytes); +236 = 255, +237 = 256 (overflow) */
        memcpy(apaOk, "hdd0:/__system/", 15);
        memset(apaOk + 15, 'b', 236);
        apaOk[15 + 236] = '\0';
        assert(igrParseHddPath(apaOk, &mode, NULL, 0, NULL, 0, NULL, 0) == 0);
        assert(igrParseHddPath(apaOk, &mode, part, sizeof(part), rel, sizeof(rel), canon, sizeof(canon)) == 0);
        assert(strlen(canon) == 255);

        memcpy(apaTooLong, "hdd0:/__system/", 15);
        memset(apaTooLong + 15, 'b', 237);
        apaTooLong[15 + 237] = '\0';
        assert(igrParseHddPath(apaTooLong, &mode, NULL, 0, NULL, 0, NULL, 0) == -1);
        assert(igrParseHddPath(apaTooLong, &mode, part, sizeof(part), rel, sizeof(rel), canon, sizeof(canon)) == -1);
    }
}

static void writeLe32(u8 *dst, u32 v)
{
    dst[0] = (u8)(v & 0xFFu);
    dst[1] = (u8)((v >> 8) & 0xFFu);
    dst[2] = (u8)((v >> 16) & 0xFFu);
    dst[3] = (u8)((v >> 24) & 0xFFu);
}

static void sealApa(u8 *sec, int words)
{
    u32 sum = 0;
    for (int i = 1; i < words; i++)
        sum += igrReadLe32(sec + (size_t)i * 4u);
    writeLe32(sec, sum);
}

static void testApaDiskSafeguard(void)
{
    u8 sec[1024];

    assert(igrIsSafeApaDisk(NULL) == 0);

    /* Zeroed / unrecognized disk -> refused */
    memset(sec, 0, sizeof(sec));
    assert(igrIsSafeApaDisk(sec) == 0);

    /* Pure MBR -> refused */
    memset(sec, 0, sizeof(sec));
    sec[0x1FE] = 0x55;
    sec[0x1FF] = 0xAA;
    assert(igrIsSafeApaDisk(sec) == 0);

    /* Pure GPT -> refused */
    memcpy(sec + 0x200, "EFI PART", 8);
    assert(igrIsSafeApaDisk(sec) == 0);

    /* Valid 255-word non-GPT APA header -> accepted */
    memset(sec, 0, sizeof(sec));
    memcpy(sec + 4, "APA", 3);
    memcpy(sec + 16, "__mbr", 5);
    sec[0x240] = 0x42;
    sealApa(sec, 256);
    assert(igrIsSafeApaDisk(sec) == 1);

    /* Valid 127-word APA header with residual 0x55AA (no EFI PART) -> accepted */
    memset(sec, 0, sizeof(sec));
    memcpy(sec + 4, "APA", 3);
    sec[0x1FE] = 0x55;
    sec[0x1FF] = 0xAA;
    sealApa(sec, 128);
    assert(igrIsSafeApaDisk(sec) == 1);

    /* GPT/APA hybrid (valid APA at LBA 0 + EFI PART at LBA 1) -> refused */
    memcpy(sec + 0x200, "EFI PART", 8);
    assert(igrIsSafeApaDisk(sec) == 0);

    /* Corrupt APA checksum -> refused */
    memset(sec + 0x200, 0, 8);
    sec[0x20] ^= 0xFF;
    assert(igrIsSafeApaDisk(sec) == 0);
}

static void testLz4RoundTrip(void)
{
    static u8 raw[65536];
    static u8 comp[70000];
    static u8 out[65536];

    /* 1. Zero-filled buffer */
    memset(raw, 0, sizeof(raw));
    int c = igrLz4Compress(raw, sizeof(raw), comp, sizeof(comp));
    assert(c > 0 && c < 1024);
    assert(igrLz4Decompress(comp, c, out, sizeof(out)) == (int)sizeof(raw));
    assert(memcmp(raw, out, sizeof(raw)) == 0);

    /* 2. Repetitive / code-like pattern */
    initMockIrx(raw, sizeof(raw), 0x11);
    c = igrLz4Compress(raw, sizeof(raw), comp, sizeof(comp));
    assert(c > 0 && c < (int)sizeof(raw));
    assert(igrLz4Decompress(comp, c, out, sizeof(out)) == (int)sizeof(raw));
    assert(memcmp(raw, out, sizeof(raw)) == 0);

    /* 3. Incompressible pseudo-random buffer */
    u32 x = 0x12345678u;
    for (size_t i = 0; i < 4096; i++) {
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        raw[i] = (u8)(x & 0xFFu);
    }
    c = igrLz4Compress(raw, 4096, comp, sizeof(comp));
    assert(c > 0);
    assert(igrLz4Decompress(comp, c, out, 4096) == 4096);
    assert(memcmp(raw, out, 4096) == 0);

    /* 4. Corrupt/truncated stream rejection */
    assert(igrLz4Decompress(comp, c, out, 100) == -1);
    u8 badOffset[4] = {0x00, 0x00, 0x00, 0x00}; /* zero offset */
    assert(igrLz4Decompress(badOffset, sizeof(badOffset), out, sizeof(out)) == -1);
    u8 badTrunc[2] = {0xF0, 0xFF}; /* truncated literal length */
    assert(igrLz4Decompress(badTrunc, sizeof(badTrunc), out, sizeof(out)) == -1);
}

static void testBlobBuilder(void)
{
    static u8 storage[131072];
    static u8 unpacked[131072];
    unsigned int outSize = 999;

    initMockIgrexitElf();
    initMockIrx(iomanx_irx, sizeof(iomanx_irx), 1);
    initMockIrx(filexio_irx, sizeof(filexio_irx), 2);
    initMockIrx(ps2dev9_irx, sizeof(ps2dev9_irx), 3);
    initMockIrx(bdm_irx, sizeof(bdm_irx), 4);
    initMockIrx(ps2atad_irx, sizeof(ps2atad_irx), 5);
    initMockIrx(ps2hdd_irx, sizeof(ps2hdd_irx), 6);
    initMockIrx(ps2fs_irx, sizeof(ps2fs_irx), 7);
    initMockIrx(bdmfs_fatfs_irx, sizeof(bdmfs_fatfs_irx), 8);
    initMockIrx(xhdd_irx, sizeof(xhdd_irx), 9);

    /* Non-HDD path -> 0 bytes */
    assert(sysBuildIgrHddBlob("mc0:/BOOT/BOOT.ELF", 0, storage, sizeof(storage), &outSize) == 0);
    assert(outSize == 0);

    /* Malformed HDD path -> -1 */
    assert(sysBuildIgrHddBlob("hdd0:__system", 0, storage, sizeof(storage), &outSize) == -1);
    assert(outSize == 0);

    /* APA blob build + exact fit + 1-byte overflow + decompress round-trip + MIPS trampoline decode */
    assert(sysBuildIgrHddBlob("hdd0:__system:pfs:/launcher/RIPTOPL.ELF", 1, storage, sizeof(storage), &outSize) == 1);
    assert(outSize > IGREXIT_TRAMPOLINE_SIZE + sizeof(igrexit_hdr_t) && (outSize & 0x3Fu) == 0);
    const u32 *tramp = (const u32 *)storage;
    const igrexit_hdr_t *h = (const igrexit_hdr_t *)(storage + IGREXIT_TRAMPOLINE_SIZE);
    u32 baseAddr = (u32)(uintptr_t)storage;
    u32 hdrAddr = baseAddr + IGREXIT_TRAMPOLINE_SIZE;
    u32 srcAddr = hdrAddr + (u32)sizeof(igrexit_hdr_t);
    u32 dstEnd = IGREXIT_BASE + h->elfFilesz;
    assert(tramp[0] == ((0x0Fu << 26) | (29u << 16) | 0x01E4u));
    assert(((tramp[1] & 0xFFFFu) << 16 | (tramp[2] & 0xFFFFu)) == srcAddr);
    assert(tramp[3] == ((0x0Fu << 26) | (9u << 16) | (IGREXIT_BASE >> 16)));
    assert(((tramp[4] & 0xFFFFu) << 16 | (tramp[5] & 0xFFFFu)) == dstEnd);
    assert((tramp[10] & 0xFFFFu) == (u16)(-5)); /* bne t1, t2, -5 -> word 6 */
    assert(tramp[11] == 0u);
    assert(tramp[12] == ((0x0Fu << 26) | (8u << 16) | (IGREXIT_HANDOFF_ADDR >> 16)));
    assert(((tramp[13] & 0xFFFFu) << 16 | (tramp[14] & 0xFFFFu)) == hdrAddr);
    assert((tramp[17] & 0xFFFFu) == 0x64u && tramp[18] == 0x0000000Cu); /* FlushCache(0) */
    assert((tramp[20] & 0xFFFFu) == 0x64u && tramp[21] == 0x0000000Cu); /* FlushCache(2) */
    assert(((tramp[22] & 0xFFFFu) << 16 | (tramp[23] & 0xFFFFu)) == h->entry);
    assert((tramp[28] & 0xFFFFu) == 7u && tramp[29] == 0x0000000Cu); /* ExecPS2 */

    assert(h->magic == IGREXIT_MAGIC && h->version == IGREXIT_VERSION);
    assert(h->mode == IGR_HDD_MODE_APA && h->irxCount == 8u && h->enableDebug == 1u);
    assert(strcmp(h->exitPath, "hdd0:__system:pfs:/launcher/RIPTOPL.ELF") == 0);
    assert(h->loadAddr == IGREXIT_BASE && h->elfFilesz == 2048u && h->elfMemsz == 4096u);
    int dec = igrLz4Decompress((const u8 *)(h + 1) + h->elfFilesz, (int)h->irxCompSize, unpacked, (int)h->irxRawSize);
    assert(dec == (int)h->irxRawSize);
    {
        /* Verify every packed IRX starts at a 64-byte aligned offset with exact unpadded payload. */
        const unsigned char *expectedBufs[8] = {
            iomanx_irx, filexio_irx, ps2dev9_irx, bdm_irx, ps2atad_irx, xhdd_irx, ps2hdd_irx, ps2fs_irx
        };
        const u32 expectedSizes[8] = {
            sizeof(iomanx_irx), sizeof(filexio_irx), sizeof(ps2dev9_irx), sizeof(bdm_irx),
            sizeof(ps2atad_irx), sizeof(xhdd_irx), sizeof(ps2hdd_irx), sizeof(ps2fs_irx)
        };
        u32 off = 0;
        for (int i = 0; i < 8; i++) {
            assert((off % IGREXIT_IRX_ALIGN) == 0u);
            assert(h->irxSizes[i] == expectedSizes[i]);
            assert(memcmp(unpacked + off, expectedBufs[i], expectedSizes[i]) == 0);
            off += (expectedSizes[i] + (IGREXIT_IRX_ALIGN - 1u)) & ~(IGREXIT_IRX_ALIGN - 1u);
        }
        assert(off == h->irxRawSize);
    }

    /* Exact fit succeeds; 1 byte short fails cleanly with -2 */
    unsigned int exactSize = outSize;
    assert(sysBuildIgrHddBlob("hdd0:__system:pfs:/launcher/RIPTOPL.ELF", 0, storage, exactSize, &outSize) == 1);
    assert(outSize == exactSize);
    assert(sysBuildIgrHddBlob("hdd0:__system:pfs:/launcher/RIPTOPL.ELF", 0, storage, exactSize - 1, &outSize) == -2);
    assert(outSize == 0);

    /* Canonical overflow rejected by builder too */
    {
        char ataTooLong[256];
        memcpy(ataTooLong, "ata:/", 5);
        memset(ataTooLong + 5, 'x', 250);
        ataTooLong[5 + 250] = '\0';
        assert(sysBuildIgrHddBlob(ataTooLong, 0, storage, sizeof(storage), &outSize) == -1);
        assert(outSize == 0);
    }

    /* ATA blob build with xhdd present -> 7 IRXs */
    assert(sysBuildIgrHddBlob("ata:/APPS/APP_RIPTOPL/RIPTOPL.ELF", 0, storage, sizeof(storage), &outSize) == 1);
    assert(h->mode == IGR_HDD_MODE_ATA && h->irxCount == 7u && h->enableDebug == 0u);
    assert(strcmp(h->exitPath, "ata0:/APPS/APP_RIPTOPL/RIPTOPL.ELF") == 0);
    dec = igrLz4Decompress((const u8 *)(h + 1) + h->elfFilesz, (int)h->irxCompSize, unpacked, (int)h->irxRawSize);
    assert(dec == (int)h->irxRawSize);

    /* Non-HDD Lite simulation: missing xhdd blocks both APA and ATA so no 6-IRX no-reprobe blob is staged */
    size_xhdd_irx = 0;
    assert(sysIgrHddSupportedForPath("ata0:/APPS/RIPTOPL.ELF") == 0);
    assert(sysIgrHddSupportedForPath("hdd0:__system:pfs:/launcher/RIPTOPL.ELF") == 0);
    assert(sysBuildIgrHddBlob("ata0:/APPS/APP_RIPTOPL/RIPTOPL.ELF", 0, storage, sizeof(storage), &outSize) == -3);
    assert(outSize == 0);
    assert(sysBuildIgrHddBlob("hdd0:__system:pfs:/launcher/RIPTOPL.ELF", 0, storage, sizeof(storage), &outSize) == -3);
    assert(outSize == 0);
    size_xhdd_irx = sizeof(xhdd_irx);

    /* RiptOPLite non-HDD simulation: missing ps2hdd/ps2fs blocks APA but keeps ATA */
    size_ps2hdd_irx = 0;
    assert(sysIgrHddSupportedForPath("hdd0:__system:pfs:/launcher/RIPTOPL.ELF") == 0);
    assert(sysIgrHddSupportedForPath("ata0:/APPS/RIPTOPL.ELF") == 1);
    assert(sysBuildIgrHddBlob("hdd0:__system:pfs:/launcher/RIPTOPL.ELF", 0, storage, sizeof(storage), &outSize) == -3);
    assert(outSize == 0);
    size_ps2hdd_irx = sizeof(ps2hdd_irx);

    /* Modular Lite CORE/M simulation: missing ps2atad/ps2dev9 blocks ATA too */
    size_ps2atad_irx = 0;
    assert(sysIgrHddSupportedForPath("ata0:/APPS/RIPTOPL.ELF") == 0);
    assert(sysBuildIgrHddBlob("ata0:/APPS/RIPTOPL.ELF", 0, storage, sizeof(storage), &outSize) == -3);
    assert(outSize == 0);
    size_ps2atad_irx = sizeof(ps2atad_irx);

    size_ps2dev9_irx = 0;
    assert(sysIgrHddSupportedForPath("ata0:/APPS/RIPTOPL.ELF") == 0);
    assert(sysBuildIgrHddBlob("ata0:/APPS/RIPTOPL.ELF", 0, storage, sizeof(storage), &outSize) == -3);
    assert(outSize == 0);
    size_ps2dev9_irx = sizeof(ps2dev9_irx);

    /* Reject embedded helper whose entry lies outside PT_LOAD file-backed bytes */
    writeLe32(igrexit_irx + 24, IGREXIT_BASE + 2048u);
    assert(sysBuildIgrHddBlob("ata0:/APPS/RIPTOPL.ELF", 0, storage, sizeof(storage), &outSize) == -1);
    assert(outSize == 0);
    initMockIgrexitElf();
}

int main(void)
{
    testPathParser();
    testApaDiskSafeguard();
    testLz4RoundTrip();
    testBlobBuilder();
    printf("PASS: test_igr_hdd_exit host unit tests\n");
    return 0;
}
'''


def run_host_tests():
    cxx = find_cxx()
    with tempfile.TemporaryDirectory() as tmp:
        tmp_path = Path(tmp)
        # Create minimal include shims for extern_irx.h and ioman.h so igrhdd.cpp compiles verbatim on host.
        inc_dir = tmp_path / "include"
        inc_dir.mkdir()
        (inc_dir / "ioman.h").write_text("#ifndef IOMAN_H\n#define IOMAN_H\n#define LOG(...) ((void)0)\n#endif\n", encoding="utf-8")
        (inc_dir / "riptlite.h").write_text("#ifndef __RIPTLITE_H\n#define __RIPTLITE_H\n#define LITE_HAS_APA 1\n#define LITE_HAS_BDMHDD 1\n#endif\n", encoding="utf-8")
        (inc_dir / "extern_irx.h").write_text(
            "extern \"C\" {\n"
            "extern unsigned char iomanx_irx[]; extern int size_iomanx_irx;\n"
            "extern unsigned char filexio_irx[]; extern int size_filexio_irx;\n"
            "extern unsigned char ps2dev9_irx[]; extern int size_ps2dev9_irx;\n"
            "extern unsigned char bdm_irx[]; extern int size_bdm_irx;\n"
            "extern unsigned char ps2atad_irx[]; extern int size_ps2atad_irx;\n"
            "extern unsigned char ps2hdd_irx[]; extern int size_ps2hdd_irx;\n"
            "extern unsigned char ps2fs_irx[]; extern int size_ps2fs_irx;\n"
            "extern unsigned char bdmfs_fatfs_irx[]; extern int size_bdmfs_fatfs_irx;\n"
            "extern unsigned char xhdd_irx[]; extern int size_xhdd_irx;\n"
            "}\n",
            encoding="utf-8",
        )
        # Map mock arrays in harness to byte pointers by compiling igrhdd.cpp with a tiny wrapper.
        igrhdd_src = (ROOT / "src/platform/igrhdd.cpp").read_text(encoding="utf-8")
        wrapper = tmp_path / "test_igr_hdd_exit.cpp"
        wrapper.write_text(
            HARNESS
            + "\n// ---- igrhdd.cpp ----\n"
            + igrhdd_src.replace('#include "include/extern_irx.h"', '#include "extern_irx.h"')
            .replace('#include "include/ioman.h"', '#include "ioman.h"')
            .replace('#include "include/riptlite.h"', '#include "riptlite.h"'),
            encoding="utf-8",
        )
        exe = tmp_path / ("test_igr_hdd_exit.exe" if sys.platform == "win32" else "test_igr_hdd_exit")
        cmd = [cxx, "-std=c++17", "-Wall", "-Wextra", "-Wno-unused-function",
               f"-I{inc_dir}", f"-I{ROOT}", f"-I{ROOT / 'include'}",
               str(wrapper), "-o", str(exe)]
        subprocess.run(cmd, check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    check_static_contracts()
    run_host_tests()
