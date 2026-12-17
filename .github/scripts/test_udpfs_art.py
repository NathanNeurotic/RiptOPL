"""Compile and exercise RiptOPL's UDPFS ART spelling resolver, and guard the art index's sweep.

A case-sensitive server keeps "art" and "ART" apart, and sbCreateFolders makes an empty "ART" beside a
user's "art". Discovery resolves the spelling once, before that folder is created, and retries until the
root lists completely (original #966-era ART discovery, retried from needsUpdate since #1037). The
per-image path must not enumerate anything. A partial directory listing must never be published as
proof that a cover does not exist.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
UDPFS = (ROOT / "src/sources/udpfssupport.cpp").read_text(encoding="utf-8")
INDEX = (ROOT / "src/gfx/artindex.cpp").read_text(encoding="utf-8")
TEXCACHE = (ROOT / "src/gfx/texcache.cpp").read_text(encoding="utf-8")
failures = []


def function(source, signature):
    pos = source.find(signature)
    if pos < 0:
        raise AssertionError(f"Missing function: {signature}")
    start = source.find("{", pos)
    depth = 0
    for i in range(start, len(source)):
        if source[i] == "{":
            depth += 1
        elif source[i] == "}":
            depth -= 1
            if depth == 0:
                return source[pos:i + 1]
    raise AssertionError(f"Unterminated function: {signature}")


get_image = function(UDPFS, "int UdpfsSource::image(")
init = function(UDPFS, "void UdpfsSource::init(")
update = function(UDPFS, "int UdpfsSource::update(")
needs_update = function(UDPFS, "int UdpfsSource::needsUpdate(")
waiter = function(UDPFS, "static void udpfsSetWaitingForServer(")
asset_type = UDPFS[UDPFS.index("typedef struct {\n    char names[24][4];"):UDPFS.index("} UdpfsAssetNames;") + len("} UdpfsAssetNames;")]
support_source = (ROOT / 'src/sources/supportbase.cpp').read_text(encoding='utf-8')
folder_bits = support_source[support_source.index('static const char *const basicFolders[]'):support_source.index('static void sbCreateFoldersFromList(')]
create_folders = function(support_source, 'static void sbCreateFoldersFromList(') + '\n' + function(support_source, 'void sbCreateFoldersKnownRoot(') + '\n' + function(support_source, 'void sbCreateFolders(')
discover = "\n".join([folder_bits, asset_type] + [function(UDPFS, signature) for signature in (
    "static int udpfsReadAssetNames(", "static void udpfsDiscoverThemes(",
    "static void udpfsDiscoverLanguages(", "static void udpfsDiscoverArtFolder(",
    "static void udpfsApplyAssetNames(", "static void udpfsDiscoverAssets(")])
folder_files = function(UDPFS, "static int udpfsArtFolderHasFiles(")
table = re.search(r"static const char \*const udpfsArtCaseNames\[8\] = \{.*?\};", UDPFS, re.S)

discover_call = needs_update.find("udpfsDiscoverAssets(0);")
if discover_call < 0 or discover_call > needs_update.find("\n        return"):
    failures.append("needsUpdate must retry ART discovery before any view-specific early return (#1037)")
if "!udpfsArtCaseChecked" not in waiter:
    failures.append("Unresolved ART must keep the general-refresh retry cadence alive (#1037)")
if not table:
    failures.append("ART casing table is missing")
if any(word in get_image for word in ("opendir(", "readdir(", "stat(", "udpfsDiscoverArtFolder(")):
    failures.append("The per-image hot path must not perform directory/network discovery")
if 'strcmp(folder, "ART")' not in get_image or "udpfsArtCaseNames[udpfsArtCaseIndex]" not in get_image:
    failures.append("Images must use the resolved ART spelling, and only for ART")
if "udpfsArtCaseChecked = 0;" not in init or "udpfsArtCaseIndex = 0;" not in init:
    failures.append("Reinitialization must reset ART resolution for a different share")
if not 0 <= update.find("udpfsApplyAssetNames(&names);") < update.find("sbCreateFoldersKnownRoot(udpfsPrefix, 1, names.standardFolders);"):
    failures.append("The case resolver must run BEFORE an empty uppercase ART can be created")
park = function(TEXCACHE, "GSTEXTURE *cacheGetTextureEx(")
if park.count("if (entry->failEpoch == gArtW.failEpoch) {") < 2:
    failures.append("Both absent-park paths must honour only the current fail generation (#1037)")

HARNESS = r"""
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <errno.h>
#include <stdbool.h>
#define MENU_UPD_DELAY_GENREFRESH 0
#define UDPFS_MODE_UPDATE_DELAY 300
typedef struct { int kind; int pos; } DIR;
#define POPS_FOLDER "POPS"
enum { DT_UNKNOWN = 0, DT_DIR = 4, DT_REG = 8 };
struct dirent { unsigned char d_type; char d_name[128]; };

static char udpfsPrefix[40] = "udpfs:/";
static int udpfsIomanModLoaded = 1, serverOnline = 1;
static int invalidations, indexInvalidations, rootOpens, folderOpens, serverChecks;
static int udpfsWaitingForServer, udpfsThemesScanned = 1, udpfsLanguagesScanned = 1, udpfsPs1Scanned;
static struct { int updateDelay, mode; } instance;
static int themesAdded, languagesAdded;
static DIR assetDir;
#define udpfsInstance() (&instance)
static const char *rootNames[12];
static const char *folderNames[8][4];
static int rootReadError, folderOpenError[8], folderReadError[8], successfulReadErrno;
static DIR rootDir, folders[8];
static struct dirent returnedEntry;

@TABLE@
static volatile unsigned int udpfsArtCaseIndex;
static int udpfsArtCaseChecked;

static int udpfsServerAnswers(void) { serverChecks++; return serverOnline; }
static void cacheInvalidateFailMemo(void) { invalidations++; }
static void __attribute__((unused)) artIndexInvalidate(void) { indexInvalidations++; }
@WAITER@
static int thmAddElements(char *path, const char *sep, int force)
{ (void)path; (void)sep; (void)force; themesAdded++; return 0; }
static int lngAddLanguages(char *path, const char *sep, int mode)
{ (void)path; (void)sep; (void)mode; languagesAdded++; return 0; }
static DIR *opendir(const char *path)
{
    if (strcmp(path, "udpfs:/") == 0) {
        rootOpens++;
        rootDir.kind = -1;
        rootDir.pos = 0;
        return &rootDir;
    }
    if (!strcasecmp(path, "udpfs:/THM") || !strcasecmp(path, "udpfs:/LNG"))
        return &assetDir;
    for (int i = 0; i < 8; i++) {
        char full[40];
        snprintf(full, sizeof(full), "udpfs:/%s", udpfsArtCaseNames[i]);
        if (strcmp(path, full) == 0) {
            folderOpens++;
            if (folderOpenError[i]) { errno = ENOTDIR; return NULL; }
            folders[i].kind = i;
            folders[i].pos = 0;
            return &folders[i];
        }
    }
    errno = ENOENT;
    return NULL;
}
static struct dirent *readdir(DIR *dir)
{
    const char *name;
    if (dir->kind == -1) {
        name = rootNames[dir->pos++];
        if (!name && rootReadError)
            errno = EIO;
    } else {
        name = folderNames[dir->kind][dir->pos++];
        if (!name && folderReadError[dir->kind])
            errno = EIO;
    }
    if (name && successfulReadErrno)
        errno = EIO;
    if (!name)
        return NULL;
    returnedEntry.d_type = !strcmp(name, "POPS2") ? DT_REG : !strcmp(name, "POPS9") ? DT_DIR : DT_UNKNOWN;
    snprintf(returnedEntry.d_name, sizeof(returnedEntry.d_name), "%s", name);
    return &returnedEntry;
}
static int closedir(DIR *dir) { (void)dir; return 0; }
@FOLDER@
@DISCOVER@

static int mkdirCalls, rootCreates;
static unsigned int createdMask;
static int mkdir(const char *path, int mode) {
    (void)mode;
    const char *name = strrchr(path, '/');
    if (name) createdMask |= sbStandardFolderBit(name + 1);
    mkdirCalls++;
    return 0;
}
static void sbMakeDirTree(const char *path) { (void)path; rootCreates++; }
@CREATE_FOLDERS@

static int fails;
static void reset(void)
{
    memset(rootNames, 0, sizeof(rootNames));
    memset(folderNames, 0, sizeof(folderNames));
    memset(folderOpenError, 0, sizeof(folderOpenError));
    memset(folderReadError, 0, sizeof(folderReadError));
    udpfsArtCaseIndex = 0;
    udpfsArtCaseChecked = invalidations = indexInvalidations = rootOpens = folderOpens = 0;
    udpfsWaitingForServer = rootReadError = successfulReadErrno = 0;
    serverOnline = 1;
    serverChecks = 0;
    udpfsThemesScanned = udpfsLanguagesScanned = 1;
    themesAdded = languagesAdded = 0;
}
static void check(const char *label, int ok)
{
    if (!ok) {
        fprintf(stderr, "FAIL: %s\n", label);
        fails++;
    }
}
int main(void)
{
    reset();
    UdpfsAssetNames cold;
    rootNames[0] = "CD"; rootNames[1] = "POPS"; rootNames[2] = "art"; rootNames[3] = "LNG";
    rootNames[4] = "POPS2"; rootNames[5] = "POPS9"; rootNames[6] = "POPS10";
    check("complete cold snapshot", udpfsReadAssetNames(&cold, 1) && rootOpens == 1 && serverChecks == 0);
    check("reuse only POPS directories and unknown types", cold.pops == (1 | (1 << 10)));
    check("only exact standard names suppress creation", cold.standardFolders == (sbStandardFolderBit("CD") | sbStandardFolderBit("POPS") | sbStandardFolderBit("LNG")) && !sbStandardFolderBit("art"));
    unsigned int all = 0;
    for (int i = 0; basicFolders[i]; ++i) all |= sbStandardFolderBit(basicFolders[i]);
    for (int i = 0; discImgFolders[i]; ++i) all |= sbStandardFolderBit(discImgFolders[i]);
    sbCreateFoldersKnownRoot(udpfsPrefix, 1, cold.standardFolders);
    check("create only missing canonical folders", !rootCreates && createdMask == (all & ~cold.standardFolders));
    mkdirCalls = rootCreates = 0; createdMask = 0;
    sbCreateFoldersKnownRoot(udpfsPrefix, 1, all);
    check("complete standard share generates no MKDIR", !mkdirCalls && !rootCreates);
    rootReadError = 1;
    check("partial cold snapshot must not be trusted", !udpfsReadAssetNames(&cold, 1));
    sbCreateFolders(udpfsPrefix, 1);
    check("fallback retains normal creation", rootCreates == 1 && createdMask == all);

    reset();
    rootNames[0] = "ART";
    udpfsDiscoverAssets(0);
    check("canonical case", udpfsArtCaseChecked && udpfsArtCaseIndex == 0 &&
          invalidations == 1 && indexInvalidations == 0 && folderOpens == 0 && rootOpens == 1);

    reset();
    rootNames[0] = "art";
    udpfsDiscoverAssets(0);
    check("lowercase art resolves", udpfsArtCaseIndex == 7 && invalidations == 1);

    reset();
    rootNames[0] = "ART"; rootNames[1] = "art";
    folderNames[7][0] = "SLUS_123.45_COV.png";
    udpfsDiscoverAssets(0);
    check("populated lowercase wins over auto-created empty uppercase", udpfsArtCaseIndex == 7 && folderOpens <= 2);

    reset();
    rootNames[0] = "art"; rootNames[1] = "ART";
    folderNames[0][0] = "SLUS_123.45_COV.png";
    folderNames[7][0] = "SLUS_123.45_COV.png";
    udpfsDiscoverAssets(0);
    check("populated canonical spelling wins", udpfsArtCaseIndex == 0 && invalidations == 1 && folderOpens == 1);

    reset();
    rootNames[0] = "ART"; rootNames[1] = "Art"; rootNames[2] = "art";
    folderOpenError[3] = 1;
    folderNames[7][0] = "SLUS_123.45_COV.png";
    udpfsDiscoverAssets(0);
    check("failed open is not populated", udpfsArtCaseIndex == 7);

    reset();
    rootNames[0] = "Art"; rootNames[1] = "art";
    folderOpenError[3] = 1;
    udpfsDiscoverAssets(0);
    check("unusable preferred entry falls back to an empty directory", udpfsArtCaseIndex == 7);

    reset();
    rootNames[0] = "Art"; rootNames[1] = "art";
    folderOpenError[3] = folderOpenError[7] = 1;
    udpfsDiscoverAssets(0);
    check("all unusable entries fall back to canonical ART", udpfsArtCaseIndex == 0);

    reset();
    rootNames[0] = "art";
    folderOpenError[7] = 1;
    udpfsDiscoverAssets(0);
    check("single file masquerading as art is rejected", udpfsArtCaseIndex == 0);

    reset();
    rootNames[0] = "art";
    rootReadError = 1;
    udpfsDiscoverAssets(0);
    check("partial root enumeration is not latched", !udpfsArtCaseChecked && udpfsArtCaseIndex == 0);
    rootReadError = 0;
    udpfsDiscoverAssets(0);
    check("root enumeration may recover", udpfsArtCaseChecked && udpfsArtCaseIndex == 7);

    reset();
    rootNames[0] = "ART";
    successfulReadErrno = 1;
    udpfsDiscoverAssets(0);
    check("successful read errno does not poison EOF", udpfsArtCaseChecked && rootOpens == 1);
    udpfsDiscoverAssets(0);
    check("completed discovery does not rescan", rootOpens == 1);

    reset();
    rootNames[0] = "ART"; rootNames[1] = "art";
    folderReadError[0] = 1;
    folderNames[7][0] = "cover.png";
    udpfsDiscoverAssets(0);
    check("canonical scan error does not latch", !udpfsArtCaseChecked);
    folderReadError[0] = 0;
    udpfsDiscoverAssets(0);
    check("canonical scan recovers", udpfsArtCaseChecked && udpfsArtCaseIndex == 7);

    reset();
    rootNames[0] = "ART"; rootNames[1] = "art";
    folderReadError[7] = 1;
    udpfsDiscoverAssets(0);
    check("alternative scan error does not latch", !udpfsArtCaseChecked);

    reset();
    rootNames[0] = "art";
    folderReadError[7] = 1;
    udpfsDiscoverAssets(0);
    check("single candidate scan error does not latch", !udpfsArtCaseChecked);
    folderReadError[7] = 0;
    folderNames[7][0] = ".";
    successfulReadErrno = 1;
    udpfsDiscoverAssets(0);
    check("empty folder with successful-read errno is usable", udpfsArtCaseChecked && udpfsArtCaseIndex == 7);

    reset();
    serverOnline = 0;
    udpfsSetWaitingForServer(0);
    check("unresolved ART keeps polling after theme discovery", instance.updateDelay == MENU_UPD_DELAY_GENREFRESH);
    udpfsPs1Scanned = 1;
    udpfsDiscoverAssets(0);
    check("offline share does not latch", !udpfsArtCaseChecked && rootOpens == 0);
    check("offline asset probe invalidates PS1 reuse", udpfsWaitingForServer && !udpfsPs1Scanned);
    serverOnline = 1;
    udpfsDiscoverAssets(0);
    check("fresh share keeps the ART default", udpfsArtCaseChecked && udpfsArtCaseIndex == 0);
    check("game recovery still pending", instance.updateDelay == MENU_UPD_DELAY_GENREFRESH);
    udpfsSetWaitingForServer(0); // successful game-list update
    check("completed ART retires the temporary cadence", instance.updateDelay == UDPFS_MODE_UPDATE_DELAY);

    reset();
    udpfsThemesScanned = udpfsLanguagesScanned = 0;
    rootNames[0] = "art"; rootNames[1] = "thm"; rootNames[2] = "LNG";
    rootNames[3] = "THM"; rootNames[4] = "lng";
    rootReadError = 1;
    udpfsDiscoverAssets(0);
    check("partial root publishes no asset results", !udpfsArtCaseChecked &&
          !udpfsThemesScanned && !udpfsLanguagesScanned && !themesAdded && !languagesAdded);
    rootReadError = 0;
    rootOpens = 0;
    udpfsDiscoverAssets(0);
    check("one complete root walk serves all assets and case variants", rootOpens == 1 &&
          udpfsArtCaseChecked && udpfsThemesScanned && udpfsLanguagesScanned &&
          themesAdded == 2 && languagesAdded == 2 && udpfsArtCaseIndex == 7);
    udpfsDiscoverAssets(0);
    check("completed shared discovery does no more I/O", rootOpens == 1);
    if (!fails)
        puts("UDPFS assets: shared root, casing, partial scans and retry cadence pass");
    return fails ? 1 : 0;
}
"""

if table:
    with tempfile.TemporaryDirectory() as directory:
        src = Path(directory) / "test.c"
        exe = Path(directory) / "test"
        src.write_text(HARNESS.replace("@TABLE@", table.group(0)).replace("@WAITER@", waiter)
                       .replace("@FOLDER@", folder_files).replace("@DISCOVER@", discover)
                        .replace("@CREATE_FOLDERS@", create_folders), encoding="utf-8")
        build = subprocess.run(["cc", "-std=gnu99", "-O0", "-Wall", "-Wextra", "-Werror", "-o", str(exe), str(src)],
                               capture_output=True, text=True, check=False)
        if build.returncode != 0:
            failures.append(f"UDPFS ART harness compilation failed:\n{build.stderr}")
        else:
            result = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
            print(result.stdout, end="")
            if result.returncode != 0:
                failures.append(f"UDPFS ART harness assertions failed:\n{result.stderr}")

build_fn = function(INDEX, "ArtIndex::Dir *ArtIndex::build(")
if "errno = 0;" not in build_fn or "readError = errno;" not in build_fn:
    failures.append("The art index must distinguish end of directory from a readdir I/O error")
if not 0 <= build_fn.find("if (readError != 0)") < build_fn.find("slot->valid = 1;"):
    failures.append("An incomplete listing must be rejected before the slot is published")

if failures:
    print("\n".join(failures))
    sys.exit(1)
print("UDPFS ART: resolver retried from needsUpdate, zero per-image I/O, art index rejects partial sweeps")

# Exercise the streaming PNG callback with the cover size from the UDPFS trace.
textures = (ROOT / 'src/gfx/textures.cpp').read_text(encoding="utf-8")
reader_end = textures.index('} tex_file_reader_t;') + len('} tex_file_reader_t;')
reader = textures[textures.rindex('typedef struct', 0, reader_end):reader_end]
with tempfile.TemporaryDirectory() as directory:
    src = Path(directory) / "reader.cpp"
    exe = Path(directory) / "reader"
    src.write_text(r'''
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <cstdint>
using png_structp = void *;
using png_bytep = unsigned char *;
using png_size_t = size_t;
static unsigned char file[43444], data[sizeof(file)];
static size_t pos, reads, abortAt, limit;
static bool oom;
static void *png_get_io_ptr(void *p) { return p; }
static void png_error(void *, const char *why) { throw why; }
static bool texLoadAbortRequested() { return abortAt && reads >= abortAt; }
static void *testAlloc(size_t alignment, size_t size) {
    return oom ? nullptr : std::aligned_alloc(alignment, size);
}
#define memalign testAlloc
static int read(int fd, void *dest, size_t n) {
    assert(fd == 7 && reinterpret_cast<uintptr_t>(dest) % 64 == 0);
    ++reads;
    if (limit && n > limit) n = limit;
    if (n > sizeof(file) - pos) n = sizeof(file) - pos;
    memcpy(dest, file + pos, n); pos += n;
    return static_cast<int>(n);
}
''' + reader + '\n' + function(textures, 'static void *texInitFileReader(') + '\n' +
                   function(textures, 'static void texReadFileFunction(') + r'''
static void check(const char *path, size_t expected, bool noMemory = false, size_t shortRead = 0) {
    tex_file_reader_t reader;
    pos = reads = 0; oom = noMemory; limit = shortRead;
    void *block = texInitFileReader(&reader, 7, path);
    memset(data, 0, sizeof(data));
    texReadFileFunction(&reader, data, 8);
    texReadFileFunction(&reader, data + 8, sizeof(data) - 8);
    assert(reads == expected && !memcmp(data, file, sizeof(data)));
    try { texReadFileFunction(&reader, data, 1); assert(false); }
    catch (const char *why) { assert(!strcmp(why, "png read failed")); }
    free(block);
}
int main() {
    for (size_t i = 0; i < sizeof(file); ++i) file[i] = i % 251;
    check("udpfs:/ART/test.png", 3);
    check("udpfs:/ART/test.png", 11, true);
    check("udpfs:/ART/test.png", 7, false, 7000);
    check("smb0:ART/test.png", 11);
    tex_file_reader_t reader;
    pos = reads = 0; abortAt = 1;
    void *block = texInitFileReader(&reader, 7, "udpfs:/ART/test.png");
    try { texReadFileFunction(&reader, data, sizeof(data)); assert(false); }
    catch (const char *why) { assert(!strcmp(why, "png read aborted") && reads == 1); }
    free(block);
}
''', encoding="utf-8")
    subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("UDPFS PNG reader: 43,444 bytes in 3 refills, short reads, EOF, cancellation and allocation fallback passed")
