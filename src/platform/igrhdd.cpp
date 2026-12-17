#include "include/igrhdd.h"
#include "include/igrexit_path.h"
#include "include/riptlite.h"

#if LITE_HAS_APA || LITE_HAS_BDMHDD
#include "include/extern_irx.h"
#include "include/ioman.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern unsigned char igrexit_irx[];
extern unsigned int size_igrexit_irx;

namespace
{

constexpr u32 IGR_ELF_MAGIC = 0x464c457fu;
constexpr u32 IGR_ELF_PT_LOAD = 1u;
constexpr u32 IGR_ELF_PT_MIPS_REGINFO = 0x70000000u;
constexpr u32 IGR_ELF_SHT_MIPS_REGINFO = 0x70000006u;

typedef struct
{
    u32 ri_gprmask;
    u32 ri_cprmask[4];
    s32 ri_gp_value;
} igr_elf_reginfo_t;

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
} igr_elf_shdr_t;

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
} igr_elf_ehdr_t;

typedef struct
{
    u32 type;
    u32 offset;
    u32 vaddr;
    u32 paddr;
    u32 filesz;
    u32 memsz;
    u32 flags;
    u32 align;
} igr_elf_phdr_t;

struct irx_entry_t
{
    const void *data;
    int size;
};

constexpr int LZ4_HASH_LOG = 12;
constexpr int LZ4_HASH_SIZE = 1 << LZ4_HASH_LOG;
constexpr int LZ4_MIN_MATCH = 4;
constexpr int LZ4_MAX_DISTANCE = 65535;
constexpr int LZ4_MFLIMIT = 12;
constexpr int LZ4_LAST_LITERALS = 5;

static inline u32 lz4Read32(const u8 *p)
{
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static inline u32 lz4Hash(u32 v)
{
    return (v * 2654435761u) >> (32 - LZ4_HASH_LOG);
}

static int lz4WriteLength(u8 **op, u8 *oend, unsigned int extra)
{
    while (extra >= 255u) {
        if (*op >= oend)
            return -1;
        *(*op)++ = 255u;
        extra -= 255u;
    }
    if (*op >= oend)
        return -1;
    *(*op)++ = (u8)extra;
    return 0;
}

/* MIPS I / R5900 instruction encoders for the 128-byte ModuleStorage trampoline. */
constexpr u32 REG_ZERO = 0u;
constexpr u32 REG_V1 = 3u;
constexpr u32 REG_A0 = 4u;
constexpr u32 REG_A1 = 5u;
constexpr u32 REG_A2 = 6u;
constexpr u32 REG_A3 = 7u;
constexpr u32 REG_T0 = 8u;
constexpr u32 REG_T1 = 9u;
constexpr u32 REG_T2 = 10u;
constexpr u32 REG_T3 = 11u;
constexpr u32 REG_SP = 29u;

static inline u32 mipsLui(u32 rt, u32 imm16)
{
    return (0x0Fu << 26) | (rt << 16) | (imm16 & 0xFFFFu);
}

static inline u32 mipsOri(u32 rt, u32 rs, u32 imm16)
{
    return (0x0Du << 26) | (rs << 21) | (rt << 16) | (imm16 & 0xFFFFu);
}

static inline u32 mipsAddiu(u32 rt, u32 rs, u32 imm16)
{
    return (0x09u << 26) | (rs << 21) | (rt << 16) | (imm16 & 0xFFFFu);
}

static inline u32 mipsAddu(u32 rd, u32 rs, u32 rt)
{
    return (rs << 21) | (rt << 16) | (rd << 11) | 0x21u;
}

static inline u32 mipsLw(u32 rt, u32 off16, u32 rs)
{
    return (0x23u << 26) | (rs << 21) | (rt << 16) | (off16 & 0xFFFFu);
}

static inline u32 mipsSw(u32 rt, u32 off16, u32 rs)
{
    return (0x2Bu << 26) | (rs << 21) | (rt << 16) | (off16 & 0xFFFFu);
}

static inline u32 mipsBne(u32 rs, u32 rt, u32 off16)
{
    return (0x05u << 26) | (rs << 21) | (rt << 16) | (off16 & 0xFFFFu);
}

static void emitTrampoline(u32 *code, u32 srcAddr, u32 copyBytes, u32 hdrAddr, u32 entry, u32 gp)
{
    const u32 dstEnd = IGREXIT_BASE + copyBytes;
    int i = 0;

    code[i++] = mipsLui(REG_SP, 0x01E4u);                       /* sp = 0x01E40000 */
    code[i++] = mipsLui(REG_T0, srcAddr >> 16);                 /* t0 = srcAddr */
    code[i++] = mipsOri(REG_T0, REG_T0, srcAddr & 0xFFFFu);
    code[i++] = mipsLui(REG_T1, IGREXIT_BASE >> 16);            /* t1 = 0x01E00000 */
    code[i++] = mipsLui(REG_T2, dstEnd >> 16);                  /* t2 = 0x01E00000 + copyBytes */
    code[i++] = mipsOri(REG_T2, REG_T2, dstEnd & 0xFFFFu);
    /* loop (word 6): */
    code[i++] = mipsLw(REG_T3, 0u, REG_T0);                     /* lw t3, 0(t0) */
    code[i++] = mipsAddiu(REG_T0, REG_T0, 4u);                  /* addiu t0, t0, 4 */
    code[i++] = mipsSw(REG_T3, 0u, REG_T1);                     /* sw t3, 0(t1) */
    code[i++] = mipsAddiu(REG_T1, REG_T1, 4u);                  /* addiu t1, t1, 4 */
    code[i++] = mipsBne(REG_T1, REG_T2, (u32)(u16)(-5));        /* bne t1, t2, -5 -> word 6 */
    code[i++] = 0u;                                             /* nop */
    /* *(u32 *)IGREXIT_HANDOFF_ADDR = hdrAddr */
    code[i++] = mipsLui(REG_T0, IGREXIT_HANDOFF_ADDR >> 16);
    code[i++] = mipsLui(REG_T1, hdrAddr >> 16);
    code[i++] = mipsOri(REG_T1, REG_T1, hdrAddr & 0xFFFFu);
    code[i++] = mipsSw(REG_T1, 0u, REG_T0);
    /* FlushCache(0): writeback D-cache */
    code[i++] = mipsAddu(REG_A0, REG_ZERO, REG_ZERO);
    code[i++] = mipsAddiu(REG_V1, REG_ZERO, 0x64u);
    code[i++] = 0x0000000Cu;                                    /* syscall */
    /* FlushCache(2): invalidate I-cache */
    code[i++] = mipsAddiu(REG_A0, REG_ZERO, 2u);
    code[i++] = mipsAddiu(REG_V1, REG_ZERO, 0x64u);
    code[i++] = 0x0000000Cu;                                    /* syscall */
    /* ExecPS2(entry, gp, 0, NULL) */
    code[i++] = mipsLui(REG_A0, entry >> 16);
    code[i++] = mipsOri(REG_A0, REG_A0, entry & 0xFFFFu);
    code[i++] = mipsLui(REG_A1, gp >> 16);
    code[i++] = mipsOri(REG_A1, REG_A1, gp & 0xFFFFu);
    code[i++] = mipsAddu(REG_A2, REG_ZERO, REG_ZERO);
    code[i++] = mipsAddu(REG_A3, REG_ZERO, REG_ZERO);
    code[i++] = mipsAddiu(REG_V1, REG_ZERO, 7u);
    code[i++] = 0x0000000Cu;                                    /* syscall */
    while (i < (int)(IGREXIT_TRAMPOLINE_SIZE / 4u))
        code[i++] = 0u;
}

static int collectIrxList(int mode, irx_entry_t *out, u32 *countOut)
{
    u32 n = 0;

    if (mode == IGR_HDD_MODE_APA) {
        /* Exact load order expected by igrexit/loader.c:
           iomanx, filexio, ps2dev9, bdm, ps2atad, xhdd, ps2hdd, ps2fs */
        out[n++] = {iomanx_irx, size_iomanx_irx};
        out[n++] = {filexio_irx, size_filexio_irx};
        out[n++] = {ps2dev9_irx, size_ps2dev9_irx};
        out[n++] = {bdm_irx, size_bdm_irx};
        out[n++] = {ps2atad_irx, size_ps2atad_irx};
        out[n++] = {xhdd_irx, size_xhdd_irx};
        out[n++] = {ps2hdd_irx, size_ps2hdd_irx};
        out[n++] = {ps2fs_irx, size_ps2fs_irx};
    } else if (mode == IGR_HDD_MODE_ATA) {
        /* Exact load order expected by igrexit/loader.c:
           iomanx, filexio, ps2dev9, bdm, bdmfs_fatfs, ps2atad, xhdd */
        out[n++] = {iomanx_irx, size_iomanx_irx};
        out[n++] = {filexio_irx, size_filexio_irx};
        out[n++] = {ps2dev9_irx, size_ps2dev9_irx};
        out[n++] = {bdm_irx, size_bdm_irx};
        out[n++] = {bdmfs_fatfs_irx, size_bdmfs_fatfs_irx};
        out[n++] = {ps2atad_irx, size_ps2atad_irx};
        out[n++] = {xhdd_irx, size_xhdd_irx};
    } else {
        return 0;
    }

    for (u32 i = 0; i < n; i++) {
        if (out[i].data == NULL || out[i].size <= 0)
            return 0;
    }
    if (size_igrexit_irx < sizeof(igr_elf_ehdr_t))
        return 0;

    if (countOut != NULL)
        *countOut = n;
    return 1;
}

static int inspectIgrexitElf(u32 *entryOut, u32 *gpOut, u32 *loadAddrOut,
                             u32 *fileOffOut, u32 *fileszOut, u32 *memszOut)
{
    igr_elf_ehdr_t eh;
    u32 gp = 0;
    int foundLoad = 0;

    if (size_igrexit_irx < sizeof(eh))
        return -1;
    memcpy(&eh, igrexit_irx, sizeof(eh));
    if (lz4Read32(eh.ident) != IGR_ELF_MAGIC || eh.phnum == 0 ||
        eh.phentsize != sizeof(igr_elf_phdr_t) ||
        eh.phoff + (u32)eh.phnum * sizeof(igr_elf_phdr_t) > size_igrexit_irx)
        return -1;

    for (u16 i = 0; i < eh.phnum; i++) {
        igr_elf_phdr_t ph;
        memcpy(&ph, igrexit_irx + eh.phoff + (u32)i * sizeof(igr_elf_phdr_t), sizeof(ph));
        if (ph.type == IGR_ELF_PT_MIPS_REGINFO && ph.filesz >= sizeof(igr_elf_reginfo_t) &&
            ph.offset + sizeof(igr_elf_reginfo_t) <= size_igrexit_irx) {
            igr_elf_reginfo_t ri;
            memcpy(&ri, igrexit_irx + ph.offset, sizeof(ri));
            gp = (u32)ri.ri_gp_value;
            continue;
        }
        if (ph.type != IGR_ELF_PT_LOAD || ph.memsz == 0u)
            continue;
        if (foundLoad)
            return -1; /* igrexit/linkfile produces one PT_LOAD segment */
        if (ph.filesz > ph.memsz || ph.offset + ph.filesz > size_igrexit_irx ||
            ph.vaddr != IGREXIT_BASE || ph.vaddr + ph.memsz > IGREXIT_IRX_SCRATCH)
            return -1;
        *loadAddrOut = ph.vaddr;
        *fileOffOut = ph.offset;
        *fileszOut = ph.filesz;
        *memszOut = ph.memsz;
        foundLoad = 1;
    }

    if (!foundLoad)
        return -1;

    if (gp == 0u && eh.shoff != 0u && eh.shnum != 0 && eh.shentsize == sizeof(igr_elf_shdr_t) &&
        eh.shoff + (u32)eh.shnum * sizeof(igr_elf_shdr_t) <= size_igrexit_irx) {
        for (u16 i = 0; i < eh.shnum; i++) {
            igr_elf_shdr_t sh;
            memcpy(&sh, igrexit_irx + eh.shoff + (u32)i * sizeof(igr_elf_shdr_t), sizeof(sh));
            if (sh.type == IGR_ELF_SHT_MIPS_REGINFO && sh.size >= sizeof(igr_elf_reginfo_t) &&
                sh.offset + sizeof(igr_elf_reginfo_t) <= size_igrexit_irx) {
                igr_elf_reginfo_t ri;
                memcpy(&ri, igrexit_irx + sh.offset, sizeof(ri));
                gp = (u32)ri.ri_gp_value;
                break;
            }
        }
    }

    if (eh.entry < IGREXIT_BASE || eh.entry >= IGREXIT_IRX_SCRATCH || (eh.entry & 3u) != 0u)
        return -1;

    *entryOut = eh.entry;
    *gpOut = gp;
    return 0;
}

} // namespace

int igrLz4Compress(const u8 *src, int srcSize, u8 *dst, int dstCap)
{
    int *table;
    const u8 *ip = src;
    const u8 *anchor = src;
    const u8 *iend;
    const u8 *mflimit;
    const u8 *matchLimit;
    u8 *op = dst;
    u8 *oend;

    if (src == NULL || dst == NULL || srcSize < 0 || dstCap < 0)
        return -1;
    if (srcSize == 0)
        return 0;

    iend = src + srcSize;
    oend = dst + dstCap;
    mflimit = (srcSize > LZ4_MFLIMIT) ? (iend - LZ4_MFLIMIT) : src;
    matchLimit = (srcSize > LZ4_LAST_LITERALS) ? (iend - LZ4_LAST_LITERALS) : src;

    table = static_cast<int *>(malloc(LZ4_HASH_SIZE * sizeof(int)));
    if (table == NULL)
        return -1;
    for (int i = 0; i < LZ4_HASH_SIZE; i++)
        table[i] = -1;

    if (srcSize >= LZ4_MFLIMIT) {
        table[lz4Hash(lz4Read32(ip))] = 0;
        ip++;

        while (ip < mflimit) {
            u32 h = lz4Hash(lz4Read32(ip));
            int refIdx = table[h];
            table[h] = (int)(ip - src);

            if (refIdx < 0) {
                ip++;
                continue;
            }
            const u8 *ref = src + refIdx;
            int dist = (int)(ip - ref);
            if (dist <= 0 || dist > LZ4_MAX_DISTANCE || lz4Read32(ref) != lz4Read32(ip)) {
                ip++;
                continue;
            }

            /* Found a match >= 4 bytes. Emit literals + match token. */
            unsigned int litLen = (unsigned int)(ip - anchor);
            if (op >= oend) {
                free(table);
                return -1;
            }
            u8 *token = op++;
            if (litLen >= 15u) {
                *token = 0xF0u;
                if (lz4WriteLength(&op, oend, litLen - 15u) < 0) {
                    free(table);
                    return -1;
                }
            } else {
                *token = (u8)(litLen << 4);
            }
            if ((unsigned int)(oend - op) < litLen) {
                free(table);
                return -1;
            }
            if (litLen > 0u) {
                memcpy(op, anchor, litLen);
                op += litLen;
            }

            /* Write 16-bit little-endian match offset. */
            if (oend - op < 2) {
                free(table);
                return -1;
            }
            *op++ = (u8)(dist & 0xFF);
            *op++ = (u8)((dist >> 8) & 0xFF);

            /* Extend match length. */
            const u8 *matchStart = ip;
            ip += LZ4_MIN_MATCH;
            ref += LZ4_MIN_MATCH;
            while (ip < matchLimit && *ip == *ref) {
                ip++;
                ref++;
            }
            unsigned int matchLen = (unsigned int)(ip - matchStart) - (unsigned int)LZ4_MIN_MATCH;
            if (matchLen >= 15u) {
                *token |= 0x0Fu;
                if (lz4WriteLength(&op, oend, matchLen - 15u) < 0) {
                    free(table);
                    return -1;
                }
            } else {
                *token |= (u8)matchLen;
            }

            anchor = ip;
            if (ip < mflimit)
                table[lz4Hash(lz4Read32(ip - 2))] = (int)((ip - 2) - src);
        }
    }

    /* Emit final literals. */
    {
        unsigned int lastLit = (unsigned int)(iend - anchor);
        if (op >= oend) {
            free(table);
            return -1;
        }
        u8 *token = op++;
        if (lastLit >= 15u) {
            *token = 0xF0u;
            if (lz4WriteLength(&op, oend, lastLit - 15u) < 0) {
                free(table);
                return -1;
            }
        } else {
            *token = (u8)(lastLit << 4);
        }
        if ((unsigned int)(oend - op) < lastLit) {
            free(table);
            return -1;
        }
        if (lastLit > 0u) {
            memcpy(op, anchor, lastLit);
            op += lastLit;
        }
    }

    free(table);
    return (int)(op - dst);
}

int sysIgrHddSupportedForPath(const char *exitPath)
{
    int mode = igrClassifyHddPath(exitPath);
    if (mode == IGR_HDD_MODE_NONE)
        return 1;
    irx_entry_t list[IGREXIT_MAX_IRX];
    return collectIrxList(mode, list, NULL);
}

int sysBuildIgrHddBlob(const char *exitPath, int enableDebug, void *dst, unsigned int dstCap, unsigned int *outSize)
{
    int mode = IGR_HDD_MODE_NONE;
    int parseRc;
    char canonical[IGREXIT_PATH_MAX];
    irx_entry_t list[IGREXIT_MAX_IRX];
    u32 irxCount = 0;
    u32 entry = 0, gp = 0, loadAddr = 0, fileOff = 0, elfFilesz = 0, elfMemsz = 0, copyBytes = 0;
    u32 rawSize = 0;
    u8 *rawBuf = NULL;
    u8 *compBuf = NULL;
    int compCap, compSize;
    unsigned int total;

    if (outSize != NULL)
        *outSize = 0;

    parseRc = igrParseHddPath(exitPath, &mode, NULL, 0, NULL, 0, canonical, (int)sizeof(canonical));
    if (parseRc == 1)
        return 0; /* non-HDD path: zero overhead */
    if (parseRc < 0)
        return -1;

    if (!collectIrxList(mode, list, &irxCount))
        return -3;

    if (inspectIgrexitElf(&entry, &gp, &loadAddr, &fileOff, &elfFilesz, &elfMemsz) < 0)
        return -1;

    copyBytes = (elfFilesz + 3u) & ~3u;
    if (copyBytes == 0u || copyBytes > elfMemsz)
        return -1;

    for (u32 i = 0; i < irxCount; i++) {
        u32 padded = ((u32)list[i].size + (IGREXIT_IRX_ALIGN - 1u)) & ~(IGREXIT_IRX_ALIGN - 1u);
        if (padded > IGREXIT_IRX_SCRATCH_MAX - rawSize)
            return -1;
        rawSize += padded;
    }

    rawBuf = static_cast<u8 *>(calloc(1, rawSize));
    compCap = (int)rawSize + (int)(rawSize / 255u) + 32;
    compBuf = static_cast<u8 *>(malloc((size_t)compCap));
    if (rawBuf == NULL || compBuf == NULL) {
        free(rawBuf);
        free(compBuf);
        return -1;
    }

    {
        u32 off = 0;
        for (u32 i = 0; i < irxCount; i++) {
            u32 padded = ((u32)list[i].size + (IGREXIT_IRX_ALIGN - 1u)) & ~(IGREXIT_IRX_ALIGN - 1u);
            memcpy(rawBuf + off, list[i].data, (size_t)list[i].size);
            off += padded;
        }
    }

    compSize = igrLz4Compress(rawBuf, (int)rawSize, compBuf, compCap);
    free(rawBuf);
    if (compSize <= 0) {
        free(compBuf);
        return -1;
    }

    total = ((unsigned int)IGREXIT_TRAMPOLINE_SIZE + (unsigned int)sizeof(igrexit_hdr_t) +
             copyBytes + (unsigned int)compSize + 0x3Fu) &
            ~0x3Fu;
    if (dst == NULL || total > dstCap) {
        free(compBuf);
        return -2;
    }

    {
        u8 *base = static_cast<u8 *>(dst);
        u32 baseAddr = (u32)(uintptr_t)dst;
        u32 hdrAddr = baseAddr + IGREXIT_TRAMPOLINE_SIZE;
        u32 srcAddr = hdrAddr + (u32)sizeof(igrexit_hdr_t);
        igrexit_hdr_t *h = reinterpret_cast<igrexit_hdr_t *>(base + IGREXIT_TRAMPOLINE_SIZE);
        u8 *p = reinterpret_cast<u8 *>(h + 1);

        emitTrampoline(reinterpret_cast<u32 *>(base), srcAddr, copyBytes, hdrAddr, entry, gp);

        memset(h, 0, sizeof(*h));
        h->magic = IGREXIT_MAGIC;
        h->version = IGREXIT_VERSION;
        h->mode = (u32)mode;
        h->entry = entry;
        h->gp = gp;
        h->loadAddr = loadAddr;
        h->elfFilesz = copyBytes;
        h->elfMemsz = elfMemsz;
        h->irxRawSize = rawSize;
        h->irxCompSize = (u32)compSize;
        h->irxCount = irxCount;
        h->enableDebug = (u32)(enableDebug != 0);
        for (u32 i = 0; i < irxCount; i++)
            h->irxSizes[i] = (u32)list[i].size;
        snprintf(h->exitPath, sizeof(h->exitPath), "%s", canonical);

        memcpy(p, igrexit_irx + fileOff, elfFilesz);
        if (copyBytes > elfFilesz)
            memset(p + elfFilesz, 0, copyBytes - elfFilesz);
        memcpy(p + copyBytes, compBuf, (size_t)compSize);
        unsigned int used = (unsigned int)IGREXIT_TRAMPOLINE_SIZE + (unsigned int)sizeof(igrexit_hdr_t) +
                            copyBytes + (unsigned int)compSize;
        if (total > used)
            memset(base + used, 0, total - used);
    }

    free(compBuf);
    if (outSize != NULL)
        *outSize = total;
    return 1;
}
#else
int igrLz4Compress(const u8 *src, int srcSize, u8 *dst, int dstCap)
{
    (void)src;
    (void)srcSize;
    (void)dst;
    (void)dstCap;
    return -1;
}

int sysIgrHddSupportedForPath(const char *exitPath)
{
    return igrClassifyHddPath(exitPath) == IGR_HDD_MODE_NONE;
}

int sysBuildIgrHddBlob(const char *exitPath, int enableDebug, void *dst, unsigned int dstCap, unsigned int *outSize)
{
    (void)enableDebug;
    (void)dst;
    (void)dstCap;
    if (outSize != NULL)
        *outSize = 0;
    return igrClassifyHddPath(exitPath) == IGR_HDD_MODE_NONE ? 0 : -3;
}
#endif
