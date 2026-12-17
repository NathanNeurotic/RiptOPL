/*
  Shared pure-C helpers for internal-HDD IGR paths and raw LZ4 block decompression.
  Kept header-only with static inline functions so riptopl, igrexit, and host tests
  share one exact implementation with zero libc stdio dependencies.
*/

#ifndef IGREXIT_PATH_H
#define IGREXIT_PATH_H

#include "igrexit.h"
#include <stddef.h>
#include <string.h>

static inline char igrAsciiLower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static inline int igrStartsWithCI(const char *s, const char *prefix)
{
    while (*prefix != '\0') {
        if (igrAsciiLower(*s) != igrAsciiLower(*prefix))
            return 0;
        s++;
        prefix++;
    }
    return 1;
}

static inline int igrClassifyHddPath(const char *exitPath)
{
    if (exitPath == NULL || exitPath[0] == '\0')
        return IGR_HDD_MODE_NONE;
    if (igrStartsWithCI(exitPath, "hdd0:"))
        return IGR_HDD_MODE_APA;
    if (igrStartsWithCI(exitPath, "ata0:") || igrStartsWithCI(exitPath, "ata:"))
        return IGR_HDD_MODE_ATA;
    return IGR_HDD_MODE_NONE;
}

static inline int igrCopyStr(char *dst, int dstSize, const char *src, size_t srcLen)
{
    if (dst == NULL || dstSize <= 0)
        return 0;
    if (srcLen + 1 > (size_t)dstSize)
        return -1;
    if (srcLen > 0)
        memcpy(dst, src, srcLen);
    dst[srcLen] = '\0';
    return 0;
}

/* Parse an internal HDD IGR path.
   Returns:
     1  if exitPath is NOT an internal HDD path (*modeOut = IGR_HDD_MODE_NONE)
     0  if exitPath is a valid APA (hdd0:) or ATA (ata:/ata0:) ELF path
    -1  if exitPath starts with hdd0:/ata:/ata0: but is malformed

   Accepted APA forms:
     hdd0:<partition>:pfs:/<rel>
     hdd0:<partition>:pfs:<rel>
     hdd0:<partition>:pfs0:/<rel>
     hdd0:<partition>:pfs0:<rel>
     hdd0:/<partition>/<rel>
   Outputs for APA:
     partOut      = "hdd0:<partition>"
     relPathOut   = "/<rel>"
     canonicalOut = "hdd0:<partition>:pfs:/<rel>"

   Accepted ATA forms:
     ata0:/<rel>, ata:/<rel>, ata0:<rel>, ata:<rel>
   Outputs for ATA:
     partOut      = ""
     relPathOut   = "/<rel>"
     canonicalOut = "ata0:/<rel>"
*/
static inline int igrParseHddPath(const char *exitPath, int *modeOut,
                                  char *partOut, int partSize,
                                  char *relPathOut, int relPathSize,
                                  char *canonicalOut, int canonicalSize)
{
    char norm[IGREXIT_PATH_MAX];
    size_t len, i;
    int mode;

    if (modeOut != NULL)
        *modeOut = IGR_HDD_MODE_NONE;
    if (partOut != NULL && partSize > 0)
        partOut[0] = '\0';
    if (relPathOut != NULL && relPathSize > 0)
        relPathOut[0] = '\0';
    if (canonicalOut != NULL && canonicalSize > 0)
        canonicalOut[0] = '\0';

    mode = igrClassifyHddPath(exitPath);
    if (mode == IGR_HDD_MODE_NONE)
        return 1;

    len = strlen(exitPath);
    if (len == 0 || len >= sizeof(norm))
        return -1;
    for (i = 0; i <= len; i++)
        norm[i] = (exitPath[i] == '\\') ? '/' : exitPath[i];

    if (mode == IGR_HDD_MODE_APA) {
        const char *p = norm + 5; /* after "hdd0:" */
        const char *partStart;
        size_t partLen;
        const char *rel;
        int hasNonSpace = 0;

        if (*p == '/') {
            /* wLaunchELF form: hdd0:/<partition>/<rel> */
            const char *slash;
            while (*p == '/')
                p++;
            partStart = p;
            slash = strchr(partStart, '/');
            if (slash == NULL)
                return -1;
            partLen = (size_t)(slash - partStart);
            rel = slash;
        } else {
            /* Standard form: hdd0:<partition>:pfs[0]:[/]<rel> */
            const char *colon = strchr(p, ':');
            if (colon == NULL)
                return -1;
            partStart = p;
            partLen = (size_t)(colon - partStart);
            rel = colon + 1;
            if (igrStartsWithCI(rel, "pfs0:"))
                rel += 5;
            else if (igrStartsWithCI(rel, "pfs:"))
                rel += 4;
            else
                return -1;
        }

        if (partLen == 0 || partLen > 32)
            return -1;
        for (i = 0; i < partLen; i++) {
            if (partStart[i] == '/' || partStart[i] == ':')
                return -1;
            if (partStart[i] != ' ' && partStart[i] != '\t')
                hasNonSpace = 1;
        }
        if (!hasNonSpace)
            return -1;

        while (*rel == '/')
            rel++;
        size_t relLen = strlen(rel);
        size_t canonicalLen;
        if (relLen == 0 || rel[relLen - 1] == '/')
            return -1;

        canonicalLen = 5 + partLen + 6 + relLen; /* "hdd0:" + part + ":pfs:/" + rel */
        if (canonicalLen + 1 > IGREXIT_PATH_MAX)
            return -1;

        if (partOut != NULL && partSize > 0) {
            if (5 + partLen + 1 > (size_t)partSize)
                return -1;
            memcpy(partOut, "hdd0:", 5);
            memcpy(partOut + 5, partStart, partLen);
            partOut[5 + partLen] = '\0';
        }
        if (relPathOut != NULL && relPathSize > 0) {
            if (1 + relLen + 1 > (size_t)relPathSize)
                return -1;
            relPathOut[0] = '/';
            memcpy(relPathOut + 1, rel, relLen);
            relPathOut[1 + relLen] = '\0';
        }
        if (canonicalOut != NULL && canonicalSize > 0) {
            if (canonicalLen + 1 > (size_t)canonicalSize)
                return -1;
            memcpy(canonicalOut, "hdd0:", 5);
            memcpy(canonicalOut + 5, partStart, partLen);
            memcpy(canonicalOut + 5 + partLen, ":pfs:/", 6);
            memcpy(canonicalOut + 5 + partLen + 6, rel, relLen);
            canonicalOut[canonicalLen] = '\0';
        }
        if (modeOut != NULL)
            *modeOut = IGR_HDD_MODE_APA;
        return 0;
    }

    /* IGR_HDD_MODE_ATA: "ata:" (4) or "ata0:" (5) */
    {
        const char *rel = norm + (norm[3] == ':' ? 4 : 5);
        size_t relLen, canonicalLen;

        while (*rel == '/')
            rel++;
        relLen = strlen(rel);
        if (relLen == 0 || rel[relLen - 1] == '/')
            return -1;

        canonicalLen = 6 + relLen; /* "ata0:/" + rel */
        if (canonicalLen + 1 > IGREXIT_PATH_MAX)
            return -1;

        if (relPathOut != NULL && relPathSize > 0) {
            if (1 + relLen + 1 > (size_t)relPathSize)
                return -1;
            relPathOut[0] = '/';
            memcpy(relPathOut + 1, rel, relLen);
            relPathOut[1 + relLen] = '\0';
        }
        if (canonicalOut != NULL && canonicalSize > 0) {
            if (canonicalLen + 1 > (size_t)canonicalSize)
                return -1;
            memcpy(canonicalOut, "ata0:/", 6);
            memcpy(canonicalOut + 6, rel, relLen);
            canonicalOut[canonicalLen] = '\0';
        }
        if (modeOut != NULL)
            *modeOut = IGR_HDD_MODE_ATA;
        return 0;
    }
}

static inline u32 igrReadLe32(const u8 *p)
{
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

/* Mirror src/sources/hddsupport.cpp hddDetectNonSonyFileSystem() + hddApaHeaderValid().
   Takes LBA 0-1 (1024 bytes). Rejects any disk with a GPT header at LBA 1 ("EFI PART")
   and requires a valid checksummed APA __mbr header (127-word or 255-word sum). */
static inline int igrIsSafeApaDisk(const u8 *sectorData)
{
    u32 expected, sum = 0;
    int i;

    if (sectorData == NULL)
        return 0;
    if (memcmp(sectorData + 0x200, "EFI PART", 8) == 0)
        return 0;
    if (memcmp(sectorData + 4, "APA", 3) != 0)
        return 0;

    expected = igrReadLe32(sectorData);
    for (i = 1; i < 128; i++)
        sum += igrReadLe32(sectorData + (size_t)i * 4u);
    if (sum == expected)
        return 1;

    for (i = 128; i < 256; i++)
        sum += igrReadLe32(sectorData + (size_t)i * 4u);
    return sum == expected;
}

/* Raw LZ4 block decompressor with strict bounds checks.
   Returns decompressed byte count on success, or -1 on corrupt/overflow input. */
static inline int igrLz4Decompress(const u8 *src, int srcSize, u8 *dst, int dstCap)
{
    const u8 *ip = src;
    const u8 *iend;
    u8 *op = dst;
    u8 *oend;

    if (src == NULL || dst == NULL || srcSize < 0 || dstCap < 0)
        return -1;
    if (srcSize == 0)
        return 0;

    iend = src + srcSize;
    oend = dst + dstCap;

    while (ip < iend) {
        unsigned int token = *ip++;
        unsigned int litLen = token >> 4;
        unsigned int matchLen;
        unsigned int offset;
        const u8 *match;

        if (litLen == 15u) {
            unsigned int s;
            do {
                if (ip >= iend)
                    return -1;
                s = *ip++;
                if (litLen > (unsigned int)(oend - op))
                    return -1;
                litLen += s;
            } while (s == 255u);
        }

        if (litLen > (unsigned int)(iend - ip) || litLen > (unsigned int)(oend - op))
            return -1;
        if (litLen > 0u) {
            memcpy(op, ip, litLen);
            ip += litLen;
            op += litLen;
        }

        if (ip == iend)
            break;

        if ((unsigned int)(iend - ip) < 2u)
            return -1;
        offset = (unsigned int)ip[0] | ((unsigned int)ip[1] << 8);
        ip += 2;
        if (offset == 0u || offset > (unsigned int)(op - dst))
            return -1;

        matchLen = (token & 0x0Fu) + 4u;
        if ((token & 0x0Fu) == 15u) {
            unsigned int s;
            do {
                if (ip >= iend)
                    return -1;
                s = *ip++;
                if (matchLen > (unsigned int)(oend - op))
                    return -1;
                matchLen += s;
            } while (s == 255u);
        }

        if (matchLen > (unsigned int)(oend - op))
            return -1;

        match = op - offset;
        while (matchLen-- > 0u)
            *op++ = *match++;
    }

    return (int)(op - dst);
}

#endif
