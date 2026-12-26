/*
 * Runtime loader for PCSX2 .pnach patches (PATCHES/ + PATCHES/patches.tar, #454).
 * Resolves per-ELF PCSX2 word-XOR CRCs from the ISO9660 filesystem and packs
 * place=0/2 byte/short/word entries into a compact ee_core binary blob.
 */

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "include/opl.h"
#include "include/cheatman.h"
#include "include/ioman.h"
#include "include/pnach.h"
#include "include/pnachload.h"
#include "include/seek64.h"
#include "include/tar.h"

constexpr uint32_t PNACH_ISO_SECTOR = 2048u;
constexpr uint32_t PNACH_ISO_PVD_LBA = 16u;
constexpr int PNACH_MAX_DIR_DEPTH = 4;
constexpr int PNACH_MAX_DIR_QUEUE = 64;
constexpr int PNACH_MAX_ELF_CANDIDATES = 64;
constexpr uint32_t PNACH_MAX_ELF_BYTES = 32u * 1024u * 1024u;
constexpr size_t PNACH_MAX_FILE_BYTES = 256u * 1024u;
constexpr int PNACH_MAX_PARSE_ENTRIES = 1024;
constexpr size_t PNACH_CHUNK_BYTES = 16384u;

static uint8_t g_pnachBlob[PNACH_BLOB_MAX_BYTES] __attribute__((aligned(64)));
static size_t g_pnachBlobBytes = 0;
static uint8_t g_pnachChunk[PNACH_CHUNK_BYTES] __attribute__((aligned(64)));

namespace
{
struct PnachDirItem
{
    uint32_t lba;
    uint32_t size;
    uint8_t depth;
    char relPrefix[64];
};

struct PnachElfCandidate
{
    uint32_t lba;
    uint32_t size;
    char relPath[96];
};

static uint32_t readLe32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int pnachJoinPath(char *out, size_t outSize, const char *base, const char *leaf)
{
    if (base == NULL || base[0] == '\0' || leaf == NULL || leaf[0] == '\0')
        return -1;
    size_t blen = strlen(base);
    int hasSep = (base[blen - 1] == '/' || base[blen - 1] == ':');
    int n = snprintf(out, outSize, "%s%s%s", base, hasSep ? "" : "/", leaf);
    return (n > 0 && (size_t)n < outSize) ? 0 : -1;
}

static int pnachDirExists(const char *base)
{
    char dirPath[256];
    if (pnachJoinPath(dirPath, sizeof(dirPath), base, "PATCHES") != 0)
        return 0;
    DIR *d = opendir(dirPath);
    if (d == NULL)
        return 0;
    closedir(d);
    return 1;
}

static int pnachReadExact(int fd, long long off, void *buf, size_t len)
{
    if (seekAny64(fd, off, SEEK_SET) < 0)
        return -1;
    uint8_t *dst = static_cast<uint8_t *>(buf);
    size_t done = 0;
    while (done < len) {
        int r = read(fd, dst + done, len - done);
        if (r <= 0)
            return -1;
        done += (size_t)r;
    }
    return 0;
}

static int pnachEndsWithCase(const char *s, const char *suffix)
{
    size_t slen = strlen(s);
    size_t xlen = strlen(suffix);
    if (slen < xlen)
        return 0;
    return strcasecmp(s + slen - xlen, suffix) == 0;
}

static int pnachLooksLikeSerial(const char *name)
{
    if (strlen(name) != 11)
        return 0;
    for (int i = 0; i < 4; i++) {
        if (!isalpha((unsigned char)name[i]))
            return 0;
    }
    if (name[4] != '_' || name[8] != '.')
        return 0;
    return isdigit((unsigned char)name[5]) && isdigit((unsigned char)name[6]) &&
           isdigit((unsigned char)name[7]) && isdigit((unsigned char)name[9]) &&
           isdigit((unsigned char)name[10]);
}

static void pnachMakeDashSerial(const char *src, char *out, size_t outSize)
{
    out[0] = '\0';
    if (src == NULL || strlen(src) != 11 || src[4] != '_' || src[8] != '.')
        return;
    snprintf(out, outSize, "%c%c%c%c-%c%c%c%c%c",
             (char)toupper((unsigned char)src[0]),
             (char)toupper((unsigned char)src[1]),
             (char)toupper((unsigned char)src[2]),
             (char)toupper((unsigned char)src[3]),
             src[5], src[6], src[7], src[9], src[10]);
}

static int pnachIsElfCandidate(const char *name, const char *relPath, uint32_t size, const char *startup)
{
    if (size < 64u || size > PNACH_MAX_ELF_BYTES)
        return 0;
    if (startup != NULL && startup[0] != '\0' &&
        (strcasecmp(relPath, startup) == 0 || strcasecmp(name, startup) == 0))
        return 1;
    if (pnachEndsWithCase(name, ".ELF"))
        return 1;
    if (pnachLooksLikeSerial(name))
        return 1;
    return 0;
}

static int pnachDiscoverIsoElfs(const char *isoPath, const char *startup, PnachElfCandidate *cands, int maxCands)
{
    int fd = open(isoPath, O_RDONLY);
    if (fd < 0)
        return 0;

    if (pnachReadExact(fd, (long long)PNACH_ISO_PVD_LBA * (long long)PNACH_ISO_SECTOR,
                       g_pnachChunk, PNACH_ISO_SECTOR) < 0) {
        close(fd);
        return 0;
    }
    if (g_pnachChunk[0] != 1 || memcmp(g_pnachChunk + 1, "CD001", 5) != 0) {
        close(fd);
        return 0;
    }

    uint32_t rootLba = readLe32(g_pnachChunk + 158);
    uint32_t rootSize = readLe32(g_pnachChunk + 166);
    if (rootLba == 0 || rootSize == 0) {
        close(fd);
        return 0;
    }

    PnachDirItem *queue = static_cast<PnachDirItem *>(malloc(sizeof(PnachDirItem) * PNACH_MAX_DIR_QUEUE));
    if (queue == NULL) {
        close(fd);
        return 0;
    }

    int qHead = 0, qTail = 0, candCount = 0;
    queue[qTail].lba = rootLba;
    queue[qTail].size = rootSize;
    queue[qTail].depth = 0;
    queue[qTail].relPrefix[0] = '\0';
    qTail++;

    while (qHead < qTail && candCount < maxCands) {
        PnachDirItem cur = queue[qHead++];
        for (uint32_t done = 0; done < cur.size && candCount < maxCands; done += PNACH_ISO_SECTOR) {
            if (pnachReadExact(fd, (long long)cur.lba * (long long)PNACH_ISO_SECTOR + (long long)done,
                               g_pnachChunk, PNACH_ISO_SECTOR) < 0)
                break;

            uint32_t left = cur.size - done;
            int limit = (left < PNACH_ISO_SECTOR) ? (int)left : (int)PNACH_ISO_SECTOR;
            int p = 0;
            while (p < limit && candCount < maxCands) {
                const uint8_t *rec = g_pnachChunk + p;
                int len = rec[0];
                if (len == 0)
                    break;
                if (len < 33 || p + len > limit)
                    break;
                int namelen = rec[32];
                if (33 + namelen > len)
                    break;

                int isSpecial = (namelen == 1 && (rec[33] == 0 || rec[33] == 1));
                if (!isSpecial && namelen > 0) {
                    char entryName[48];
                    int copyLen = 0;
                    while (copyLen < namelen && copyLen < (int)sizeof(entryName) - 1 && rec[33 + copyLen] != ';') {
                        entryName[copyLen] = (char)rec[33 + copyLen];
                        copyLen++;
                    }
                    entryName[copyLen] = '\0';

                    if (copyLen > 0) {
                        uint32_t extentLba = readLe32(rec + 2);
                        uint32_t extentSize = readLe32(rec + 10);
                        uint8_t flags = rec[25];

                        if (flags & 0x02) {
                            if (cur.depth < PNACH_MAX_DIR_DEPTH && qTail < PNACH_MAX_DIR_QUEUE && extentLba > 0 && extentSize > 0) {
                                int n = snprintf(queue[qTail].relPrefix, sizeof(queue[qTail].relPrefix), "%s%s\\",
                                                 cur.relPrefix, entryName);
                                if (n > 0 && n < (int)sizeof(queue[qTail].relPrefix)) {
                                    queue[qTail].lba = extentLba;
                                    queue[qTail].size = extentSize;
                                    queue[qTail].depth = (uint8_t)(cur.depth + 1);
                                    qTail++;
                                }
                            }
                        } else {
                            char relPath[96];
                            int n = snprintf(relPath, sizeof(relPath), "%s%s", cur.relPrefix, entryName);
                            if (n > 0 && n < (int)sizeof(relPath) &&
                                pnachIsElfCandidate(entryName, relPath, extentSize, startup)) {
                                cands[candCount].lba = extentLba;
                                cands[candCount].size = extentSize;
                                snprintf(cands[candCount].relPath, sizeof(cands[candCount].relPath), "%s", relPath);
                                candCount++;
                            }
                        }
                    }
                }
                p += len;
            }
        }
    }

    free(queue);
    close(fd);
    return candCount;
}

static int pnachComputeElfCrc(const char *isoPath, uint32_t lba, uint32_t size, uint32_t *outCrc)
{
    int fd = open(isoPath, O_RDONLY);
    if (fd < 0)
        return -1;

    uint32_t magic = 0;
    if (pnachReadExact(fd, (long long)lba * (long long)PNACH_ISO_SECTOR, g_pnachChunk, 4) < 0) {
        close(fd);
        return -1;
    }
    memcpy(&magic, g_pnachChunk, 4);
    if (g_pnachChunk[0] != 0x7F || g_pnachChunk[1] != 'E' || g_pnachChunk[2] != 'L' || g_pnachChunk[3] != 'F') {
        close(fd);
        return -1;
    }
    (void)magic;

    uint32_t crc = pnachElfCrcInit();
    long long baseOff = (long long)lba * (long long)PNACH_ISO_SECTOR;
    uint32_t done = 0;
    while (done < size) {
        size_t chunk = size - done;
        if (chunk > sizeof(g_pnachChunk))
            chunk = sizeof(g_pnachChunk);
        if (pnachReadExact(fd, baseOff + (long long)done, g_pnachChunk, chunk) < 0) {
            close(fd);
            return -1;
        }
        crc = pnachElfCrcUpdate(crc, g_pnachChunk, chunk);
        done += (uint32_t)chunk;
    }

    close(fd);
    *outCrc = crc;
    return 0;
}

static char *pnachReadLooseFile(const char *baseDir, const char *filename, size_t *outLen)
{
    if (baseDir == NULL || baseDir[0] == '\0' || filename == NULL || filename[0] == '\0')
        return NULL;

    char sub[128], full[256];
    snprintf(sub, sizeof(sub), "PATCHES/%s", filename);
    if (pnachJoinPath(full, sizeof(full), baseDir, sub) != 0)
        return NULL;

    int fd = open(full, O_RDONLY);
    if (fd < 0)
        return NULL;

    s64 sz = seekAny64(fd, 0, SEEK_END); // the file can be on a memory card
    if (sz <= 0 || (u64)sz > PNACH_MAX_FILE_BYTES) {
        close(fd);
        return NULL;
    }

    size_t len = (size_t)sz;
    char *buf = static_cast<char *>(malloc(len + 1u));
    if (buf == NULL) {
        close(fd);
        return NULL;
    }
    if (pnachReadExact(fd, 0, buf, len) < 0) {
        free(buf);
        close(fd);
        return NULL;
    }
    close(fd);
    buf[len] = '\0';
    *outLen = len;
    return buf;
}

static char *pnachReadFromTar(const char *filename, size_t *outLen)
{
    const TarEntryBase *entry = tarFind(TAR_KIND_PATCHES, filename);
    if (entry == NULL || entry->rawSize == 0 || entry->rawSize > PNACH_MAX_FILE_BYTES)
        return NULL;

    size_t len = (size_t)entry->rawSize;
    char *buf = static_cast<char *>(malloc(len + 1u));
    if (buf == NULL)
        return NULL;
    if (tarRead(TAR_KIND_PATCHES, entry, buf, entry->rawSize) != entry->rawSize) {
        free(buf);
        return NULL;
    }
    buf[len] = '\0';
    *outLen = len;
    return buf;
}

static char *pnachReadCandidate(const char *prefix, const char *mcDir, const char *filename, size_t *outLen)
{
    char *buf = pnachReadLooseFile(prefix, filename, outLen);
    if (buf != NULL)
        return buf;
    buf = pnachReadFromTar(filename, outLen);
    if (buf != NULL)
        return buf;
    if (mcDir != NULL && mcDir[0] != '\0' && (prefix == NULL || strcmp(prefix, mcDir) != 0))
        buf = pnachReadLooseFile(mcDir, filename, outLen);
    return buf;
}

static void pnachTryApplyNames(const char *prefix, const char *mcDir, const char *relPath,
                               const char *const *names, int nameCount, pnach_entry_t *entries)
{
    for (int i = 0; i < nameCount; i++) {
        if (names[i] == NULL || names[i][0] == '\0')
            continue;
        size_t len = 0;
        char *buf = pnachReadCandidate(prefix, mcDir, names[i], &len);
        if (buf == NULL)
            continue;

        pnach_stats_t stats;
        int parsed = pnachParseBuffer(buf, len, entries, PNACH_MAX_PARSE_ENTRIES, &stats);
        free(buf);
        if (parsed <= 0) {
            LOG("PNACH: %s (%s) matched %s but contained 0 EE patches\n", names[i], relPath, relPath);
            return;
        }

        size_t avail = sizeof(g_pnachBlob) - g_pnachBlobBytes;
        size_t packed = pnachPackBlock(g_pnachBlob + g_pnachBlobBytes, avail, relPath, entries, parsed);
        if (packed == 0) {
            LOG("PNACH: %s (%s): 0 boot/both ops packed (parsed %d, skipped %d)\n",
                names[i], relPath, parsed, stats.skipped);
            return;
        }
        g_pnachBlobBytes += packed;
        LOG("PNACH: loaded %s -> %s (%d parsed, %u blob bytes used, %d skipped)\n",
            names[i], relPath, parsed, (unsigned int)g_pnachBlobBytes, stats.skipped);
        return;
    }
}

} // namespace

void pnachClearBlob(void)
{
    g_pnachBlobBytes = 0;
    memset(g_pnachBlob, 0, sizeof(uint32_t));
}

const void *pnachGetBlob(size_t *outBytes)
{
    if (g_pnachBlobBytes == 0) {
        if (outBytes != NULL)
            *outBytes = 0;
        return NULL;
    }
    if (outBytes != NULL)
        *outBytes = g_pnachBlobBytes + sizeof(uint32_t);
    return g_pnachBlob;
}

int sbLoadPnachPatches(const char *prefix, const char *isoPath, const char *startup, config_set_t *configSet)
{
    (void)configSet;
    pnachClearBlob();

    if (!GetPnachEnabled())
        return 0;

    const char *mcDir = (gBaseMCDir != NULL && gBaseMCDir[0] != '\0') ? gBaseMCDir : NULL;
    int hasPrefix = (prefix != NULL && prefix[0] != '\0') ? pnachDirExists(prefix) : 0;
    int hasMc = (mcDir != NULL) ? pnachDirExists(mcDir) : 0;
    tarClose(TAR_KIND_PATCHES); // look again at every start: a drive or share may have come since
    int hasTar = (tarLoadFromAnyDevice(TAR_KIND_PATCHES) == 0);
    if (!hasPrefix && !hasMc && !hasTar)
        return 0;

    pnach_entry_t *entries = static_cast<pnach_entry_t *>(malloc(sizeof(pnach_entry_t) * PNACH_MAX_PARSE_ENTRIES));
    if (entries == NULL)
        return 0;

    char bootDash[24];
    pnachMakeDashSerial(startup, bootDash, sizeof(bootDash));

    int scannedIso = 0;
    if (isoPath != NULL && isoPath[0] != '\0') {
        PnachElfCandidate *cands = static_cast<PnachElfCandidate *>(malloc(sizeof(PnachElfCandidate) * PNACH_MAX_ELF_CANDIDATES));
        if (cands != NULL) {
            int candCount = pnachDiscoverIsoElfs(isoPath, startup, cands, PNACH_MAX_ELF_CANDIDATES);
            if (candCount > 0)
                scannedIso = 1;
            for (int i = 0; i < candCount; i++) {
                uint32_t crc = 0;
                if (pnachComputeElfCrc(isoPath, cands[i].lba, cands[i].size, &crc) < 0)
                    continue;

                char n0[64], n1[64], n2[64], n3[64], n4[64], n5[64];
                n0[0] = n1[0] = n2[0] = n3[0] = '\0';
                if (bootDash[0] != '\0') {
                    snprintf(n0, sizeof(n0), "%s_%08X.pnach", bootDash, (unsigned int)crc);
                    snprintf(n1, sizeof(n1), "%s_%08x.pnach", bootDash, (unsigned int)crc);
                }
                if (startup != NULL && startup[0] != '\0') {
                    snprintf(n2, sizeof(n2), "%s_%08X.pnach", startup, (unsigned int)crc);
                    snprintf(n3, sizeof(n3), "%s_%08x.pnach", startup, (unsigned int)crc);
                }
                snprintf(n4, sizeof(n4), "%08X.pnach", (unsigned int)crc);
                snprintf(n5, sizeof(n5), "%08x.pnach", (unsigned int)crc);
                const char *names[6] = {n0, n1, n2, n3, n4, n5};
                pnachTryApplyNames(prefix, mcDir, cands[i].relPath, names, 6, entries);
            }
            free(cands);
        }
    }

    if (!scannedIso && startup != NULL && startup[0] != '\0') {
        char n0[64], n1[64];
        n0[0] = n1[0] = '\0';
        snprintf(n0, sizeof(n0), "%s.pnach", startup);
        if (bootDash[0] != '\0')
            snprintf(n1, sizeof(n1), "%s.pnach", bootDash);
        const char *names[2] = {n0, n1};
        pnachTryApplyNames(prefix, mcDir, startup, names, 2, entries);
    }

    free(entries);
    return 0;
}
