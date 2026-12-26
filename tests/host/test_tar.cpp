// tar: art/cfg/cht archive index built from a real (synthetic) ustar file, the on-disk index cache,
// concatenated archives, directories, oversize entries and name normalisation.
#include <fcntl.h>
#include <stdlib.h>
#include <string>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>
#include <vector>

// mcman exposes only the 32-bit seek call. Force the archive engine through that
// fallback here so a host run exercises the same path as a memory-card archive.
static int g_fakeCardSeek;
static int g_fakeSeeks32;
static const char *g_replaceWith; // moved over nfs:/NFS/ART/art.tar at the next seek, while the archive is being read
static long long fakeLseek64(int fd, long long offset, int whence)
{
    if (g_replaceWith && rename(g_replaceWith, "nfs:/NFS/ART/art.tar") == 0)
        g_replaceWith = NULL;
    if (g_fakeCardSeek)
        return -1;
    return lseek(fd, (off_t)offset, whence);
}
static off_t fakeLseek32(int fd, off_t offset, int whence)
{
    g_fakeSeeks32++;
    return lseek(fd, offset, whence);
}
#define lseek64 fakeLseek64
#define lseek fakeLseek32
#include "../../src/platform/tar.cpp"
#undef lseek64
#undef lseek
#include "check.h"
#include "kernel.h"

static std::string put(const char *name, const std::string &data, char type = '0', const char *prefix = "", long long fakeSize = -1)
{
    std::string h(TAR_BLOCK_SIZE, '\0');
    strncpy(&h[0], name, 100);
    snprintf(&h[124], 12, "%011llo", fakeSize >= 0 ? (unsigned long long)fakeSize : (unsigned long long)data.size());
    h[156] = type;
    strncpy(&h[345], prefix, 155);
    std::string body = (fakeSize >= 0) ? std::string() : data;
    body.resize((body.size() + 511) / 512 * 512, '\0');
    return h + body;
}
static std::string eof() { return std::string(1024, '\0'); }

static void write_file(const std::string &path, const std::string &bytes)
{
    FILE *f = fopen(path.c_str(), "wb");
    fwrite(bytes.data(), 1, bytes.size(), f);
    fclose(f);
}

int main()
{
    char dirbuf[] = "/tmp/riptopl-tar-XXXXXX";
    CHECK(mkdtemp(dirbuf) != NULL);
    std::string dir = std::string(dirbuf) + "/";
    std::string tar = dir + "art.tar";

    std::string cover(1000, 'C'), bg(513, 'B'), cfg("Name=Test\n");
    std::string archive =
        put("ART/", "", '5') +                                  // directory entry: skipped
        put("ART/SLUS_203.70_COV.png", cover) +                 // directory prefix stripped
        put("./SLUS_203.70_BG.jpg", bg) +                       // "./" stripped
        put("deep.png", "x", '0', "ART/sub") +                  // ustar prefix joined, then ART/ stripped -> sub/deep.png
        put("huge.bin", std::string(5 * 1024 * 1024, 'H')) +   // > MAX_FILE_SIZE: skipped, not indexed
        put("SLUS_203.70.cfg", cfg) +                           // lives in the first member
        eof() +                                                 // mid-file end-of-archive marker...
        put("SLUS_999.99_SCR.png", std::string(10, 'S')) +      // ...a concatenated second member must still be indexed
        eof();
    write_file(tar, archive);

    CHECK(tarLoadFile(TAR_KIND_ART, tar.c_str()) == 0);

    TarEntryBase *e = tarFindExact(TAR_KIND_ART, "SLUS_203.70_COV.png");
    CHECK(e != NULL);
    if (e) {
        CHECK(e->rawSize == 1000 && e->paddedSize == 1024);
        std::vector<char> buf(2048);
        CHECK(tarRead(TAR_KIND_ART, e, buf.data(), 999) == 0);   // buffer smaller than the file: refuse
        CHECK(tarRead(TAR_KIND_ART, e, buf.data(), buf.size()) == 1000);
        CHECK(memcmp(buf.data(), cover.data(), 1000) == 0);
    }
    CHECK(tarFindExact(TAR_KIND_ART, "slus_203.70_cov.PNG") == e);     // case-insensitive
    CHECK(tarFindExact(TAR_KIND_ART, "ART/SLUS_203.70_COV.png") == e); // query prefix stripped too
    CHECK(tarFindExact(TAR_KIND_ART, "./SLUS_203.70_COV.png") == e);
    CHECK(tarFindExact(TAR_KIND_ART, "SLUS_203.70_BG.jpg") != NULL);   // "./" entry
    TarEntryBase *d = tarFindExact(TAR_KIND_ART, "deep.png");          // basename of "sub/deep.png"
    CHECK(d != NULL && d->rawSize == 1);
    CHECK(tarFindExact(TAR_KIND_ART, "huge.bin") == NULL);             // oversize skipped
    CHECK(tarFindExact(TAR_KIND_ART, "ART") == NULL);                  // directories are not entries
    CHECK(tarFindExact(TAR_KIND_ART, "nope.png") == NULL);
    CHECK(tarFindExact(TAR_KIND_ART, "SLUS_999.99_SCR.png") != NULL);  // member after the mid-file EOF marker
    TarEntryBase *p = tarFindPrefixExact(TAR_KIND_ART, "slus_203.70_");
    CHECK(p != NULL);
    CHECK(tarFindPrefixExact(TAR_KIND_ART, "SLES_") == NULL);

    // lseek64() fails on mc0:/mc1:, while the 32-bit call works. Re-scan and read
    // with that failure injected so every archive seek uses seekAny64().
    CHECK(tarClose(TAR_KIND_ART) == 0);
    unlink((dir + "art_cache.bin").c_str());
    g_fakeCardSeek = 1;
    g_fakeSeeks32 = 0;
    CHECK(tarLoadFile(TAR_KIND_ART, tar.c_str()) == 0);
    e = tarFindExact(TAR_KIND_ART, "SLUS_203.70_COV.png");
    CHECK(e != NULL);
    if (e) {
        std::vector<char> cardBuf(1000);
        CHECK(tarRead(TAR_KIND_ART, e, cardBuf.data(), cardBuf.size()) == 1000);
        CHECK(memcmp(cardBuf.data(), cover.data(), cover.size()) == 0);
    }
    CHECK(g_fakeSeeks32 > 0);
    g_fakeCardSeek = 0;

    // The cache file next to the archive reproduces the same index (cache path is taken on reload).
    struct stat st;
    CHECK(stat((dir + "art_cache.bin").c_str(), &st) == 0);
    CHECK(tarClose(TAR_KIND_ART) == 0);
    CHECK(tarFindExact(TAR_KIND_ART, "SLUS_203.70_COV.png") == NULL);  // closed: nothing indexed
    CHECK(tarLoadFile(TAR_KIND_ART, tar.c_str()) == 0);
    e = tarFindExact(TAR_KIND_ART, "SLUS_203.70_COV.png");
    CHECK(e != NULL && e->rawSize == 1000);
    CHECK(tarFindExact(TAR_KIND_ART, "SLUS_999.99_SCR.png") != NULL);

    // Another thread may call tarInvalidate while the art worker holds an entry: that entry must stay readable.
    std::vector<char> held(1000);
    tarInvalidate(TAR_KIND_ART);
    CHECK(tarRead(TAR_KIND_ART, e, held.data(), held.size()) == 1000);
    CHECK(memcmp(held.data(), cover.data(), cover.size()) == 0);
    tarApplyInvalidate(TAR_KIND_ART); // the worker's own drop, between two covers
    CHECK(tarFindExact(TAR_KIND_ART, "SLUS_203.70_COV.png") == NULL);

    // With no archive on any device the probing stops. Only a tarInvalidate starts it again, not every cover.
    CHECK(chdir(dirbuf) == 0 && mkdir("mass0:", 0755) == 0 && mkdir("mass0:/ART", 0755) == 0);
    CHECK(tarFind(TAR_KIND_ART, "new.png") == NULL);
    write_file("mass0:/ART/art.tar", put("new.png", "new") + eof());
    tarApplyInvalidate(TAR_KIND_ART);
    CHECK(tarFind(TAR_KIND_ART, "new.png") == NULL);
    tarInvalidate(TAR_KIND_ART);
    tarApplyInvalidate(TAR_KIND_ART);
    CHECK(tarFind(TAR_KIND_ART, "new.png") != NULL);

    // UDPFS Files (udpfs:): recover after a pre-connect miss, honor a case-sensitive lowercase art/
    // folder, defer a folder-spelling change until tarApplyInvalidate, and serve CHT/PATCHES too.
    unlink("mass0:/ART/art.tar");
    unlink("mass0:/ART/art_cache.bin");
    CHECK(tarClose(TAR_KIND_ART) == 0);
    CHECK(mkdir("udpfs:", 0755) == 0 && mkdir("udpfs:/art", 0755) == 0 && mkdir("udpfs:/ART", 0755) == 0 &&
          mkdir("udpfs:/CHT", 0755) == 0 && mkdir("udpfs:/PATCHES", 0755) == 0);
    CHECK(tarFind(TAR_KIND_ART, "SLUS_203.70_COV.png") == NULL); // latches s_inactive before server answers
    write_file("udpfs:/art/art.tar", put("ART/SLUS_203.70_COV.png", "udpfs-lower") + eof());
    tarSetUdpfsArtFolder("art");
    tarInvalidate(TAR_KIND_ART);
    tarApplyInvalidate(TAR_KIND_ART);
    TarEntryBase *udpfsArt = tarFind(TAR_KIND_ART, "SLUS_203.70_COV.png");
    CHECK(udpfsArt != NULL);
    CHECK(tarGetDevicePrefix(TAR_KIND_ART) != NULL && strcmp(tarGetDevicePrefix(TAR_KIND_ART), "udpfs:") == 0);
    char udpfsBuf[32] = {0};
    if (udpfsArt) {
        CHECK(tarRead(TAR_KIND_ART, udpfsArt, udpfsBuf, sizeof(udpfsBuf)) == 11);
        CHECK_STR(udpfsBuf, "udpfs-lower");
    }
    // Switching folder spelling + invalidating from another thread must leave an in-flight read on the old path.
    write_file("udpfs:/ART/art.tar", put("SLUS_203.70_COV.png", "udpfs-upper") + eof());
    tarSetUdpfsArtFolder("ART");
    tarInvalidate(TAR_KIND_ART);
    memset(udpfsBuf, 0, sizeof(udpfsBuf));
    if (udpfsArt) {
        CHECK(tarRead(TAR_KIND_ART, udpfsArt, udpfsBuf, sizeof(udpfsBuf)) == 11);
        CHECK_STR(udpfsBuf, "udpfs-lower");
    }
    tarApplyInvalidate(TAR_KIND_ART);
    udpfsArt = tarFind(TAR_KIND_ART, "SLUS_203.70_COV.png");
    CHECK(udpfsArt != NULL);
    memset(udpfsBuf, 0, sizeof(udpfsBuf));
    if (udpfsArt) {
        CHECK(tarRead(TAR_KIND_ART, udpfsArt, udpfsBuf, sizeof(udpfsBuf)) == 11);
        CHECK_STR(udpfsBuf, "udpfs-upper");
    }
    // CHT and PATCHES archives on udpfs: are found through the same device sweep.
    write_file("udpfs:/CHT/cht.tar", put("CHT/SLUS_203.70.cht", "udpfs-cht") + eof());
    write_file("udpfs:/PATCHES/patches.tar", put("PATCHES/SLUS_203.70_12345678.pnach", "udpfs-pnach") + eof());
    CHECK(tarClose(TAR_KIND_CHT) == 0 && tarClose(TAR_KIND_PATCHES) == 0);
    TarEntryBase *udpfsCht = tarFind(TAR_KIND_CHT, "SLUS_203.70.cht");
    CHECK(udpfsCht != NULL && tarGetDevicePrefix(TAR_KIND_CHT) != NULL &&
          strcmp(tarGetDevicePrefix(TAR_KIND_CHT), "udpfs:") == 0);
    memset(udpfsBuf, 0, sizeof(udpfsBuf));
    if (udpfsCht) {
        CHECK(tarRead(TAR_KIND_CHT, udpfsCht, udpfsBuf, sizeof(udpfsBuf)) == 9);
        CHECK_STR(udpfsBuf, "udpfs-cht");
    }
    TarEntryBase *udpfsPatch = tarFind(TAR_KIND_PATCHES, "SLUS_203.70_12345678.pnach");
    CHECK(udpfsPatch != NULL && tarGetDevicePrefix(TAR_KIND_PATCHES) != NULL &&
          strcmp(tarGetDevicePrefix(TAR_KIND_PATCHES), "udpfs:") == 0);
    memset(udpfsBuf, 0, sizeof(udpfsBuf));
    if (udpfsPatch) {
        CHECK(tarRead(TAR_KIND_PATCHES, udpfsPatch, udpfsBuf, sizeof(udpfsBuf)) == 11);
        CHECK_STR(udpfsBuf, "udpfs-pnach");
    }
    CHECK(tarClose(TAR_KIND_ART) == 0 && tarClose(TAR_KIND_CHT) == 0 && tarClose(TAR_KIND_PATCHES) == 0);

    // NFS: the export's root is nfs:/NFS/.
    CHECK(mkdir("nfs:", 0755) == 0 && mkdir("nfs:/NFS", 0755) == 0 && mkdir("nfs:/NFS/ART", 0755) == 0);
    write_file("nfs:/NFS/ART/art.tar", put("SLUS_203.70_COV.png", "nfs") + eof());
    CHECK(tarFind(TAR_KIND_ART, "SLUS_203.70_COV.png") != NULL);
    CHECK(tarGetDevicePrefix(TAR_KIND_ART) != NULL && strcmp(tarGetDevicePrefix(TAR_KIND_ART), "nfs:") == 0);

    // An index with a name that never ends is not searched: the archive is read again.
    FILE *damaged = fopen("nfs:/NFS/ART/art_cache.bin", "r+b");
    CHECK(damaged != NULL && fseek(damaged, -(long)sizeof(((TarEntryArt *)0)->filename), SEEK_END) == 0);
    if (damaged) {
        for (size_t i = 0; i < sizeof(((TarEntryArt *)0)->filename); i++)
            fputc('x', damaged);
        fclose(damaged);
    }
    CHECK(tarClose(TAR_KIND_ART) == 0);
    CHECK(tarFind(TAR_KIND_ART, "SLUS_203.70_COV.png") != NULL);
    CHECK(tarClose(TAR_KIND_ART) == 0);

    // Another archive of the same size: its date tells that the index is not its own. An hour more or less does not
    // count, the SDK's conversion can be off by that much.
    struct utimbuf date = {7205, 7205};
    CHECK(utime("nfs:/NFS/ART/art.tar", &date) == 0);
    CHECK(tarFind(TAR_KIND_ART, "SLUS_203.70_COV.png") != NULL);
    CHECK(tarClose(TAR_KIND_ART) == 0);
    write_file("nfs:/NFS/ART/art.tar", put("SLUS_203.71_COV.png", "new") + eof());
    date.modtime = 3605;
    CHECK(utime("nfs:/NFS/ART/art.tar", &date) == 0);
    CHECK(tarFind(TAR_KIND_ART, "SLUS_203.70_COV.png") != NULL);
    CHECK(tarClose(TAR_KIND_ART) == 0);
    date.modtime = 3605 + 24 * 3600;
    CHECK(utime("nfs:/NFS/ART/art.tar", &date) == 0);
    CHECK(tarFind(TAR_KIND_ART, "SLUS_203.71_COV.png") != NULL);
    CHECK(tarClose(TAR_KIND_ART) == 0);

    // Replaced while it is being read: the index of the old archive does not fit the new one.
    write_file("nfs:/NFS/ART/new.tar", put("SLUS_203.72_COV.png", "etc") + eof());
    CHECK(unlink("nfs:/NFS/ART/art_cache.bin") == 0);
    g_replaceWith = "nfs:/NFS/ART/new.tar";
    CHECK(tarFind(TAR_KIND_ART, "SLUS_203.71_COV.png") != NULL);
    CHECK(g_replaceWith == NULL);
    CHECK(tarClose(TAR_KIND_ART) == 0);
    CHECK(tarFind(TAR_KIND_ART, "SLUS_203.72_COV.png") != NULL);
    CHECK(tarClose(TAR_KIND_ART) == 0);

    // The ART lookup accepts member names through 63 characters, including the full PNG suffix.
    // A version-4 sidecar must not hide a long member behind its old truncated name.
    const std::string longCover = std::string(40, 'n') + "_COV.png";
    const std::string maxCover = std::string(55, 'x') + "_COV.png";
    const std::string tooLong = std::string(56, 'x') + "_COV.png";
    const std::string longTar = dir + "long.tar";
    const std::string longArchive = put(longCover.c_str(), "long") + put(maxCover.c_str(), "max") +
                                    put(tooLong.c_str(), "wrong") + eof();
    write_file(longTar, longArchive);
    TarCacheHeader oldCache = {};
    memcpy(oldCache.magic, ARC_MAGIC, 4);
    oldCache.version = ARC_VERSION;
    oldCache.tarSize = longArchive.size();
    write_file(dir + "art_cache.bin", std::string((const char *)&oldCache, sizeof(oldCache)));
    CHECK(tarClose(TAR_KIND_ART) == 0);
    CHECK(tarLoadFile(TAR_KIND_ART, longTar.c_str()) == 0);
    CHECK(tarFindExact(TAR_KIND_ART, longCover.c_str()) != NULL);
    CHECK(tarFindExact(TAR_KIND_ART, longCover.substr(0, 47).c_str()) == NULL);
    CHECK(tarFindExact(TAR_KIND_ART, maxCover.c_str()) != NULL);
    CHECK(tarFindExact(TAR_KIND_ART, tooLong.c_str()) == NULL);
    CHECK(tarFindExact(TAR_KIND_ART, tooLong.substr(0, 63).c_str()) == NULL);
    CHECK(tarClose(TAR_KIND_ART) == 0);
    CHECK(tarLoadFile(TAR_KIND_ART, longTar.c_str()) == 0);
    CHECK(tarFindExact(TAR_KIND_ART, longCover.c_str()) != NULL);
    CHECK(tarFindExact(TAR_KIND_ART, maxCover.c_str()) != NULL);

    // Even an archive with no indexable members stays loaded until explicitly closed.
    const std::string emptyTar = dir + "empty.tar";
    write_file(emptyTar, put(tooLong.c_str(), "ignored") + eof());
    unlink((dir + "art_cache.bin").c_str());
    CHECK(tarClose(TAR_KIND_ART) == 0);
    CHECK(tarLoadFile(TAR_KIND_ART, emptyTar.c_str()) == 0);
    CHECK(tarFindExact(TAR_KIND_ART, tooLong.substr(0, 63).c_str()) == NULL);
    // Remove both files to prove the second load is not reopening or rescanning.
    unlink(emptyTar.c_str());
    unlink((dir + "art_cache.bin").c_str());
    CHECK(tarLoadFile(TAR_KIND_ART, emptyTar.c_str()) == 0);
    CHECK(tarClose(TAR_KIND_ART) == 0);
    CHECK(tarLoadFile(TAR_KIND_ART, emptyTar.c_str()) != 0);

    // CFG kind uses its own (smaller) entry layout.
    write_file(dir + "cfg.tar", put("CFG/SLUS_203.70.cfg", cfg) + eof());
    CHECK(tarLoadFile(TAR_KIND_CFG, (dir + "cfg.tar").c_str()) == 0);
    TarEntryBase *c = tarFindExact(TAR_KIND_CFG, "SLUS_203.70.cfg");
    CHECK(c != NULL);
    char out[64] = {0};
    CHECK(c && tarRead(TAR_KIND_CFG, c, out, sizeof(out)) == cfg.size());
    CHECK_STR(out, cfg.c_str());

    // CHT and PATCHES keep their own entry layouts and remain readable.
    write_file(dir + "cht.tar", put("CHT/SLUS_203.70.cht", "cheat") + eof());
    CHECK(tarLoadFile(TAR_KIND_CHT, (dir + "cht.tar").c_str()) == 0);
    CHECK(tarFindExact(TAR_KIND_CHT, "SLUS_203.70.cht") != NULL);
    write_file(dir + "patches.tar", put("PATCHES/SLUS_203.70_12345678.pnach", "patch") + eof());
    CHECK(tarLoadFile(TAR_KIND_PATCHES, (dir + "patches.tar").c_str()) == 0);
    CHECK(tarFindExact(TAR_KIND_PATCHES, "SLUS_203.70_12345678.pnach") != NULL);
    tarClose(TAR_KIND_PATCHES);

    // Failure modes: missing file and a truncated (short) header block.
    CHECK(tarLoadFile(TAR_KIND_CHT, (dir + "missing.tar").c_str()) != 0);
    write_file(dir + "short.tar", std::string(100, 'x'));
    CHECK(tarLoadFile(TAR_KIND_CHT, (dir + "short.tar").c_str()) != 0);

    // THM: a theme packed as one archive, reached through paths that run through it.
    tarThemeInit();
    std::string bgm(5 * 1024 * 1024, 'M'); // over MAX_FILE_SIZE: still indexed, so it can stream from its place
    std::string theme =
        put("conf_theme.cfg", cfg) + put("sound/", "", '5') + put("sound/bgm.ogg", bgm) + put("sound/cursor.adp", "adp") + eof();
    write_file(dir + "thm_Test.tar", theme);
    write_file(dir + "thm_Wrap.tar", put("thm_Wrap/", "", '5') + put("thm_Wrap/bg.png", "png") + eof()); // tar of the folder
    std::string thm = dir + "thm_Test.tar/";
    CHECK(tarThemePath((thm + "conf_theme.cfg").c_str()) == 1);
    CHECK(tarThemePath((dir + "thm_Test/conf_theme.cfg").c_str()) == 0); // a folder theme
    CHECK(tarThemePath((dir + "ART/art.tar").c_str()) == 0);              // the art archive itself
    CHECK(tarThemePath((dir + "x.tar/conf_theme.cfg").c_str()) == 0);     // only a thm_ archive
    CHECK(tarThemePath("mass0:THM_Test.TAR\\sound") == 1);                 // any case, either separator
    // Theme archives are the .tar feature that can be addressed directly from
    // mc0:/ or mc1:. Exercise their scan and member read with the card seek
    // failure injected as well.
    g_fakeCardSeek = 1;
    g_fakeSeeks32 = 0;
    void *cardTheme = NULL;
    int cardThemeLen = 0;
    CHECK(tarThemeRead((thm + "conf_theme.cfg").c_str(), &cardTheme, &cardThemeLen) == 1);
    CHECK(cardTheme != NULL && cardThemeLen == (int)cfg.size());
    CHECK(g_fakeSeeks32 > 0);
    free(cardTheme);
    g_fakeCardSeek = 0;
    void *mem = (void *)1;
    int len = 0;
    CHECK(tarThemeRead((dir + "thm_Test/conf_theme.cfg").c_str(), &mem, &len) == 0 && mem == NULL); // not ours
    CHECK(tarThemeRead((thm + "conf_theme.cfg").c_str(), &mem, &len) == 1);
    CHECK(mem && len == (int)cfg.size() && ((char *)mem)[len] == '\0');
    if (mem)
        CHECK_STR((char *)mem, cfg.c_str());
    free(mem);
    CHECK(tarThemeRead((thm + "SOUND\\Cursor.adp").c_str(), &mem, &len) == 1 && len == 3); // case, backslash
    free(mem);
    CHECK(tarThemeRead((thm + "missing.png").c_str(), &mem, &len) == -1 && mem == NULL);    // no device fallback
    CHECK(tarThemeRead((thm + "sound/bgm.ogg").c_str(), &mem, &len) == -1);                // too big to read whole
    char tp[256];
    u64 off = 0;
    u32 sz = 0;
    CHECK(tarThemeSpan((thm + "sound/bgm.ogg").c_str(), tp, sizeof(tp), &off, &sz) == 1);
    std::string tpWant = dir + "thm_Test.tar";
    CHECK_STR(tp, tpWant.c_str());
    CHECK(sz == bgm.size() && off == 512 + 512 + cfg.size() / 512 * 512 + 512 + 512); // after cfg header+body, dir, own header
    CHECK(tarThemeSpan((dir + "thm_Test/bg.png").c_str(), tp, sizeof(tp), &off, &sz) == 0);
    CHECK(tarThemeRead((dir + "thm_Wrap.tar/bg.png").c_str(), &mem, &len) == 1 && len == 3); // enclosing folder dropped
    free(mem);
    CHECK(tarThemeRead((dir + "thm_None.tar/bg.png").c_str(), &mem, &len) == -1);         // archive missing
    // An archive replaced in place is read again after a reset (each theme load), not served from old offsets.
    CHECK(tarThemeRead((thm + "sound/cursor.adp").c_str(), &mem, &len) == 1 && len == 3);
    free(mem);
    write_file(dir + "thm_Test.tar", put("sound/cursor.adp", "fresh") + eof());
    tarThemeReset();
    CHECK(tarThemeRead((thm + "sound/cursor.adp").c_str(), &mem, &len) == 1 && len == 5);
    if (mem)
        CHECK(memcmp(mem, "fresh", 5) == 0);
    free(mem);
    CHECK(stat((dir + "thm_cache.bin").c_str(), &st) != 0 && stat((dir + "_cache.bin").c_str(), &st) != 0); // no sidecar
    CHECK(g_semaDepth[0] == 0); // every lookup released the lock

    tarClose(TAR_KIND_ART); tarClose(TAR_KIND_CFG); tarClose(TAR_KIND_CHT); tarClose(TAR_KIND_THM);
    std::string rm = "rm -rf " + std::string(dirbuf);
    (void)!system(rm.c_str());
    TEST_DONE("tar");
}
