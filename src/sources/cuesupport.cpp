/*
  Copyright 2026, Open-PS2-Loader contributors
  Licenced under Academic Free License version 3.0
  Review OpenUsbLd README & LICENSE files for further details.

  CUE (PS1-via-Ember) scan, path resolution and argument validation, plus the union that makes one
  PS1 list out of both cores' libraries. See include/cuesupport.h for the measured Ember contract
  this implements, and docs/EMBER-INTEGRATION-PLAN.md for its derivation.

  POSIX IO only -- the newlib port rejects direct fileXio use here, same rule as vcdsupport.c.
*/

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>  // errno/ENOENT in the absent-vs-contended split, mirroring vcdScanOpenDir
#include <malloc.h> // memalign -- the published list matches sbReadList's alignment
#include <sys/stat.h>

#include "include/ps1idcache.h"
#include "include/diaglog.h"
#include <time.h>
#include "include/opl.h"        // pulls <dirent.h> (opendir/readdir/DIR) + strcasecmp, like vcdsupport.c
#include "include/ioman.h"      // LOG
#include "include/textures.h"   // texDiscoverLoad + ERR_BAD_FILE (folder cover fallback)
#include "include/vcdsupport.h" // vcdFillGameList + vcdSortKey -- the POPSTARTER half of the union
#include "include/cuesupport.h"
#include "include/host.h"
#include "include/lang.h"
#include "include/retrogem.h"
#include "include/saveicon.h"

// The one CUE support instance (declared in include/cuesupport.h). Constant-initialized: it owns
// only the extension table the launch-path image probe matches against.
CueSupport gCueSupport;

// Path separator for a device prefix: '\\' for SMB (its prefix ends in a backslash), else '/'.
// Auto-detected from the trailing character so one code path serves mass/mmce/pfs and SMB alike.
// Same rule as vcdsupport.c's vcdSep(); kept local rather than shared so neither file's separator
// behaviour can be changed from under the other.
static char cueSep(const char *devPrefix)
{
    int n = (devPrefix != NULL) ? (int)strlen(devPrefix) : 0;
    return (n > 0 && devPrefix[n - 1] == '\\') ? '\\' : '/';
}

static const char *cueEmberFolder(void)
{
    // A configurable folder name can arrive later as a setting. Resolving it through this accessor
    // from the start keeps that change to one line and keeps every caller honest about the fact
    // that the folder NAME is not part of Ember's contract -- the ember.elf's DIRECTORY is.
    return EMBER_FOLDER_DEFAULT;
}

// Shared body for the two file probes: compose "<devPrefix><folder><sep><file>" and open() it.
static int cueResolveEmberFile(const char *devPrefix, const char *fileName, char *out, int outSize)
{
    int fd;

    if (out == NULL || outSize <= 0 || devPrefix == NULL || fileName == NULL)
        return 0;

    snprintf(out, outSize, "%s%s%c%s", devPrefix, cueEmberFolder(), cueSep(devPrefix), fileName);

    fd = open(out, O_RDONLY);
    if (fd < 0)
        return 0;
    close(fd);
    return 1;
}

int cueResolveEmber(const char *devPrefix, char *out, int outSize)
{
    return cueResolveEmberFile(devPrefix, EMBER_ELF_NAME, out, outSize);
}

int cueResolveEmberBios(const char *devPrefix, char *out, int outSize)
{
    return cueResolveEmberFile(devPrefix, EMBER_BIOS_NAME, out, outSize);
}

static void cueBuildGamesDir(const char *devPrefix, char *out, int outSize)
{
    if (out == NULL || outSize <= 0)
        return;
    if (devPrefix == NULL) {
        out[0] = '\0';
        return;
    }

    snprintf(out, outSize, "%s%s%c%s", devPrefix, cueEmberFolder(), cueSep(devPrefix), EMBER_GAMES_FOLDER);
}

int cueNameLaunchable(const char *name)
{
    if (name == NULL || name[0] == '\0')
        return 0;

    // Ember refuses any argument STARTING with ".." -- it compares buf[0] and buf[1] and never looks
    // further, so "..", "../x" and "..foo" are all refused. Match that, not the tidier "== ..".
    if (name[0] == '.' && name[1] == '.')
        return 0;

    // Scanner artefact: the current-directory entry is never a game.
    if (!strcmp(name, "."))
        return 0;

    // Ember's char scan refuses '/', ':' and '\\' ANYWHERE in the argument. On FAT/exFAT these
    // cannot appear in a directory entry, so in practice this fires only on a hand-typed argument
    // -- but it is the difference between a clear message and Ember dropping to the PS1 BIOS shell.
    if (strpbrk(name, "/:\\") != NULL)
        return 0;

    // Longer than Ember's own buffers can carry (see CUE_NAME_LAUNCH_MAX).
    if ((int)strlen(name) > CUE_NAME_LAUNCH_MAX)
        return 0;

    return 1;
}

// A PS1 game's own folder, where its dedicated VMCs live: <root>POPS<sep><name> for POPSTARTER,
// <root>EMBER<sep>games<sep><name> for Ember. Declared in saveicon.h; the 3D save icon reads from it.
int saveIconPs1Directory(const char *root, const char *name, int ember, char *out, int outSize)
{
    char base[SAVEICON_PATH_SIZE];
    int n, len = (int)strlen(root);
    char sep = len > 0 && root[len - 1] == '\\' ? '\\' : '/';

    if (name == NULL || name[0] == '\0' || strchr(name, '/') != NULL || strchr(name, '\\') != NULL ||
        strchr(name, ':') != NULL || !strcmp(name, ".") || !strcmp(name, "..") ||
        (ember && !cueNameLaunchable(name)))
        return 0;
    if (strlen(root) + strlen(cueEmberFolder()) + strlen("/games") >= sizeof(base))
        return 0;
    if (ember)
        cueBuildGamesDir(root, base, sizeof(base));
    else {
        n = snprintf(base, sizeof(base), "%sPOPS", root);
        if (n <= 0 || n >= (int)sizeof(base))
            return 0;
    }
    n = snprintf(out, outSize, "%s%c%s", base, sep, name);
    return n > 0 && n < outSize;
}

int cueBuildDiscArgument(const char *folder, const char *disc, char *out, int outSize)
{
    int length;

    if (out == NULL || outSize <= 0)
        return 0;
    out[0] = '\0';
    if (!cueNameLaunchable(folder) || !cueNameLaunchable(disc))
        return 0;
    length = (int)strlen(disc);
    if (length <= 4 || strcasecmp(disc + length - 4, ".cue") != 0)
        return 0;
    length = snprintf(out, outSize, "%s/%s", folder, disc);
    if (length < 0 || length >= outSize || length > CUE_NAME_LAUNCH_MAX) {
        out[0] = '\0';
        return 0;
    }
    return 1;
}

int cueBuildDiscPath(const char *devPrefix, const char *folder, const char *disc, char *out, int outSize)
{
    char games[288], argument[CUE_NAME_MAX];
    int length;

    if (out == NULL || outSize <= 0)
        return 0;
    out[0] = '\0';
    if (devPrefix == NULL || !cueBuildDiscArgument(folder, disc, argument, sizeof(argument)))
        return 0;
    cueBuildGamesDir(devPrefix, games, sizeof(games));
    length = snprintf(out, outSize, "%s%c%s%c%s", games, cueSep(devPrefix), folder, cueSep(devPrefix), disc);
    if (length < 0 || length >= outSize) {
        out[0] = '\0';
        return 0;
    }
    return 1;
}

// One discs.txt line: a UTF-8 BOM on the first, CRLF and blank lines are accepted; anything that
// is not a plain CUE filename refuses the whole list.
static int cueAppendDiscLine(cue_disc_list_t *list, char *line, int first, const char *folder)
{
    char argument[CUE_NAME_MAX];
    int length = (int)strlen(line);
    unsigned char *bytes = (unsigned char *)line;

    if (first && length >= 3 && bytes[0] == 0xef && bytes[1] == 0xbb && bytes[2] == 0xbf) {
        line += 3;
        length -= 3;
    }
    if (length > 0 && line[length - 1] == '\r')
        line[--length] = '\0';
    if (length == 0)
        return 1;
    for (int i = 0; i < length; i++) {
        if ((unsigned char)line[i] < 32 || (unsigned char)line[i] == 127)
            return 0;
    }
    if (list->count >= CUE_MAX_DISCS || !cueBuildDiscArgument(folder, line, argument, sizeof(argument)))
        return 0;
    memcpy(list->names[list->count++], line, length + 1);
    return 1;
}

// Stock mmceman answers a bare -1 for a missing file too. A complete listing of the folder proves the
// manifest absent; an unreadable one is never mistaken for "not present".
static int cueConfirmDiscListAbsent(const char *manifest)
{
    char parent[640];
    DIR *dir;
    struct dirent *entry;
    int length = (int)strlen(manifest) - 9; // strip the known "discs.txt" suffix
    int error;

    if (length <= 0 || length >= (int)sizeof(parent))
        return -1;
    memcpy(parent, manifest, length);
    parent[length] = '\0';
    dir = opendir(parent);
    if (dir == NULL)
        return -1;
    for (;;) {
        errno = 0;
        entry = readdir(dir);
        if (entry == NULL) {
            error = errno;
            closedir(dir);
            return error == 0 ? 0 : -1;
        }
        if (strcasecmp(entry->d_name, "discs.txt") == 0) {
            closedir(dir);
            return -1;
        }
    }
}

int cueReadDiscList(const char *devPrefix, const char *folder, cue_disc_list_t **outList)
{
    char games[288], path[640], line[CUE_NAME_MAX + 3];
    cue_disc_list_t *list;
    FILE *file;
    int c, length = 0, first = 1, bytes = 0, result;

    if (outList == NULL)
        return -1;
    *outList = NULL;
    if (devPrefix == NULL || !cueNameLaunchable(folder))
        return -1;
    cueBuildGamesDir(devPrefix, games, sizeof(games));
    result = snprintf(path, sizeof(path), "%s%c%s%cdiscs.txt", games, cueSep(devPrefix), folder, cueSep(devPrefix));
    if (result < 0 || result >= (int)sizeof(path))
        return -1;
    file = fopen(path, "rb");
    if (file == NULL) {
        if (errno == ENOENT || errno == ENOTDIR)
            return 0;
        return cueConfirmDiscListAbsent(path);
    }
    list = (cue_disc_list_t *)calloc(1, sizeof(*list));
    if (list == NULL) {
        fclose(file);
        return -1;
    }
    // Bound both entries and total input, including blank lines. Never publish a partial list.
    while ((c = fgetc(file)) != EOF) {
        if (++bytes > 8192 || c == '\0')
            goto invalid;
        if (c == '\n') {
            line[length] = '\0';
            if (!cueAppendDiscLine(list, line, first, folder))
                goto invalid;
            length = 0;
            first = 0;
        } else {
            if (length >= (int)sizeof(line) - 1)
                goto invalid;
            line[length++] = c;
        }
    }
    line[length] = '\0';
    if (ferror(file) || !cueAppendDiscLine(list, line, first, folder) || list->count == 0)
        goto invalid;
    fclose(file);
    *outList = list;
    return list->count;

invalid:
    LOG("[CUE] invalid or unreadable disc list: %s\n", path);
    fclose(file);
    free(list);
    return -1;
}

int cuePrepareLaunch(const char *devPrefix, const char *folder, const char *emberElf, char *argument, int argumentSize)
{
    cue_disc_list_t *list = NULL;
    char path[640];
    int count, selected = 0, fd, length;

    if (argument == NULL || argumentSize <= 0 || folder == NULL || emberElf == NULL)
        return 0;
    length = snprintf(argument, argumentSize, "%s", folder);
    if (length < 0 || length >= argumentSize)
        return 0;
    count = cueReadDiscList(devPrefix, folder, &list);
    if (count < 0) {
        host::ui().missingFile(_l(_STR_EMBER_DISCS_INVALID), folder);
        return 0;
    }
    if (count > 0) {
        if (count > 1)
            selected = host::ui().pickEmberDisc(folder, list);
        if (selected < 0) {
            free(list);
            return 0;
        }
        if (!cueBuildDiscArgument(folder, list->names[selected], argument, argumentSize) ||
            !cueBuildDiscPath(devPrefix, folder, list->names[selected], path, sizeof(path))) {
            free(list);
            host::ui().msgBox(_l(_STR_EMBER_DISC_ARGS_TOO_LONG), 0, NULL);
            return 0;
        }
        free(list);
    }
    // Both a bare folder and a selected-disc launch must fit the child loader's 256-byte
    // argument pool BEFORE tearing down the UI and the live network/device stack.
    if (2 * strlen(emberElf) + strlen(argument) + 3 > 256) {
        host::ui().msgBox(_l(_STR_EMBER_DISC_ARGS_TOO_LONG), 0, NULL);
        return 0;
    }
    if (count == 0)
        return 1; // no manifest: use the folder argument, after the same budget check
    fd = open(path, O_RDONLY);
    if (fd < 0) {
        host::ui().missingFile(_l(_STR_ERR_FILE_INVALID), path);
        return 0;
    }
    close(fd);
    return 1;
}

// The extensions Ember's io_find_disc accepts, in ITS priority order (.cue beats .exe beats .bin).
// The scan tests presence; cueResolveGameImage follows the order to pick the image Ember will use.
// A folder holding just a .bin is still a valid game. Case-insensitive, as io_find_disc's own
// strcasecmp is.
static const char *const cueDiscExts[] = {".cue", ".exe", ".bin"};

// CUE_IMAGE_* when d_name (length len) carries one of Ember's launchable image extensions, else 0.
// cueDiscExts is in CUE_IMAGE_* order, so a lower value is the image Ember prefers.
static int cueNameIsDiscImage(const char *name, int len)
{
    unsigned int i;

    if (len < 5)
        return 0; // shortest possible match is "x.cue"
    for (i = 0; i < sizeof(cueDiscExts) / sizeof(cueDiscExts[0]); i++) {
        if (strcasecmp(name + len - 4, cueDiscExts[i]) == 0)
            return (int)i + 1;
    }
    return 0;
}

// Is this directory entry a game folder? Settled by opening it, never by d_type: d_type is not
// dependable across this project's drivers (the MMCE theme scan learned that the hard way --
// mmceman on some clones reports a d_type that does not describe the entry), and a driver that
// mislabels a FILE as DT_DIR would put a stray file in the PS1 list with an X button that cannot
// work. The probe costs one opendir per entry, bounded by the number of folders.
//
// And being a folder is not enough. An Ember game is a folder holding a *.cue / *.exe / *.bin at
// its TOP level -- io_find_disc does not recurse -- so a folder without one is a row whose X button
// cannot work: an empty folder, or the group-VMC folders game installers drop into EMBER/games/
// (reported by CosmicScale, October 2026). The image test rides the same opendir the dir probe
// already pays for, so the scan costs no extra directory opens. It reads on past a .bin or .exe
// until a .cue turns up (or the folder ends), so the returned CUE_IMAGE_* is the image Ember will
// boot: the info screen's format badge (CosmicScale, November 2026).
static int cueEntryIsGame(const char *devPrefix, const char *gamesDir, const struct dirent *de)
{
    char probe[320];
    struct dirent *sub;
    DIR *d;
    int found = 0;

    // Separator comes from the DEVICE, not a hardcoded slash. cueBuildGamesDir already builds
    // gamesDir with cueSep(), so a prefix ending in a backslash would otherwise be probed as
    // "smb0:\\EMBER\\games/NAME" -- mixed, and rejected by any handler that cares. Latent today
    // (no backslash device lists Ember yet) and load-bearing the moment one does.
    snprintf(probe, sizeof(probe), "%s%c%s", gamesDir, cueSep(devPrefix), de->d_name);
    errno = 0;
    d = opendir(probe);
    if (d == NULL) {
        if (errno == 0 || errno == ENOENT || errno == ENOTDIR || errno == EPERM)
            return 0;
        // BDM FatFs answers a regular file with -FR_NO_PATH, which newlib turns into EIO, and lists
        // an exFAT name outside its code page as "?", which it then refuses to open. Neither is a
        // game, and one such entry must not empty the whole list (RiptOPL #594). Only a confirmed
        // folder that would not open is a read failure, which keeps the last-good list.
        LOG("[CUE] cannot open '%s' (errno %d)\n", probe, errno);
        struct stat st;
        if (stat(probe, &st) == 0 && S_ISDIR(st.st_mode))
            return -1;
        return 0;
    }

    while (found != CUE_IMAGE_CUE) {
        errno = 0;
        sub = readdir(d);
        if (sub == NULL) {
            if (errno != 0) {
                LOG("[CUE] cannot enumerate '%s' (errno %d)\n", probe, errno);
                found = -1;
            }
            break;
        }
        int kind = cueNameIsDiscImage(sub->d_name, (int)strlen(sub->d_name));
        if (kind && (!found || kind < found))
            found = kind;
    }
    closedir(d);

    if (!found)
        LOG("[CUE] skip (folder holds no .cue/.exe/.bin): %s\n", de->d_name);
    return found;
}

// The Ember half of the PS1 id cache, open for the length of one cueFillGameListUnsorted scan. A folder
// the cache already knows is a game is listed from the directory listing alone, as the PS2 list lists
// an ISO: the per-folder probe (one opendir and a walk of its files) runs only for folders it has not
// seen. NULL outside that scan, so other cueScanDir callers probe every folder as before.
static ps1_id_cache_t *cueScanCache;

static int cueCachedImage(const char *name)
{
    int image = 0;
    if (cueScanCache == NULL || !ps1CacheLookup(cueScanCache, name, NULL, &image, NULL, 0))
        return 0;
    return image >= CUE_IMAGE_CUE && image <= CUE_IMAGE_BIN ? image : 0;
}

// A folder the probe just found to be a game is remembered at once, with its image kind and any id its record already
// had. The record used to be written only when the folder's disc id was read, so a scan stopped part way (a launch)
// probed every new folder again on the next scan (one opendir and a walk of its files apiece).
static void cueRememberImage(const char *name, int image)
{
    char id[VCD_ID_MAX] = "";
    int flags = 0, cached = 0;
    if (cueScanCache == NULL)
        return;
    const int hit = ps1CacheLookup(cueScanCache, name, &flags, &cached, id, sizeof(id));
    ps1CachePut(cueScanCache, name, hit ? flags : 0, image, hit ? id : "");
}

int cueScanDir(const char *devPrefix, cue_entry_t **outList)
{
    char gamesDir[288];
    cue_entry_t *list = NULL;
    struct dirent *de;
    DIR *dir;
    int count = 0, capacity = 0;

    if (outList == NULL)
        return 0;
    *outList = NULL;
    if (devPrefix == NULL)
        return 0;

    // Probe core availability to interpret ambiguous directory-not-found errors, not to hide games.
    //
    // The absent-vs-contended split below reads errno to tell "this folder isn't here" (fine, 0 rows)
    // from "this device wouldn't answer" (a failure the caller must not mistake for emptiness). That
    // works only on drivers that actually report ENOENT, and this very file documents one that does
    // not: stock mmceman collapses every failure, including the card's own not-found reply, into a
    // bare -1 (the embedded fork reports ENOENT, see modules/mmce/mmceman/ORIGIN.txt).
    // There was never any reason to assume other block drivers are better behaved.
    //
    // The cost of getting it wrong is severe and was reported from hardware (FifthFox, iLink): a
    // device with a POPS library and NO EMBER folder returned -1 from this scan, ps1FillGameList
    // treated that as "device unreadable", and the ENTIRE PS1 list -- including the POPSTARTER
    // titles that had scanned perfectly -- stayed empty. USB and APA were fine because their driver
    // does report ENOENT.
    //
    // Keep valid game folders visible without a readable core. The launch path can explain the
    // missing ELF/BIOS and name its expected path instead of silently hiding the whole library.
    // gamesDir is scratch for the probe here -- cueResolveEmber writes the ELF path into it and we
    // discard that, then rebuild it as the games directory below. One buffer, not two, on a stack
    // this platform keeps small.
    int coreReadable = cueResolveEmber(devPrefix, gamesDir, sizeof(gamesDir));
    if (!coreReadable)
        LOG("[CUE] no readable ember.elf at '%s' -- listing games anyway\n", gamesDir);

    cueBuildGamesDir(devPrefix, gamesDir, sizeof(gamesDir));
    if (gamesDir[0] == '\0')
        return 0;

    errno = 0; // clear BEFORE opendir so the NULL branch reads THIS call's errno, not a stale one
    dir = opendir(gamesDir);
    if (dir == NULL) {
        // Absent-vs-contended split, identical in spirit to vcdScanOpenDir. A device with a POPS
        // folder and no EMBER folder is the ordinary case and MUST report 0 ("readable, nothing
        // here"), not a failure -- ps1FillGameList treats a failure from either half as a reason to
        // keep the whole last-good list, so getting this wrong would freeze the PS1 page of every
        // device that only uses one core.
        if (errno == ENOENT || (!coreReadable && (errno == 0 || errno == EPERM)))
            return 0;
        // Anything else: the directory could not be READ (bus contended, device mid-detach). Signal
        // failure so the caller preserves its last-good list rather than blanking the page.
        LOG("[CUE] cannot read '%s' (errno %d)\n", gamesDir, errno);
        return -1;
    }

    // Grow as rows are found. Use an arithmetic bound rather than a fixed title ceiling.
    const int maxEntries = (int)((~0u >> 1) / sizeof(cue_entry_t));
    while (1) {
        errno = 0;
        de = readdir(dir);
        if (de == NULL) {
            if (errno != 0)
                goto scan_failed; // a listing cut short is not the whole library
            break;
        }
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
            continue;

        // Refuse here what Ember would refuse at launch, so the list never offers a row whose X
        // button cannot work. A name with a separator cannot occur on FAT/exFAT; an over-long one
        // is a user mistake worth a log line rather than a silent dead row.
        if (!cueNameLaunchable(de->d_name)) {
            LOG("[CUE] skip (unlaunchable name): %s\n", de->d_name);
            continue;
        }
        // The row store caps names at ISO_GAME_NAME_MAX; a longer one would be truncated and then
        // resolve to a folder that does not exist.
        if ((int)strlen(de->d_name) > ISO_GAME_NAME_MAX) {
            LOG("[CUE] skip (name > %d chars): %s\n", ISO_GAME_NAME_MAX, de->d_name);
            continue;
        }
        // A launch stopping the worker ends the probes; what was probed is kept (cueRememberImage,
        // cueFillGameListUnsorted).
        if (cueScanCache != NULL && ioAbortRequested())
            goto scan_failed;
        int isGame = cueCachedImage(de->d_name);
        if (!isGame) {
            isGame = cueEntryIsGame(devPrefix, gamesDir, de);
            if (isGame > 0)
                cueRememberImage(de->d_name, isGame);
        }
        if (isGame < 0)
            goto scan_failed;
        if (!isGame)
            continue; // only folders with a top-level image Ember accepts are game rows

        if (count == capacity) {
            if (capacity == maxEntries)
                goto scan_failed;
            int grown = capacity == 0 ? 8 : (capacity > maxEntries / 2 ? maxEntries : capacity * 2);
            cue_entry_t *next = (cue_entry_t *)realloc(list, (size_t)grown * sizeof(cue_entry_t));
            if (next == NULL)
                goto scan_failed; // OOM: preserve the caller's current list rather than blank it
            list = next;
            capacity = grown;
        }
        snprintf(list[count].name, sizeof(list[count].name), "%s", de->d_name);
        list[count].image = (u8)isGame;
        count++;
    }
    closedir(dir);
    LOG("[CUE] scanned '%s': found %d entries\n", gamesDir, count);

    if (count == 0) {
        free(list);
        return 0;
    }

    *outList = list;
    return count;

scan_failed:
    LOG("[CUE] incomplete scan of '%s' -- keeping last-good list\n", gamesDir);
    free(list);
    closedir(dir);
    return -1;
}

typedef struct
{
    const char *key;
    const char *value;
} cue_setting_t;

constexpr int CUE_SETTINGS_MAX = 8191;

static int cueLineSetsKey(const char *line, int lineLen, const char *key)
{
    int i = 0;
    int keyLen;

    if (line == NULL || key == NULL || lineLen <= 0)
        return 0;

    while (i < lineLen && (line[i] == ' ' || line[i] == '\t'))
        i++;
    if (i >= lineLen || line[i] == '#' || line[i] == ';')
        return 0;

    keyLen = (int)strlen(key);
    if (keyLen <= 0 || i + keyLen > lineLen || strncasecmp(&line[i], key, keyLen) != 0)
        return 0;

    i += keyLen;
    while (i < lineLen && (line[i] == ' ' || line[i] == '\t'))
        i++;

    return i < lineLen && line[i] == ':';
}

static int cueRewriteSettings(const char *before, int len, const cue_setting_t *want, int wantCount, char *after, int afterSize)
{
    int out = 0;
    int lineStart;
    int j;

    if (before == NULL || after == NULL || len < 0 || afterSize < 0 || wantCount < 0)
        return -1;
    if (wantCount > 0 && want == NULL)
        return -1;

    if (wantCount == 0) {
        if (len > afterSize)
            return -1;
        if (len > 0)
            memcpy(after, before, len);
        return len;
    }

    lineStart = 0;
    while (lineStart < len) {
        int lineEnd = lineStart;
        int lineLen;
        int managed = 0;

        while (lineEnd < len && before[lineEnd] != '\n')
            lineEnd++;

        lineLen = lineEnd - lineStart;
        if (lineLen > 0 && before[lineStart + lineLen - 1] == '\r')
            lineLen--;

        for (j = 0; j < wantCount; j++) {
            if (cueLineSetsKey(&before[lineStart], lineLen, want[j].key)) {
                managed = 1;
                break;
            }
        }

        if (!managed) {
            if (out + lineLen + 1 > afterSize)
                return -1;
            if (lineLen > 0) {
                memcpy(&after[out], &before[lineStart], lineLen);
                out += lineLen;
            }
            after[out++] = '\n';
        }

        lineStart = (lineEnd < len) ? lineEnd + 1 : len;
    }

    for (j = 0; j < wantCount; j++) {
        int keyLen;
        int valueLen;

        if (want[j].value == NULL)
            continue;

        keyLen = (int)strlen(want[j].key);
        valueLen = (int)strlen(want[j].value);
        if (out + keyLen + 1 + valueLen + 1 > afterSize)
            return -1;

        memcpy(&after[out], want[j].key, keyLen);
        out += keyLen;
        after[out++] = ':';
        memcpy(&after[out], want[j].value, valueLen);
        out += valueLen;
        after[out++] = '\n';
    }

    return out;
}

static void cueWantSetting(cue_setting_t *list, int *count, const char *key, int setting, const char *const *values, int valueCount)
{
    if (list == NULL || count == NULL || key == NULL || values == NULL)
        return;
    if (setting < 0 || setting >= valueCount)
        return;

    list[*count].key = key;
    list[*count].value = (setting == 0) ? NULL : values[setting];
    (*count)++;
}

static int cueSettingsHaveValue(const cue_setting_t *want, int wantCount)
{
    int i;

    for (i = 0; i < wantCount; i++) {
        if (want[i].value != NULL)
            return 1;
    }
    return 0;
}

static int cueWriteAll(int fd, const char *data, int len)
{
    int done = 0;

    while (done < len) {
        int wrote = write(fd, &data[done], len - done);
        if (wrote <= 0)
            return 0;
        done += wrote;
    }
    return 1;
}

static int cueRewriteSettingsFile(const char *path, const cue_setting_t *want, int wantCount)
{
    char *before;
    char *after;
    int fd;
    int len = 0;
    int out;
    int existed = 0;

    if (path == NULL || want == NULL || wantCount <= 0)
        return 0;

    before = (char *)malloc(CUE_SETTINGS_MAX + 1);
    after = (char *)malloc(CUE_SETTINGS_MAX + 1);
    if (before == NULL || after == NULL) {
        free(before);
        free(after);
        LOG("[CUE] no memory to update %s -- left untouched\n", path);
        return 0;
    }

    fd = open(path, O_RDONLY);
    if (fd >= 0) {
        existed = 1;
        len = read(fd, before, CUE_SETTINGS_MAX + 1);
        close(fd);
        if (len < 0) {
            LOG("[CUE] cannot read %s -- left untouched\n", path);
            free(before);
            free(after);
            return 0;
        }
        if (len > CUE_SETTINGS_MAX) {
            LOG("[CUE] %s is larger than Ember's settings buffer -- left untouched\n", path);
            free(before);
            free(after);
            return 0;
        }
    } else if (!cueSettingsHaveValue(want, wantCount)) {
        free(before);
        free(after);
        return 1;
    }

    out = cueRewriteSettings(before, len, want, wantCount, after, CUE_SETTINGS_MAX);
    if (out < 0) {
        LOG("[CUE] rewritten settings would not fit in %s -- left untouched\n", path);
        free(before);
        free(after);
        return 0;
    }

    if (out == len && (out == 0 || memcmp(after, before, out) == 0)) {
        free(before);
        free(after);
        return 1;
    }

    if (out == 0) {
        int removed = 1;
        if (existed && len > 0) {
            if (unlink(path) == 0)
                LOG("[CUE] nothing left to keep in %s -- removed\n", path);
            else {
                LOG("[CUE] cannot remove %s -- previous settings remain\n", path);
                removed = 0;
            }
        }
        free(before);
        free(after);
        return removed;
    }

    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) {
        LOG("[CUE] cannot write %s -- previous Ember settings remain\n", path);
        free(before);
        free(after);
        return 0;
    }

    if (!cueWriteAll(fd, after, out)) {
        close(fd);
        if (existed) {
            fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
            if (fd >= 0) {
                int restored = (len == 0) || cueWriteAll(fd, before, len);
                close(fd);
                LOG("[CUE] write failed on %s -- original %s\n", path,
                    restored ? "restored" : "COULD NOT be restored");
            } else {
                LOG("[CUE] write failed on %s -- original COULD NOT be restored\n", path);
            }
        } else {
            unlink(path);
            LOG("[CUE] write failed on new %s -- partial file removed\n", path);
        }
        free(before);
        free(after);
        return 0;
    }

    out = close(fd);
    free(before);
    free(after);
    if (out < 0)
        LOG("[CUE] cannot close %s -- Ember settings save unconfirmed\n", path);
    return out >= 0;
}

int cueSaveGameSettings(const char *devPrefix, const char *name, config_set_t *configSet)
{
    static const char *const timingValues[] = {NULL, "auto", "ntsc", "pal"};
    static const char *const ditherValues[] = {NULL, "on", "off"};
    static const char *const shadingValues[] = {NULL, "15", "24"};
    static const char *const controllerValues[] = {NULL, "auto", "analog", "d2a"};
    cue_setting_t game[4];
    int nGame = 0;
    int value, n;
    char path[768];
    char sep;

    if (devPrefix == NULL || name == NULL || name[0] == '\0' ||
        !cueNameLaunchable(name) || configSet == NULL)
        return 0;

    if (configGetInt(configSet, CONFIG_ITEM_EMBER_TIMING, &value))
        cueWantSetting(game, &nGame, "timing", value, timingValues, EMBER_TIMING_COUNT);
    if (configGetInt(configSet, CONFIG_ITEM_EMBER_DITHER, &value))
        cueWantSetting(game, &nGame, "dither", value, ditherValues, EMBER_DITHER_COUNT);
    if (configGetInt(configSet, CONFIG_ITEM_EMBER_SHADING, &value))
        cueWantSetting(game, &nGame, "shading", value, shadingValues, EMBER_SHADING_COUNT);
    if (configGetInt(configSet, CONFIG_ITEM_EMBER_CONTROLLER, &value))
        cueWantSetting(game, &nGame, "controller", value, controllerValues, EMBER_CONTROLLER_COUNT);
    if (nGame == 0)
        return 1;

    sep = cueSep(devPrefix);
    n = snprintf(path, sizeof(path), "%s%s%c%s%c%s%c%s", devPrefix, cueEmberFolder(), sep,
                 EMBER_GAMES_FOLDER, sep, name, sep, EMBER_SETTINGS_NAME);
    if (n <= 0 || n >= (int)sizeof(path)) {
        LOG("[CUE] Ember game settings path is too long -- per-game settings left untouched\n");
        return 0;
    }
    return cueRewriteSettingsFile(path, game, nGame);
}

void cueApplySettings(const char *devPrefix, const char *name, config_set_t *configSet)
{
    static const char *const displayValues[] = {NULL, "240", "480", "480p"};
    static const char *const timingValues[] = {NULL, "auto", "ntsc", "pal"};
    static const char *const ditherValues[] = {NULL, "on", "off"};
    static const char *const shadingValues[] = {NULL, "15", "24"};
    static const char *const controllerValues[] = {NULL, "auto", "analog", "d2a"};
    cue_setting_t global[5];
    int nGlobal = 0;
    int n;
    char path[768];

    if (devPrefix == NULL)
        return;

    cueWantSetting(global, &nGlobal, "display", gEmberDisplay, displayValues, EMBER_DISPLAY_COUNT);
    cueWantSetting(global, &nGlobal, "timing", gEmberTiming, timingValues, EMBER_TIMING_COUNT);
    cueWantSetting(global, &nGlobal, "dither", gEmberDither, ditherValues, EMBER_DITHER_COUNT);
    cueWantSetting(global, &nGlobal, "shading", gEmberShading, shadingValues, EMBER_SHADING_COUNT);
    cueWantSetting(global, &nGlobal, "controller", gEmberController, controllerValues, EMBER_CONTROLLER_COUNT);

    if (nGlobal > 0) {
        n = snprintf(path, sizeof(path), "%s%s%c%s", devPrefix, cueEmberFolder(), cueSep(devPrefix), EMBER_SETTINGS_NAME);
        if (n > 0 && n < (int)sizeof(path))
            cueRewriteSettingsFile(path, global, nGlobal);
        else
            LOG("[CUE] Ember settings path is too long -- global settings left untouched\n");
    }
    if (configSet != NULL && name != NULL && name[0] != '\0' && cueNameLaunchable(name))
        cueSaveGameSettings(devPrefix, name, configSet);
}

// Ember's own choice of image for a folder, in io_find_disc's priority (.cue, then .exe, then .bin).
int cueResolveGameImage(const char *devPrefix, const char *name, char *out, int outSize)
{
    char gamesDir[288];
    char gameDir[320];
    struct dirent *de;
    DIR *dir;
    int best = (int)(sizeof(cueDiscExts) / sizeof(cueDiscExts[0]));
    int found = 0;

    if (out == NULL || outSize <= 0)
        return 0;
    out[0] = '\0';
    if (devPrefix == NULL || name == NULL || name[0] == '\0')
        return 0;

    cueBuildGamesDir(devPrefix, gamesDir, sizeof(gamesDir));
    if (gamesDir[0] == '\0')
        return 0;
    snprintf(gameDir, sizeof(gameDir), "%s%c%s", gamesDir, cueSep(devPrefix), name);

    dir = opendir(gameDir);
    if (dir == NULL) {
        LOG("[CUE] cannot probe '%s' while resolving Ember disc image\n", gameDir);
        return -1;
    }

    while ((de = readdir(dir)) != NULL) {
        int len = (int)strlen(de->d_name);

        if (len < 5)
            continue; // shortest possible match is "x.cue"
        for (int i = 0; i < best; i++) {
            if (strcasecmp(de->d_name + len - 4, cueDiscExts[i]) == 0) {
                int n = snprintf(out, outSize, "%s%c%s", gameDir, cueSep(devPrefix), de->d_name);
                if (n > 0 && n < outSize) {
                    best = i;
                    found = 1;
                }
                break;
            }
        }
    }
    closedir(dir);
    return found;
}

int CueSupport::gameHasImage(const char *devPrefix, const char *name)
{
    char imagePath[640];
    int result = cueResolveGameImage(devPrefix, name, imagePath, sizeof(imagePath));

    // Never let a failed PROBE block a launch: the folder may be there and merely unreadable this
    // instant, so report "has an image" and let Ember be the judge.
    if (result < 0)
        return 1;
    if (!result)
        LOG("[CUE] game folder '%s' holds no .cue/.bin/.exe\n", name);
    return result;
}

int cueResolveFirstDiscImage(const char *devPrefix, const char *name, char *out, int outSize)
{
    cue_disc_list_t *list = NULL;
    int count, resolved;

    // A multi-disc folder is identified by disc 1 -- the first discs.txt entry -- whichever disc
    // starts, matching the RetroGEM convention instead of whichever CUE readdir lists first.
    count = cueReadDiscList(devPrefix, name, &list);
    if (count > 0)
        resolved = cueBuildDiscPath(devPrefix, name, list->names[0], out, outSize);
    else
        resolved = count == 0 && cueResolveGameImage(devPrefix, name, out, outSize) == 1;
    free(list);
    return resolved;
}

void cuePrepareRetroGemBarcode(const char *devPrefix, const char *name)
{
    char imagePath[640];
    char gameID[RETROGEM_GAMEID_MAX];

    if (!gPopstarterRetroGemGameID || devPrefix == NULL || name == NULL || name[0] == '\0')
        return;

    // Best-effort launch metadata, never a gate. The art/CFG memo resolves the same image.
    if (cueResolveFirstDiscImage(devPrefix, name, imagePath, sizeof(imagePath)) &&
        retrogemGetPs1ImageGameID(imagePath, gameID, sizeof(gameID)) && gameID[0] != '\0')
        displayRetroGemGameID(gameID, 2);
}

int cueGameHasImage(const char *devPrefix, const char *name)
{
    return gCueSupport.gameHasImage(devPrefix, name);
}

// Info-screen #Size of an Ember row: the sum of the .bin tracks at the top of the game folder (a
// multi-track .cue names several, so the .cue alone says nothing). Top level only, as Ember reads.
unsigned int cueGameSizeMB(const char *devPrefix, const char *name)
{
    char gamesDir[288], gameDir[320], filePath[640];
    struct dirent *de;
    struct stat st;
    u64 total = 0;

    if (devPrefix == NULL || name == NULL || name[0] == '\0')
        return 0;
    cueBuildGamesDir(devPrefix, gamesDir, sizeof(gamesDir));
    if (gamesDir[0] == '\0' || snprintf(gameDir, sizeof(gameDir), "%s%c%s", gamesDir, cueSep(devPrefix), name) >= (int)sizeof(gameDir))
        return 0;
    DIR *dir = opendir(gameDir);
    if (dir == NULL)
        return 0;
    while ((de = readdir(dir)) != NULL) {
        int len = (int)strlen(de->d_name);
        if (len < 5 || strcasecmp(de->d_name + len - 4, ".bin") != 0)
            continue;
        if (snprintf(filePath, sizeof(filePath), "%s%c%s", gameDir, cueSep(devPrefix), de->d_name) < (int)sizeof(filePath) &&
            stat(filePath, &st) == 0 && S_ISREG(st.st_mode))
            total += (u64)st.st_size;
    }
    closedir(dir);
    return (unsigned int)(total >> 20);
}

int cueRenameGame(const char *devPrefix, const char *oldName, const char *newName)
{
    char gamesDir[288];
    char oldPath[320];
    char newPath[320];
    DIR *probe;

    // The NEW name has to satisfy Ember's argument rules, or the rename would succeed on disk and
    // leave behind a row that can never be launched.
    if (devPrefix == NULL || oldName == NULL || newName == NULL)
        return -1;
    if (!cueNameLaunchable(oldName) || !cueNameLaunchable(newName))
        return -1;
    if (!strcmp(oldName, newName))
        return 0;

    cueBuildGamesDir(devPrefix, gamesDir, sizeof(gamesDir));
    if (gamesDir[0] == '\0')
        return -1;
    if (snprintf(oldPath, sizeof(oldPath), "%s%c%s", gamesDir, cueSep(devPrefix), oldName) >= (int)sizeof(oldPath))
        return -1;
    if (snprintf(newPath, sizeof(newPath), "%s%c%s", gamesDir, cueSep(devPrefix), newName) >= (int)sizeof(newPath))
        return -1;

    // Refuse to clobber an existing folder. rename() over a non-empty directory is not portable
    // across the filesystems here, and silently merging two libraries would be worse than refusing.
    probe = opendir(newPath);
    if (probe != NULL) {
        closedir(probe);
        LOG("[CUE] rename refused, target exists: %s\n", newPath);
        return -1;
    }

    if (rename(oldPath, newPath) != 0) {
        LOG("[CUE] rename failed: %s -> %s (%d)\n", oldPath, newPath, errno);
        return -1;
    }
    return 0;
}

const char *cueImageFormat(const base_game_info_t *game)
{
    static const char *const formats[] = {"CUE", "EXE", "BIN"};

    if (!cueIsCueEntry(game) || game->media < CUE_IMAGE_CUE || game->media > CUE_IMAGE_BIN)
        return NULL;
    return formats[game->media - CUE_IMAGE_CUE];
}

int cueIsCueEntry(const base_game_info_t *game)
{
    return (game != NULL && strcasecmp(game->extension, CUE_ROW_EXTENSION) == 0);
}

// Merged-list comparator. Sorts by the same visible key the VCD-only scan always used, so turning
// on Ember cannot reorder anyone's existing PS1 list. The extension tie-break is not cosmetic: two
// rows CAN share a display name (the same game held for both cores is the expected case), and
// without a deterministic tie-break qsort would be free to swap them between rescans, making rows
// appear to jump around on every refresh.
static int ps1RowCmp(const void *a, const void *b)
{
    const base_game_info_t *ga = (const base_game_info_t *)a;
    const base_game_info_t *gb = (const base_game_info_t *)b;
    int r = strcasecmp(vcdSortKey(ga->name), vcdSortKey(gb->name));

    if (r != 0)
        return r;
    return strcasecmp(ga->extension, gb->extension);
}

// Build the Ember half without sorting it yet. The merged PS1 path sorts the final union once;
// standalone UDPFS/UDPBD callers go through cueFillGameList below, which sorts this list directly.
static int cueFillGameListUnsorted(const char *devPrefix, base_game_info_t **outGames)
{
    cue_entry_t *entries = NULL;
    base_game_info_t *games;
    int n, i;

    if (outGames == NULL)
        return 0;

    char cachePath[320];
    cueScanCache = NULL;
    if (devPrefix != NULL && strncmp(devPrefix, "pfs", 3) != 0 &&
        snprintf(cachePath, sizeof(cachePath), "%s%s%c%s", devPrefix, cueEmberFolder(), cueSep(devPrefix), PS1_ID_CACHE_FILE) < (int)sizeof(cachePath))
        cueScanCache = ps1CacheOpen(cachePath);
    n = cueScanDir(devPrefix, &entries);
    if (n < 0) {
        // A partial scan must not drop the rows it never reached; the folders it did probe are kept.
        ps1CacheCloseKeep(cueScanCache);
        cueScanCache = NULL;
        return -1; // could not read the device, or a launch stopped it -> caller preserves its list
    }
    if (n == 0) {
        ps1CacheDiscard(cueScanCache); // nothing to keep; no EMBER folder is created for an empty file
        cueScanCache = NULL;
        free(entries);
        free(*outGames);
        *outGames = NULL;
        return 0;
    }

    games = (base_game_info_t *)memalign(64, n * sizeof(base_game_info_t));
    if (games == NULL) {
        ps1CacheDiscard(cueScanCache);
        cueScanCache = NULL;
        free(entries);
        return -1;
    }
    memset(games, 0, n * sizeof(base_game_info_t));

    // A disc the cache does not know is read now, once, as the PS2 scan reads a new ISO for games.bin. A long first
    // scan writes what it has read every few seconds, and a stopped one keeps it, so no disc is read twice.
    const clock_t settleStart = clock();
    clock_t savedAt = settleStart;
    int known = 0, read = 0;
    for (i = 0; i < n; i++) {
        // IDENTITY is the folder name, and it stays the folder name: it is Ember's launch argument,
        // and art / per-game CFG / favourites all key off it. Exactly the discipline the VCD rows
        // use with their filename.
        snprintf(games[i].name, sizeof(games[i].name), "%s", entries[i].name);
        snprintf(games[i].startup, sizeof(games[i].startup), "%s", entries[i].name);
        snprintf(games[i].extension, sizeof(games[i].extension), "%s", CUE_ROW_EXTENSION);
        games[i].parts = 1;
        games[i].format = GAME_FORMAT_ISO; // harmless; the row's extension gates the launch path
        games[i].media = entries[i].image; // CUE_IMAGE_*: unused by PS1 rows otherwise (see cuesupport.h)
        // Share the PS1-row id memo the VCD rows use: name + device root, string work only -- the
        // RetroGEM art/CFG id for this row resolves lazily from here, never on the scan path.
        gVcdSupport.noteScanDir(entries[i].name, devPrefix, PS1_ROW_CUE);
        // Settle the id now, from the cache or one disc read (VcdSupport::settleRowId), so browsing
        // never reads a disc. The record also keeps the image kind for the next scan's listing.
        // A launch stopping the worker ends the settling: nothing more is read, and what was read is kept.
        if (cueScanCache != NULL && ioAbortRequested()) {
            ps1CacheCloseKeep(cueScanCache); // what was read so far stays read; no row is dropped
            cueScanCache = NULL;
        }
        if (cueScanCache != NULL) {
            if (gVcdSupport.settleRowId(cueScanCache, entries[i].name, entries[i].name, PS1_ROW_CUE, devPrefix,
                                        entries[i].image) == VcdSupport::PS1_SETTLE_KNOWN)
                known++;
            else
                read++;
            if (read > 0 && clock() - savedAt >= PS1_SCAN_SAVE_INTERVAL) {
                ps1CacheSave(cueScanCache);
                savedAt = clock();
            }
        }
    }
    if (cueScanCache != NULL && ps1CacheClose(cueScanCache) != 0)
        LOG("[CUE] could not write the Ember id cache (errno %d); ids are read again next session\n", errno);
    cueScanCache = NULL;
    if (read > 0)
        diagLog("list: PS1 ids %s: %d known, %d read (%d ms)", cachePath, known, read,
                (int)((clock() - settleStart) / (CLOCKS_PER_SEC / 1000)));

    free(entries);
    // The replacement is complete: only now release the published last-good list. On allocation or
    // scan failure above it remains untouched for the caller to keep displaying.
    free(*outGames);
    *outGames = games;
    return n;
}

int cueFillGameList(const char *devPrefix, base_game_info_t **outGames)
{
    int count = cueFillGameListUnsorted(devPrefix, outGames);

    if (count > 1 && gAutosort)
        qsort(*outGames, count, sizeof(base_game_info_t), &ps1RowCmp);
    return count;
}

static int ps1ScanIncomplete; // queried immediately by the serialized IO scanner

/* Interface > PS1 Duplicates (from RIPPS2 build 126): a game kept both as a POPSTARTER VCD and as an
   Ember image shows once, as the one picked. Two rows are twins when their names match ignoring
   letter case, a POPSTARTER prefix ("XX.", "SB.", "EL.", "SM.") and a leading disc ID ("SLUS_005.94."
   followed by '.', '_', ' ' or '-'), the same forms the VCD list parser recognises. Display only:
   nothing on the device changes, and Both (the default) keeps both rows. */
static const char *ps1TwinKey(const char *name)
{
    const char *id;
    int i;

    if (strlen(name) > 3 && name[2] == '.' &&
        (!strncasecmp(name, "XX", 2) || !strncasecmp(name, "SB", 2) || !strncasecmp(name, "EL", 2) || !strncasecmp(name, "SM", 2)))
        name += 3;
    if (strlen(name) <= 12)
        return name;
    // Disc ID shape: 4 letters or digits, '_', 3 digits, '.', 2 digits, then a separator.
    id = name;
    for (i = 0; i < 4; i++)
        if (!isalnum((unsigned char)id[i]))
            return name;
    if (id[4] != '_' || id[8] != '.')
        return name;
    for (i = 5; i < 11; i++)
        if (i != 8 && !isdigit((unsigned char)id[i]))
            return name;
    if (id[11] == '.' || id[11] == '_' || id[11] == ' ' || id[11] == '-')
        return name + 12;
    return name;
}

// rows holds vcdCount VCD rows, then cueCount Ember rows. Returns the number of rows kept, packed at
// the front in their order; `parallel` (stride bytes per row, may be NULL) is packed the same way.
// Out of memory keeps every row (the setting is cosmetic, the list is not).
int ps1DropTwins(base_game_info_t *rows, void *parallel, size_t stride, int vcdCount, int cueCount, int prefer)
{
    typedef struct
    {
        const char *key; // ps1TwinKey of the row's name
        int row;
    } ps1_twin_t;
    struct Twin
    {
        static int cmp(const void *a, const void *b)
        {
            const ps1_twin_t *ta = (const ps1_twin_t *)a, *tb = (const ps1_twin_t *)b;
            int r = strcasecmp(ta->key, tb->key);
            return r != 0 ? r : ta->row - tb->row;
        }
    };
    int i, out = 0, total = vcdCount + cueCount;
    unsigned char *drop;
    ps1_twin_t *order;

    if (prefer == PS1_DUP_BOTH || vcdCount <= 0 || cueCount <= 0)
        return total;
    drop = (unsigned char *)calloc(total, 1);
    order = (ps1_twin_t *)malloc((size_t)total * sizeof(ps1_twin_t));
    if (drop == NULL || order == NULL) {
        free(drop);
        free(order);
        return total;
    }
    // Group rows by twin key in O(n log n) (the pairwise search was O(VCD x Ember)). In a group that holds
    // both cores, Ember preference hides its VCDs; POPSTARTER preference hides its Ember copies.
    for (i = 0; i < total; i++) {
        order[i].key = ps1TwinKey(rows[i].name);
        order[i].row = i;
    }
    qsort(order, total, sizeof(ps1_twin_t), Twin::cmp);
    for (i = 0; i < total;) {
        int end = i + 1, vcds = order[i].row < vcdCount, cues = order[i].row >= vcdCount;
        while (end < total && !strcasecmp(order[i].key, order[end].key)) {
            if (order[end].row < vcdCount)
                vcds++;
            else
                cues++;
            end++;
        }
        if (vcds && cues)
            for (int k = i; k < end; k++)
                if ((prefer == PS1_DUP_EMBER) == (order[k].row < vcdCount))
                    drop[order[k].row] = 1;
        i = end;
    }
    free(order);
    for (i = 0; i < total; i++) {
        if (!drop[i]) {
            if (out != i) {
                rows[out] = rows[i];
                if (parallel != NULL)
                    memcpy((char *)parallel + (size_t)out * stride, (char *)parallel + (size_t)i * stride, stride);
            }
            out++;
        }
    }
    free(drop);
    return out;
}

int ps1GameListNeedsRetry(void)
{
    return ps1ScanIncomplete;
}

int ps1FillGameList(const char *devPrefix, base_game_info_t **outGames, int previousCount, const char *cuePrefix)
{
    base_game_info_t *vcdGames = NULL, *cueGames = NULL, *merged = NULL;
    int vcdCount, cueCount, retainedVcd = 0, retainedCue = 0, total, i;

    ps1ScanIncomplete = 0;
    if (outGames == NULL)
        return 0;

    vcdCount = vcdFillGameList(devPrefix, &vcdGames);
    cueCount = cueFillGameListUnsorted(cuePrefix != NULL ? cuePrefix : devPrefix, &cueGames);
    ps1ScanIncomplete = vcdCount < 0 || cueCount < 0;
    if (vcdCount < 0 && cueCount < 0) {
        // No new data from either core; do not churn the old allocation.
        free(vcdGames);
        free(cueGames);
        return -1;
    }

    // Each caller already owns the published row count. Reuse ONLY the failed core's last-good
    // rows; a successful (even empty) scan replaces that core. Do not keep another full library
    // cache, which wastes EE RAM and risks mixing rows from different devices.
    if (*outGames != NULL && previousCount > 0 && ps1ScanIncomplete) {
        for (i = 0; i < previousCount; i++) {
            if (cueIsCueEntry(&(*outGames)[i])) {
                if (cueCount < 0)
                    retainedCue++;
            } else if (vcdCount < 0)
                retainedVcd++;
        }
    }

    // A failed half with no retained rows and an empty other half cannot prove the device empty.
    // Keep the entire last-good list as before. A readable nonempty half is still published on
    // first boot, and subsequent alternating failures can combine both previously seen halves.
    if ((vcdCount < 0 && cueCount <= 0 && retainedVcd == 0) ||
        (cueCount < 0 && vcdCount <= 0 && retainedCue == 0)) {
        free(vcdGames);
        free(cueGames);
        LOG("[PS1] incomplete empty scan -- keeping last-good list\n");
        return -1;
    }
    if (vcdCount < 0) {
        LOG("[PS1] POPS scan failed -- retaining last-good POPS rows\n");
        free(vcdGames);
        vcdGames = NULL;
        vcdCount = 0;
    }
    if (cueCount < 0) {
        LOG("[PS1] EMBER scan failed -- retaining last-good Ember rows\n");
        free(cueGames);
        cueGames = NULL;
        cueCount = 0;
    }

    const int maxEntries = (int)((~0u >> 1) / sizeof(base_game_info_t));
    if (vcdCount > maxEntries || cueCount > maxEntries - vcdCount ||
        retainedVcd > maxEntries - vcdCount - cueCount ||
        retainedCue > maxEntries - vcdCount - cueCount - retainedVcd) {
        free(vcdGames);
        free(cueGames);
        ps1ScanIncomplete = 1;
        return -1;
    }
    total = vcdCount + cueCount + retainedVcd + retainedCue;
    if (total == 0) {
        // Both cores scanned successfully and neither has PS1 titles.
        free(*outGames);
        *outGames = NULL;
        free(vcdGames);
        free(cueGames);
        return 0;
    }

    // Allocate the replacement before releasing any published rows. If allocation fails, keep
    // the old list and report a retryable scan failure instead of turning an OOM into an empty page.
    merged = (base_game_info_t *)memalign(64, total * sizeof(base_game_info_t));
    if (merged == NULL) {
        free(vcdGames);
        free(cueGames);
        LOG("[PS1] merge alloc failed (%d rows) -- keeping last-good list\n", total);
        return -1;
    }

    int vcdTotal = vcdCount, cueTotal = cueCount;
    if (vcdCount > 0)
        memcpy(merged, vcdGames, vcdCount * sizeof(base_game_info_t));
    if (retainedVcd > 0) {
        for (i = 0; i < previousCount; i++)
            if (!cueIsCueEntry(&(*outGames)[i]))
                merged[vcdTotal++] = (*outGames)[i];
    }
    if (cueCount > 0)
        memcpy(merged + vcdTotal, cueGames, cueCount * sizeof(base_game_info_t));
    if (retainedCue > 0) {
        for (i = 0; i < previousCount; i++)
            if (cueIsCueEntry(&(*outGames)[i]))
                merged[vcdTotal + cueTotal++] = (*outGames)[i];
    }
    free(vcdGames);
    free(cueGames);
    free(*outGames);

    total = ps1DropTwins(merged, NULL, 0, vcdTotal, cueTotal, gPs1Duplicates);

    // As before, keep the two cores' scan order when sorting is disabled.
    if (gAutosort && total > 1)
        qsort(merged, total, sizeof(base_game_info_t), &ps1RowCmp);

    *outGames = merged;
    return total;
}
