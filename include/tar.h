#ifndef __TAR_H
#define __TAR_H

// Lazy .tar archive loader (ART/CFG/CHT), ported from wOPL (author: mystyq).
// ART is gated by gEnableArtTar (default OFF); THM, CHT and PATCHES have runtime callers.
// CFG archive indexing is available for future runtime integration.
// On-disk format is plain uncompressed ustar (512-byte blocks) so existing wOPL/sOPL
// art packs (ART/art.tar of <GAMEID>_<suffix>.png files) are compatible as-is.

#include <tamtypes.h>

#define TAR_BLOCK_SIZE  512
#define MAX_FILE_SIZE   (4 * 1024 * 1024) // 4 MiB
#define ARC_MAGIC       "ARC\0"
// 4: the v3 indexer STOPPED at the first end-of-archive marker, so a concatenated art.tar was
// indexed only up to its first member and the sidecar cached that TRUNCATED result. The sidecar
// is validated against the tar's SIZE alone (tar.c tarReadCache), which does not change, and
// tarInvalidate only drops the RAM copy -- so without a version bump every affected user would
// keep their short index forever. Bumping forces a one-time re-scan. Cost: sidecars are no longer
// interchangeable with wOPL/sOPL's, which is acceptable -- the file is a regenerable cache.
#define ARC_VERSION     4
#define ARC_ART_VERSION 5 // ART only: wider names; rebuild old art_cache.bin, not the archive

typedef struct
{
    char magic[4];
    u32 version;
    u64 tarSize;
    u32 entryCount;
} TarCacheHeader;

typedef struct
{
    u64 offset;     // offset of file data in archive
    u32 rawSize;    // actual file size from header (octal), capped by MAX_FILE_SIZE
    u32 paddedSize; // file size rounded up to 512-byte TAR blocks
} TarEntryBase;

typedef struct
{
    TarEntryBase base;
    // Match the ART lookup's 64-byte member buffer, including the terminator.
    // 80-byte entries: 16 bytes more per member than the old 64-byte index.
    char filename[64];
} TarEntryArt;

// Keep the existing theme index layout; only ART needs the wider member key.
typedef struct
{
    TarEntryBase base;
    char filename[48];
} TarEntryTheme;

typedef struct
{
    TarEntryBase base;
    char filename[20]; // CFG: "SLUS_203.70.cfg"
} TarEntryCfg;

typedef struct
{
    TarEntryBase base;
    char filename[20]; // CHT: "SLUS_203.70.cht"
} TarEntryCht;

typedef struct
{
    TarEntryBase base;
    char filename[48]; // PATCHES: "<SERIAL>_<CRC>.pnach" or "<CRC>.pnach"
} TarEntryPatch;

typedef enum {
    TAR_KIND_ART = 0,
    TAR_KIND_CFG = 1,
    TAR_KIND_CHT = 2,
    TAR_KIND_THM = 3, // the active theme's archive (tarTheme* below); entries are TarEntryTheme-sized
    TAR_KIND_PATCHES = 4,
    TAR_KIND_MAX
} TarKind;

int tarLoadFromAnyDevice(TarKind kind);
int tarLoadFile(TarKind kind, const char *path);
int tarClose(TarKind kind);

TarEntryBase *tarFind(TarKind kind, const char *filename);
TarEntryBase *tarFindPrefix(TarKind kind, const char *prefix);
TarEntryBase *tarFindExact(TarKind kind, const char *filename);
TarEntryBase *tarFindPrefixExact(TarKind kind, const char *prefix);
u32 tarRead(TarKind kind, const TarEntryBase *entry, void *dst, u32 dstSize);

void tarInvalidate(TarKind kind);

const char *tarGetDevicePrefix(TarKind kind);
// True only after the generic archive sweep has settled and cannot probe/read a different device:
// no archive was found, or the generic archive is indexed on sourcePrefix. Exact-path loads and
// partially built indexes are never safe for speculative lookup.
int tarCanUseForLookahead(TarKind kind, const char *sourcePrefix);
// Source-bound, lifetime-safe lookahead read. The completed-index check, member lookup and file
// read share one TAR lock, so tarInvalidate() cannot free or replace the index between them. On
// success the caller owns *buf and must free it. Returns 0 on success and -1 on any miss or unsafe
// TAR state.
int tarReadLookaheadFile(TarKind kind, const char *sourcePrefix, const char *filename, void **buf, u32 *size);

// A theme packed as one archive, THM/thm_<Name>.tar: the files of its folder at the top (an enclosing thm_<Name>/
// folder is accepted too). Its files are named by paths that run through the archive, e.g.
// "mass0:/THM/thm_Name.tar/sound/bgm.ogg", so the loaders build paths as for a folder and ask here first. The index
// is read once per archive (no sidecar cache: one cache name would be shared by every theme of a THM folder) and is
// not capped at MAX_FILE_SIZE, so a long bgm.ogg can stream from its place in the archive. Names are up to 47 chars.
void tarThemeInit(void);  // once, before any thread loads a theme file (the index is shared by them)
void tarThemeReset(void); // drop the index: the next lookup reads the archive's headers again (a theme load)
// 1 when path runs through a theme archive, else 0.
int tarThemePath(const char *path);
// 0: path does not run through a theme archive (open it as usual). 1: *buf holds the member (memalign 64, a NUL
// after its last byte, the caller frees it) and *size its length. -1: the archive lacks it or cannot be read.
int tarThemeRead(const char *path, void **buf, int *size);
// The same answers; on 1 the member's place: the archive's own path, the offset of its first byte, its length.
int tarThemeSpan(const char *path, char *tarPath, int tarPathSize, u64 *offset, u32 *size);

#endif
