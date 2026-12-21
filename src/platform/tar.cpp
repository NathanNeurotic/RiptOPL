// Lazy .tar archive loader (ART/CFG/CHT). Ported from wOPL (author: mystyq).
//
// Plain uncompressed ustar (512-byte blocks). For each kind a single archive holds every
// game's files for a device (ART/art.tar of <GAMEID>_<suffix>.png, etc.). The header table is
// indexed ONCE per session (and persisted to a sidecar *_cache.bin keyed on the tar size, so cold
// boots skip the scan); file bodies are read open->seek->read->close per request, keeping NO fds
// open (avoids the EE/IOP fd-desync wOPL hit). POSIX IO only -- matches the EE-side newlib convention.
//
// ART is gated by gEnableArtTar (default OFF). THM, CHT and PATCHES also use this engine;
// CFG retains its index/read support. An absent archive is marked inactive to avoid repeat probes.

#include "include/ps2sdkapi_compat.h"
#include <stdio.h>
#include <malloc.h>
#include <fcntl.h>
#include <string.h>

#include "include/tar.h"
#include "include/raii.h"
#include "include/sema_lock.h"
#include "include/seek64.h"
#include "include/ioman.h" // LOG -- this engine shipped with ZERO tracing, which made every "art.tar
                           // doesn't work" report unfalsifiable (the CHT path announces its hit at
                           // supportbase.c; ART said nothing at all).

typedef struct
{
    const char *prefix;
    const char *mountRoot;
} TarDevice;

typedef struct
{
    const char *relPath;
    const char *cacheName;
    u32 entrySize;
} TarKindInfo;

// Probe order (first device that has the archive wins). Widened vs wOPL to RiptOPL's mounts:
// all 8 BDM mass slots, both MMCE slots, the internal HDD (its mounted pfs0: data home), and SMB.
static const TarDevice gDevices[] = {
    {"mass0:", "mass0:/"},
    {"mass1:", "mass1:/"},
    {"mass2:", "mass2:/"},
    {"mass3:", "mass3:/"},
    {"mass4:", "mass4:/"},
    {"mass5:", "mass5:/"},
    {"mass6:", "mass6:/"},
    {"mass7:", "mass7:/"},
    {"mmce0:", "mmce0:/"},
    {"mmce1:", "mmce1:/"},
    // The internal HDD is reached through its mounted PFS data home only. hdd0: is the raw APA
    // partition namespace, not a filesystem: probing it walks the whole partition table per lookup,
    // and any create there would be an APA partition create (refused by the driver since 2026-09).
    {"pfs0:", "pfs0:/"},
    {"smb0:", "smb0:/"},
    {NULL, NULL}};

static const TarKindInfo gTarInfo[TAR_KIND_MAX] = {
    {"ART/art.tar", "art_cache.bin", sizeof(TarEntryArt)},
    {"CFG/cfg.tar", "cfg_cache.bin", sizeof(TarEntryCfg)},
    {"CHT/cht.tar", "cht_cache.bin", sizeof(TarEntryCht)},
    {NULL, NULL, sizeof(TarEntryTheme)}, // THM: loaded by path only (tarLoadFile), no cache
    {"PATCHES/patches.tar", "patches_cache.bin", sizeof(TarEntryPatch)}};

static void *s_index[TAR_KIND_MAX] = {};
static u32 s_count[TAR_KIND_MAX] = {};
static u32 s_cap[TAR_KIND_MAX] = {};
static const TarDevice *s_dev[TAR_KIND_MAX] = {};
static int s_inactive[TAR_KIND_MAX] = {};
// GUI-thread lookahead reads this while the ART worker may be building the index. A non-NULL
// s_index is not enough: tarParseFile publishes entries incrementally while the sweep is running.
static volatile int s_sweepComplete[TAR_KIND_MAX] = {};
static char s_exactPath[TAR_KIND_MAX][256] = {};
static int s_isExact[TAR_KIND_MAX] = {};
// Generic ART state is shared by the GUI invalidation path and the art worker. Lookahead must hold
// this semaphore from its source check through the read so invalidation cannot free the index or
// replace its device between those operations.
static int s_tarSema = -1;
static volatile int s_tarSemaInit = 0;

static void tarEnsureSema(void)
{
    if (s_tarSema >= 0)
        return;

    // The first lookahead can arrive from either the GUI or the art worker. Use a tiny one-time
    // CAS gate instead of taking the semaphore before it exists. Once published, all state access
    // is serialized by s_tarSema itself.
    if (__sync_bool_compare_and_swap(&s_tarSemaInit, 0, 1)) {
        ee_sema_t sema;
        sema.option = sema.attr = 0;
        sema.init_count = 1;
        sema.max_count = 1;
        s_tarSema = CreateSema(&sema);
        __sync_synchronize();
        s_tarSemaInit = 2;
    } else {
        while (s_tarSemaInit == 1)
            ;
    }
}

static const char *stripFolderPrefix(const char *name)
{
    if (!strncasecmp(name, "./", 2))
        name += 2;
    if (!strncasecmp(name, "ART/", 4) || !strncasecmp(name, "CFG/", 4) || !strncasecmp(name, "CHT/", 4))
        name += 4;
    else if (!strncasecmp(name, "PATCHES/", 8))
        name += 8;
    return name;
}

static const unsigned char s_zeroBlock[TAR_BLOCK_SIZE] __attribute__((aligned(64))) = {0};

static u64 parseOctal(const char *s, int len)
{
    u64 val = 0;
    for (int i = 0; i < len; i++) {
        char c = s[i];
        if (c < '0' || c > '7')
            break;
        val = (val << 3) + (u64)(c - '0');
    }
    return val;
}

static int isZeroBlock(const unsigned char header[TAR_BLOCK_SIZE])
{
    return memcmp(header, s_zeroBlock, TAR_BLOCK_SIZE) == 0;
}

static void tarCloseInternal(TarKind kind)
{
    if (s_index[kind]) {
        free(s_index[kind]);
        s_index[kind] = NULL;
    }
    s_count[kind] = 0;
    s_cap[kind] = 0;
    s_dev[kind] = NULL;
    s_sweepComplete[kind] = 0;
    s_exactPath[kind][0] = '\0';
    s_isExact[kind] = 0;
}

static int buildTarPath(const TarDevice *dev, TarKind kind, char *out, int outSize)
{
    if (dev == NULL || gTarInfo[kind].relPath == NULL) // s_dev is NULL if a kind was populated via tarLoadFile (no
        return -1;                                     // re-open device); THM has no per-device archive

    int len = snprintf(out, outSize, "%s%s", dev->mountRoot, gTarInfo[kind].relPath);

    return (len > 0 && len < outSize) ? 0 : -1;
}

static int tarReadCache(const char *cachePath, const char *tarPath, TarKind kind)
{
    raii::UniqueFd fd(open(cachePath, O_RDONLY));
    if (!fd)
        return -1;

    struct stat stCache;
    if (fstat(fd.get(), &stCache) < 0)
        return -1;

    int fileSize = stCache.st_size;
    if (fileSize < (int)sizeof(TarCacheHeader))
        return -1;

    // Read the header on its own, then the entries straight into the block that becomes the index.
    // (This used to read the whole file into one block, allocate a second and copy across, so both
    // were held at once.)
    TarCacheHeader header;
    if (read(fd.get(), &header, sizeof(header)) != (int)sizeof(header))
        return -1;
    const TarCacheHeader *hdr = &header;

    if (memcmp(hdr->magic, ARC_MAGIC, 4) != 0 || hdr->version != (kind == TAR_KIND_ART ? ARC_ART_VERSION : ARC_VERSION))
        return -1;

    struct stat stTar;
    if (stat(tarPath, &stTar) < 0 || (u64)stTar.st_size != hdr->tarSize)
        return -1;

    u32 entrySize = gTarInfo[kind].entrySize;
    // Guard a corrupt/hostile entryCount: validate by DIVISION so entryCount * entrySize can
    // never overflow u32. Without this an overflowed product slips past the size check, malloc
    // and read use the wrapped (small) size, yet s_count keeps the huge original count -- and
    // tarFind then walks that many entrySize-strides off the small allocation (OOB read).
    if (entrySize == 0)
        return -1;
    u32 maxEntries = (u32)(fileSize - (int)sizeof(TarCacheHeader)) / entrySize;
    if (hdr->entryCount > maxEntries)
        return -1;

    int entryBytes = (int)(hdr->entryCount * entrySize);
    raii::UniqueMalloc<void> entries(memalign(64, entryBytes > 0 ? entryBytes : 1)); // an empty index is still a valid cache
    if (!entries)
        return -1;

    if (read(fd.get(), entries.get(), entryBytes) != entryBytes)
        return -1;
    fd.reset();

    // The live parser caps every rawSize at MAX_FILE_SIZE (the tar.h invariant); a corrupt cache could
    // carry a larger value. Reject such a cache so the caller re-parses the tar (which re-caps and
    // rewrites a clean cache) instead of trusting an out-of-range size downstream.
    for (u32 i = 0; i < hdr->entryCount; i++) {
        TarEntryBase *e = (TarEntryBase *)((unsigned char *)entries.get() + entrySize * i);
        if (e->rawSize > MAX_FILE_SIZE)
            return -1;
    }

    s_count[kind] = hdr->entryCount;
    s_cap[kind] = hdr->entryCount;
    s_index[kind] = entries.release();
    return 0;
}

static int tarWriteCache(const char *cachePath, const char *tarPath, TarKind kind)
{
    struct stat stTar;
    if (stat(tarPath, &stTar) < 0)
        return -1;

    TarCacheHeader hdr;
    memcpy(hdr.magic, ARC_MAGIC, 4);
    hdr.version = kind == TAR_KIND_ART ? ARC_ART_VERSION : ARC_VERSION;
    hdr.tarSize = stTar.st_size;
    hdr.entryCount = s_count[kind];

    raii::UniqueFd fd(open(cachePath, O_WRONLY | O_CREAT | O_TRUNC, 0666));
    if (!fd)
        return -1;

    if (write(fd.get(), &hdr, sizeof(hdr)) != (int)sizeof(hdr))
        return -1;

    u32 entrySize = gTarInfo[kind].entrySize;
    u32 totalSize = entrySize * s_count[kind];
    if (totalSize > 0 && write(fd.get(), s_index[kind], totalSize) != (int)totalSize)
        return -1;

    return 0;
}

static int tarParseFile(TarKind kind, const char *path)
{
    // No stat() existence probe here. It was pure redundancy -- the caller has already proven the file
    // OPENS, and this function opens it again below -- but its failure latched s_inactive[kind], which is
    // a process-wide, write-once kill switch with no live way to clear it. Any device driver where open()
    // succeeds but stat() fails therefore killed art.tar for the whole session with the archive sitting
    // right there. Let the open() below be the single arbiter of existence.
    char dirPath[256];
    strncpy(dirPath, path, sizeof(dirPath));
    dirPath[sizeof(dirPath) - 1] = '\0';

    for (int i = strlen(dirPath) - 1; i >= 0; i--)
        if (dirPath[i] == '/') {
            dirPath[i + 1] = '\0';
            break;
        }

    char fullCachePath[256];
    const char *cacheName = gTarInfo[kind].cacheName;
    snprintf(fullCachePath, sizeof(fullCachePath), "%s%s", dirPath, cacheName ? cacheName : "");

    if (cacheName && tarReadCache(fullCachePath, path, kind) == 0)
        return 0;

    raii::UniqueFd fd(open(path, O_RDONLY));
    if (!fd)
        return -1;

    free(s_index[kind]);
    s_index[kind] = NULL;
    s_count[kind] = 0;
    s_cap[kind] = 0;

    // Any early return below leaves NO index behind (a half-built one must never be served).
    bool indexed = false;
    auto dropIndexOnFailure = raii::scopeExit([&] {
        if (!indexed) {
            free(s_index[kind]);
            s_index[kind] = NULL;
            s_count[kind] = 0;
            s_cap[kind] = 0;
        }
    });

    u32 entrySize = gTarInfo[kind].entrySize;
    if (entrySize <= sizeof(TarEntryBase) + 1)
        return -1;

    u32 nameMax = entrySize - sizeof(TarEntryBase) - 1;

    while (1) {
        unsigned char header[TAR_BLOCK_SIZE] __attribute__((aligned(64)));
        int r = read(fd.get(), header, TAR_BLOCK_SIZE);
        if (r == 0)
            break;

        if (r < 0)
            return -1;
        if (r != TAR_BLOCK_SIZE)
            return -1;

        // Do NOT stop at the first end-of-archive marker. A tar EOF marker is a run of zero
        // blocks, and a CONCATENATED art.tar (a covers pack + a BG pack + a SCR pack merged with
        // cat / copy /b, which is how these packs are actually distributed) carries one MID-FILE.
        // Breaking here indexed only the FIRST member and silently dropped every entry after it --
        // in practice every _BG/_SCR/_SCR2, while the covers in the first member kept working.
        // This is GNU tar's --ignore-zeros semantics. The scan now ends only at a real EOF (the
        // read()==0 above); trailing padding on a well-formed archive costs a few extra 512-byte
        // reads. Note the ordering tell: within one game "_BG" sorts BEFORE "_COV", so a single
        // truncated archive would have lost COVERS first -- covers surviving is only possible if
        // they sit in an earlier concatenated member.
        if (isZeroBlock(header))
            continue;

        char typeflag = (char)header[156];
        u64 rawSize = parseOctal((char *)header + 124, 12);
        u64 paddedSize = ((rawSize + 511) / 512) * 512;
        // too big to serve -> don't index it. A theme's bgm.ogg streams from the archive, so THM keeps any u32 size.
        int oversized = (rawSize > (kind == TAR_KIND_THM ? 0xFFFFFFFFull : (u64)MAX_FILE_SIZE));

        if (typeflag != '\0' && typeflag != '0') {
            // Skip directory or non-file entries (e.g. typeflag '5')
            if (seekAny64(fd.get(), (long long)paddedSize, SEEK_CUR) < 0)
                return -1;
            continue;
        }

        long long dataOffset = seekAny64(fd.get(), 0, SEEK_CUR);
        if (dataOffset < 0)
            return -1;

        if (oversized) {
            LOG("TAR skip oversized entry (%lu bytes > %d) in %s\n", (unsigned long)rawSize, MAX_FILE_SIZE, path);
            if (seekAny64(fd.get(), (long long)paddedSize, SEEK_CUR) < 0)
                return -1;
            continue;
        }

        if (s_count[kind] >= s_cap[kind]) {
            u32 newCap = s_cap[kind] ? (s_cap[kind] + 64) : 64;
            void *newIndex = realloc(s_index[kind], entrySize * newCap);
            if (!newIndex)
                return -1;
            s_index[kind] = newIndex;
            s_cap[kind] = newCap;
        }

        char *entry = (char *)s_index[kind] + entrySize * s_count[kind];
        TarEntryBase *base = (TarEntryBase *)entry;
        base->offset = dataOffset;
        base->rawSize = rawSize;
        base->paddedSize = paddedSize;

        // Parse full USTAR path from 100-byte name (offset 0) and 155-byte prefix (offset 345)
        char nameBuf[101];
        memcpy(nameBuf, header, 100);
        nameBuf[100] = '\0';
        for (int i = 99; i >= 0; i--) {
            if (nameBuf[i] == ' ')
                nameBuf[i] = '\0';
            else if (nameBuf[i] != '\0')
                break;
        }

        char prefix[156];
        memcpy(prefix, header + 345, 155);
        prefix[155] = '\0';
        for (int i = 154; i >= 0; i--) {
            if (prefix[i] == ' ')
                prefix[i] = '\0';
            else if (prefix[i] != '\0')
                break;
        }

        char fullPath[256];
        if (prefix[0] != '\0')
            snprintf(fullPath, sizeof(fullPath), "%s/%s", prefix, nameBuf);
        else
            snprintf(fullPath, sizeof(fullPath), "%s", nameBuf);
        fullPath[sizeof(fullPath) - 1] = '\0';

        // Canonical filename normalization: strip leading directory prefixes
        const char *cleanName = stripFolderPrefix(fullPath);
        // A theme archive made from the folder itself ("tar cf thm_X.tar thm_X"): its files as if at the top.
        if (kind == TAR_KIND_THM && !strncasecmp(cleanName, "thm_", 4) && strchr(cleanName, '/') != NULL)
            cleanName = strchr(cleanName, '/') + 1;

        // ART requests use a basename. Preserve a complete supported name instead of
        // truncating it into a different key (which could produce an incorrect exact match).
        if (kind == TAR_KIND_ART && strlen(cleanName) > nameMax) {
            const char *basename = strrchr(cleanName, '/');
            if (basename != NULL)
                cleanName = basename + 1;
            if (strlen(cleanName) > nameMax) {
                if (seekAny64(fd.get(), (long long)paddedSize, SEEK_CUR) < 0)
                    return -1;
                continue;
            }
        }
        char *fname = entry + sizeof(TarEntryBase);
        strncpy(fname, cleanName, nameMax);
        fname[nameMax] = '\0'; // the name field is nameMax + 1 bytes (see TarEntry*::filename)

        s_count[kind]++;

        if (seekAny64(fd.get(), (long long)paddedSize, SEEK_CUR) < 0)
            return -1;
    }

    // A successfully scanned empty archive is still a valid index, just like an empty sidecar.
    if (s_index[kind] == NULL) {
        s_index[kind] = malloc(1);
        if (s_index[kind] == NULL)
            return -1;
    }
    indexed = true;
    fd.reset();
    if (cacheName)
        tarWriteCache(fullCachePath, path, kind);
    return 0;
}

// Load ONE named archive, bypassing the multi-device sweep. Three invariants this has to hold, each
// of which was violated by the first cut and each of which fails SILENTLY:
//
//  1. LOAD-ONCE. The generic path is load-once by construction -- tarFind*() only sweeps when the
//     index is empty -- but this entry point re-parsed unconditionally, so the exact (HDD) path paid
//     a full open + index read for EVERY cover instead of once per archive. The index is keyed by
//     path and immutable for its lifetime, so holding the same path is a no-op.
//  2. NO INDEX SURVIVES A FAILURE. tarParseFile()'s open() failure returns BEFORE the free() that
//     resets the index, so a failed exact load used to leave the PREVIOUS archive's index in place
//     with s_isExact cleared. tarFind*() then saw a populated index, skipped tarLoadFromAnyDevice()
//     forever, searched the wrong archive, and every read failed on the NULL s_dev -- i.e. one HDD
//     home with no art.tar killed archive art on every other device for the rest of the session.
//  3. THE "NO ARCHIVE ANYWHERE" LATCH IS NOT OURS TO CLEAR. s_inactive belongs to the generic sweep;
//     clearing it here re-armed a full device probe (a failed open costs seconds on USB) after every
//     exact load. Only tarClose()/tarInvalidate() may clear it.
int tarLoadFile(TarKind kind, const char *path)
{
    if (s_isExact[kind] && s_index[kind] != NULL &&
        strcmp(s_exactPath[kind], path) == 0)
        return 0;

    tarCloseInternal(kind);

    s_isExact[kind] = 1;
    int r = tarParseFile(kind, path);
    if (r == 0)
        snprintf(s_exactPath[kind], sizeof(s_exactPath[kind]), "%s", path);
    else
        tarCloseInternal(kind);

    return r;
}

int tarLoadFromAnyDevice(TarKind kind)
{
    // Exact HDD tar occupies the same TAR_KIND_ART slot; generic sweep must
    // discard it so USB/SMB etc. do not search the HDD archive.
    if (s_isExact[kind])
        tarCloseInternal(kind);

    if (s_inactive[kind])
        return -1; // The previous full sweep already proved no archive exists.

    if (s_index[kind] && s_dev[kind]) {
        char tarPath[256];
        // Reuse only a fully published index. A partially built index must never be served.
        if (s_sweepComplete[kind] &&
            buildTarPath(s_dev[kind], kind, tarPath, sizeof(tarPath)) == 0) {
            if (raii::UniqueFd probe {open(tarPath, O_RDONLY)})
                return 0;
        }
        tarCloseInternal(kind);
    }

    // From here until the final store below, a GUI-thread lookahead must use loose files only.
    s_sweepComplete[kind] = 0;
    int found = 0;

    for (int i = 0; gDevices[i].prefix; i++) {
        const TarDevice *dev = &gDevices[i];

        char tarPath[256];
        if (buildTarPath(dev, kind, tarPath, sizeof(tarPath)) < 0)
            continue;

        if (!raii::UniqueFd(open(tarPath, O_RDONLY))) // probe only; closed at the end of the full-expression
            continue;

        s_dev[kind] = dev;
        if (tarParseFile(kind, tarPath) == 0) {
            LOG("TAR indexed %s (%u entries)\n", tarPath, (unsigned int)s_count[kind]);
            found = 1;
            break;
        }
        LOG("TAR parse FAILED for %s -- trying the next device\n", tarPath);

        tarCloseInternal(kind);
    }

    // Latch: no archive on any device -> stop probing for the rest of the session (this is what makes
    // the loader cheap by default on setups that ship no .tar -- one failed open per device, then zero).
    // It is write-once and process-wide, so LOG it: a silent latch made every HW report unfalsifiable.
    if (!found) {
        LOG("TAR no archive found for kind %d -- probing disabled for this session\n", (int)kind);
        s_inactive[kind] = 1;
    }

    // Publish completion only after the index (or the no-archive latch) is final.
    s_sweepComplete[kind] = 1;
    return found ? 0 : -1;
}

int tarClose(TarKind kind)
{
    tarCloseInternal(kind);
    s_inactive[kind] = 0;
    return 0;
}

TarEntryBase *tarFind(TarKind kind, const char *filename)
{
    if (s_isExact[kind])
        tarCloseInternal(kind);

    if (s_inactive[kind])
        return NULL;

    if (!s_index[kind])
        if (tarLoadFromAnyDevice(kind) < 0)
            return NULL;

    const char *queryClean = stripFolderPrefix(filename);

    u32 entrySize = gTarInfo[kind].entrySize;
    char *base = (char *)s_index[kind];

    for (u32 i = 0; i < s_count[kind]; i++) {
        char *entry = base + entrySize * i;
        char *fname = entry + sizeof(TarEntryBase);

        if (strcasecmp(fname, filename) == 0 || strcasecmp(fname, queryClean) == 0)
            return (TarEntryBase *)entry;

        const char *baseFname = strrchr(fname, '/');
        baseFname = baseFname ? baseFname + 1 : fname;
        if (strcasecmp(baseFname, queryClean) == 0)
            return (TarEntryBase *)entry;
    }

    return NULL;
}

TarEntryBase *tarFindPrefix(TarKind kind, const char *prefix)
{
    if (s_isExact[kind])
        tarCloseInternal(kind);

    if (s_inactive[kind])
        return NULL;

    if (!s_index[kind])
        if (tarLoadFromAnyDevice(kind) < 0)
            return NULL;

    size_t prefixLen = strlen(prefix);
    u32 entrySize = gTarInfo[kind].entrySize;
    char *base = (char *)s_index[kind];

    for (u32 i = 0; i < s_count[kind]; i++) {
        char *entry = base + entrySize * i;
        char *fname = entry + sizeof(TarEntryBase);

        const char *baseFname = strrchr(fname, '/');
        baseFname = baseFname ? baseFname + 1 : fname;

        if (strncasecmp(baseFname, prefix, prefixLen) == 0)
            return (TarEntryBase *)entry;
    }

    return NULL;
}

TarEntryBase *tarFindExact(TarKind kind, const char *filename)
{
    if (!s_isExact[kind] || !s_index[kind] || s_count[kind] == 0)
        return NULL;
    const char *queryClean = stripFolderPrefix(filename);
    u32 entrySize = gTarInfo[kind].entrySize;
    char *base = (char *)s_index[kind];
    for (u32 i = 0; i < s_count[kind]; i++) {
        char *entry = base + entrySize * i;
        char *fname = entry + sizeof(TarEntryBase);
        if (strcasecmp(fname, filename) == 0 || strcasecmp(fname, queryClean) == 0)
            return (TarEntryBase *)entry;
        const char *baseFname = strrchr(fname, '/');
        baseFname = baseFname ? baseFname + 1 : fname;
        if (strcasecmp(baseFname, queryClean) == 0)
            return (TarEntryBase *)entry;
    }
    return NULL;
}

TarEntryBase *tarFindPrefixExact(TarKind kind, const char *prefix)
{
    if (!s_isExact[kind] || !s_index[kind] || s_count[kind] == 0)
        return NULL;
    size_t prefixLen = strlen(prefix);
    u32 entrySize = gTarInfo[kind].entrySize;
    char *base = (char *)s_index[kind];
    for (u32 i = 0; i < s_count[kind]; i++) {
        char *entry = base + entrySize * i;
        char *fname = entry + sizeof(TarEntryBase);
        const char *baseFname = strrchr(fname, '/');
        baseFname = baseFname ? baseFname + 1 : fname;
        if (strncasecmp(baseFname, prefix, prefixLen) == 0)
            return (TarEntryBase *)entry;
    }
    return NULL;
}

u32 tarRead(TarKind kind, const TarEntryBase *entry, void *dst, u32 dstSize)
{
    if (!entry || dstSize < entry->rawSize)
        return 0;

    char tarPath[256];
    if (s_isExact[kind] && s_exactPath[kind][0] != '\0') {
        snprintf(tarPath, sizeof(tarPath), "%s", s_exactPath[kind]);
    } else {
        if (s_inactive[kind])
            return 0;
        if (buildTarPath(s_dev[kind], kind, tarPath, sizeof(tarPath)) < 0)
            return 0;
    }

    raii::UniqueFd fd(open(tarPath, O_RDONLY));
    if (!fd)
        return 0;

    if (entry->offset > 0x7fffffffffffffffULL)
        return 0;
    long long at = seekAny64(fd.get(), (long long)entry->offset, SEEK_SET);
    if (at < 0 || (u64)at != entry->offset)
        return 0;

    u32 total = 0;
    while (total < entry->rawSize) {
        int r = read(fd.get(), (unsigned char *)dst + total, entry->rawSize - total);
        if (r <= 0)
            return 0;
        total += r;
    }

    return total;
}

void tarInvalidate(TarKind kind)
{
    if ((unsigned int)kind >= TAR_KIND_MAX)
        return;
    tarEnsureSema();
    raii::SemaLock lock(s_tarSema);
    tarCloseInternal(kind);
    s_inactive[kind] = 0;
}

const char *tarGetDevicePrefix(TarKind kind)
{
    return s_dev[kind] ? s_dev[kind]->prefix : NULL;
}

static int tarCanUseForLookaheadUnlocked(TarKind kind, const char *sourcePrefix)
{
    const char *archivePrefix;
    const char *archiveColon;
    const char *sourceColon;
    size_t archiveLen, sourceLen;

    if ((unsigned int)kind >= TAR_KIND_MAX || s_isExact[kind] || !s_sweepComplete[kind])
        return 0; // Exact-path, uninitialized and partially indexed states are not safe.
    if (s_inactive[kind])
        return 1; // The completed generic sweep found no archive on any device.
    if (s_index[kind] == NULL || s_dev[kind] == NULL || sourcePrefix == NULL)
        return 0;

    archivePrefix = s_dev[kind]->prefix;
    archiveColon = strchr(archivePrefix, ':');
    sourceColon = strchr(sourcePrefix, ':');
    if (archiveColon == NULL || sourceColon == NULL)
        return 0;

    archiveLen = (size_t)(archiveColon - archivePrefix + 1);
    sourceLen = (size_t)(sourceColon - sourcePrefix + 1);
    return archiveLen == sourceLen && strncmp(archivePrefix, sourcePrefix, archiveLen) == 0;
}

int tarCanUseForLookahead(TarKind kind, const char *sourcePrefix)
{
    if ((unsigned int)kind >= TAR_KIND_MAX)
        return 0;
    tarEnsureSema();
    raii::SemaLock lock(s_tarSema);
    return tarCanUseForLookaheadUnlocked(kind, sourcePrefix);
}

int tarReadLookaheadFile(TarKind kind, const char *sourcePrefix, const char *filename, void **buf, u32 *size)
{
    TarEntryBase *entry;
    void *data;

    if (buf == NULL || size == NULL)
        return -1;
    *buf = NULL;
    *size = 0;
    if ((unsigned int)kind >= TAR_KIND_MAX || sourcePrefix == NULL || filename == NULL)
        return -1;

    tarEnsureSema();
    raii::SemaLock lock(s_tarSema);
    if (!tarCanUseForLookaheadUnlocked(kind, sourcePrefix))
        return -1;

    entry = tarFind(kind, filename);
    if (entry == NULL || entry->rawSize == 0)
        return -1;

    data = malloc(entry->rawSize);
    if (data == NULL)
        return -1;
    if (tarRead(kind, entry, data, entry->rawSize) != entry->rawSize) {
        free(data);
        return -1;
    }

    *buf = data;
    *size = entry->rawSize;
    return 0;
}


// ---- Theme archives (THM/thm_<Name>.tar) ----
// The theme loader, the art worker (a theme's attribute pictures), the sound effects and the music all look up the
// one THM index, and loading another theme's archive frees it: the lookup and the read happen under this lock.
static int s_thmSema = -1;

void tarThemeInit(void)
{
    if (s_thmSema < 0) {
        ee_sema_t sema;
        sema.option = sema.attr = 0;
        sema.init_count = 1;
        sema.max_count = 1;
        s_thmSema = CreateSema(&sema);
    }
}

// Length of the archive part of path ("...THM/thm_X.tar"), 0 when path does not run through a theme archive.
static int tarThemeSplit(const char *path)
{
    for (const char *p = path ? strchr(path, '.') : NULL; p != NULL; p = strchr(p + 1, '.')) {
        if (strncasecmp(p, ".tar", 4) != 0 || (p[4] != '/' && p[4] != '\\'))
            continue;
        const char *name = p;
        while (name > path && name[-1] != '/' && name[-1] != '\\' && name[-1] != ':')
            name--;
        if (!strncasecmp(name, "thm_", 4))
            return (int)(p + 4 - path);
    }
    return 0;
}

void tarThemeReset(void)
{
    raii::SemaLock lock(s_thmSema);
    tarCloseInternal(TAR_KIND_THM);
}

int tarThemePath(const char *path)
{
    return tarThemeSplit(path) != 0;
}

// Lock held. The member path names (index loaded once per archive), or NULL; tarPath gets the archive's path.
static TarEntryBase *tarThemeFind(const char *path, int split, char *tarPath, int tarPathSize)
{
    char member[64];

    if (split >= tarPathSize || snprintf(member, sizeof(member), "%s", path + split + 1) >= (int)sizeof(member))
        return NULL;
    memcpy(tarPath, path, split);
    tarPath[split] = '\0';
    for (char *c = member; *c != '\0'; c++)
        if (*c == '\\')
            *c = '/';
    if (tarLoadFile(TAR_KIND_THM, tarPath) < 0)
        return NULL;
    return tarFindExact(TAR_KIND_THM, member);
}

int tarThemeRead(const char *path, void **buf, int *size)
{
    int split = tarThemeSplit(path);
    char tarPath[256];

    *buf = NULL;
    if (split == 0)
        return 0;

    raii::SemaLock lock(s_thmSema);
    TarEntryBase *e = tarThemeFind(path, split, tarPath, sizeof(tarPath));
    if (e == NULL || e->rawSize == 0 || e->rawSize > MAX_FILE_SIZE)
        return -1;
    raii::UniqueMalloc<void> data(memalign(64, e->rawSize + 1));
    if (!data || tarRead(TAR_KIND_THM, e, data.get(), e->rawSize) != e->rawSize)
        return -1;
    ((char *)data.get())[e->rawSize] = '\0';
    *size = (int)e->rawSize;
    *buf = data.release();
    return 1;
}

int tarThemeSpan(const char *path, char *tarPath, int tarPathSize, u64 *offset, u32 *size)
{
    int split = tarThemeSplit(path);

    if (split == 0)
        return 0;

    raii::SemaLock lock(s_thmSema);
    TarEntryBase *e = tarThemeFind(path, split, tarPath, tarPathSize);
    if (e == NULL)
        return -1;
    *offset = e->offset;
    *size = e->rawSize;
    return 1;
}
