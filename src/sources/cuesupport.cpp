/*
  Copyright 2026, Open-PS2-Loader contributors
  Licenced under Academic Free License version 3.0
  Review OpenUsbLd README & LICENSE files for further details.

  CUE (PS1-via-Ember) scan, path resolution and argument validation, plus the union that makes one
  PS1 list out of both cores' libraries. See include/cuesupport.h for the measured Ember contract
  this implements, and docs/EMBER-INTEGRATION-PLAN.md for its derivation.

  POSIX I/O for ordinary paths. UDPFS uses its raw directory records for sizes
  that POSIX readdir does not expose.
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

#include "include/opl.h"        // pulls <dirent.h> (opendir/readdir/DIR) + strcasecmp, like vcdsupport.c
#include "include/ioman.h"      // LOG
#include "include/textures.h"   // texDiscoverLoad + ERR_BAD_FILE (folder cover fallback)
#include "include/vcdsupport.h" // vcdFillGameList + vcdSortKey -- the POPSTARTER half of the union
#include "include/system.h"     // POPS_FOLDER for restoring cached row directories
#include "include/cuesupport.h"
#include "include/host.h"
#include "include/lang.h"
#include "include/mmcesupport.h" // mmceSendGameID
#include "include/retrogem.h"
#include "include/saveicon.h"

#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>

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

// The folder NAME is not part of Ember's contract, the ember.elf's DIRECTORY is. An APA mount without
// its slash is an __.EMBER partition that is this folder itself: pfs1:/ember.elf, pfs1:/games/.
static const char *cueEmberFolder(const char *devPrefix)
{
    return !strcmp(devPrefix, "pfs0:") || !strcmp(devPrefix, "pfs1:") ? "" : EMBER_FOLDER_DEFAULT;
}

// Shared body for the two file probes: compose "<devPrefix><folder><sep><file>" and open() it.
static int cueResolveEmberFile(const char *devPrefix, const char *fileName, char *out, int outSize)
{
    int fd;

    if (out == NULL || outSize <= 0 || devPrefix == NULL || fileName == NULL)
        return 0;

    snprintf(out, outSize, "%s%s%c%s", devPrefix, cueEmberFolder(devPrefix), cueSep(devPrefix), fileName);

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

    snprintf(out, outSize, "%s%s%c%s", devPrefix, cueEmberFolder(devPrefix), cueSep(devPrefix), EMBER_GAMES_FOLDER);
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
    if (strlen(root) + strlen(cueEmberFolder(root)) + strlen("/games") >= sizeof(base))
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

// Ember's image preference, shared by the scan and fallback resolver.
static const char *const cueDiscExts[] = {".cue", ".exe", ".bin"};

// When checking for an ambiguous manifest miss, continue to EOF even after a
// CUE is found. Never publish a candidate from a partial or unreadable listing.
static int cueScanImageDirectory(const char *directory, char sep, char *out, int outSize, int confirmAbsent)
{
    DIR *dir = opendir(directory);
    if (out != NULL && outSize > 0)
        out[0] = '\0';
    if (dir == NULL)
        return -1;

    int best = (int)(sizeof(cueDiscExts) / sizeof(cueDiscExts[0]));
    int result = 0;
    const size_t length = strlen(directory);
    const char separator[2] = {sep, '\0'};
    const char *join = length > 0 && directory[length - 1] == sep ? "" : separator;
    while (confirmAbsent || best != 0) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (entry == NULL) {
            if (errno != 0)
                result = -1;
            break;
        }
        if (confirmAbsent && !strcasecmp(entry->d_name, "discs.txt")) {
            result = -1;
            break;
        }
        if (out == NULL || outSize <= 0)
            continue;
        const size_t len = strlen(entry->d_name);
        if (len < 5)
            continue;
        for (int i = 0; i < best; i++) {
            if (!strcasecmp(entry->d_name + len - 4, cueDiscExts[i])) {
                if (length + strlen(join) + len < (size_t)outSize) {
                    snprintf(out, outSize, "%s%s%s", directory, join, entry->d_name);
                    best = i;
                    result = 1;
                }
                break;
            }
        }
    }
    closedir(dir);
    if (result < 0 && out != NULL && outSize > 0)
        out[0] = '\0';
    return result;
}

// Stock mmceman may report an ambiguous open failure. A complete directory
// listing proves absence; reuse that listing for image selection if requested.
static int cueConfirmDiscListAbsent(const char *manifest, char sep, char *out, int outSize)
{
    char parent[640];
    int length = (int)strlen(manifest) - 9;
    if (length <= 0 || length >= (int)sizeof(parent))
        return -1;
    memcpy(parent, manifest, length);
    parent[length] = '\0';
    return cueScanImageDirectory(parent, sep, out, outSize, 1) < 0 ? -1 : 0;
}

static int cueReadDiscListWithImage(const char *devPrefix, const char *folder, cue_disc_list_t **outList,
                                    char *out, int outSize, int *scanned)
{
    char games[288], path[640], line[CUE_NAME_MAX + 3];
    cue_disc_list_t *list;
    FILE *file;
    int c, length = 0, first = 1, bytes = 0, result;

    if (scanned != NULL)
        *scanned = 0;
    if (outList == NULL)
        return -1;
    *outList = NULL;
    if (devPrefix == NULL || !cueNameLaunchable(folder))
        return -1;
    cueBuildGamesDir(devPrefix, games, sizeof(games));
    result = snprintf(path, sizeof(path), "%s%c%s%cDiscs.txt", games, cueSep(devPrefix), folder, cueSep(devPrefix));
    if (result < 0 || result >= (int)sizeof(path))
        return -1;
    errno = 0;
    file = fopen(path, "rb");
    if (file == NULL && errno == ENOENT) {
        // Ember opens Discs.txt; PFS and NFS tell it from the discs.txt our guide used to name.
        path[result - 9] = 'd';
        file = fopen(path, "rb");
    }
    if (file == NULL) {
        const int error = errno;
        // BDM exposes raw FatFs FRESULT values, not POSIX errno.
        // FR_INT_ERR (2) is NOT ENOENT on mass devices. FatFs dread can mask
        // read errors as EOF, so never use a listing to excuse another FatFs error.
        if (!strncmp(path, "mass", 4))
            return (error == 4 || error == 5) ? 0 : -1;
        if (error == ENOENT || error == ENOTDIR)
            return 0;
        if (scanned != NULL)
            *scanned = 1;
        return cueConfirmDiscListAbsent(path, cueSep(devPrefix), out, outSize);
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

int cueReadDiscList(const char *devPrefix, const char *folder, cue_disc_list_t **outList)
{
    return cueReadDiscListWithImage(devPrefix, folder, outList, NULL, 0, NULL);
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

// A folder holding just a .bin is still a valid game. Case-insensitive, like Ember.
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

// Confirm candidate game folders by opening them. On local devices d_type is not
// dependable across this project's drivers (the MMCE theme scan learned that the hard way --
// mmceman on some clones reports a d_type that does not describe the entry), and a driver that
// mislabels a FILE as DT_DIR would put a stray file in the PS1 list with an X button that cannot
// work. The probe costs one opendir per entry, bounded by the number of folders.
//
// And being a folder is not enough. An Ember game is a folder holding a *.cue / *.exe / *.bin at
// its TOP level -- io_find_disc does not recurse -- so a folder without one is a row whose X button
// cannot work: an empty folder, or the group-VMC folders game installers drop into EMBER/games/
// (reported by CosmicScale, October 2026). One supported image proves membership.
// A CUE also proves the preferred format; after a BIN or EXE, defer the format lookup to Info.
static int cueEntryIsGame(const char *devPrefix, const char *gamesDir, const struct dirent *de)
{
    char probe[320];
    struct dirent *sub;
    DIR *d;
    int found = 0;

    // UDPFS DREAD carries the server's mode. Avoid a failed network open on a
    // known regular file. Unknown entries and local drivers still need the probe.
    if (!strncmp(devPrefix, "udpfs:", 6) && de->d_type == DT_REG)
        return 0;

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

    while (!found) {
        errno = 0;
        sub = readdir(d);
        if (sub == NULL) {
            if (errno != 0) {
                LOG("[CUE] cannot enumerate '%s' (errno %d)\n", probe, errno);
                found = -1;
            }
            break;
        }
        found = cueNameIsDiscImage(sub->d_name, (int)strlen(sub->d_name));
    }
    closedir(d);

    if (!found)
        LOG("[CUE] skip (folder holds no .cue/.exe/.bin): %s\n", de->d_name);
    return found > CUE_IMAGE_CUE ? CUE_IMAGE_PENDING : found;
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

    // List games independently of the core. Probe ember.elf only when a legacy
    // driver returns an ambiguous directory-open error: a missing core AND an
    // ambiguous missing games folder must still allow the POPS library to load.
    // Successful directory opens, definite absence, and explicit I/O failures
    // need no extra storage access.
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
        const int openError = errno;
        // BDM returns raw FatFs FRESULTs: 4/5 mean absence, 1/2 mean errors.
        if (!strncmp(gamesDir, "mass", 4))
            return (openError == 4 || openError == 5) ? 0 : -1;
        if (openError == ENOENT || openError == ENOTDIR)
            return 0;
        if (openError == 0 || openError == EPERM) {
            char corePath[sizeof(gamesDir)];
            if (!cueResolveEmber(devPrefix, corePath, sizeof(corePath)))
                return 0;
        }
        // Explicit or unresolved I/O failure: preserve the last-good list.
        LOG("[CUE] cannot read '%s' (errno %d)\n", gamesDir, openError);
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
        int isGame = cueEntryIsGame(devPrefix, gamesDir, de);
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

// Ember's own spellings, and the order the choices are saved in: a value keeps its place.
const ember_setting_t emberSettings[EMBER_SETTING_COUNT] = {
    {"display", CONFIG_OPL_EMBER_DISPLAY_MODE, NULL, {NULL, "240", "480", "480p"}},
    {"deinterlace", CONFIG_OPL_EMBER_DEINTERLACE, CONFIG_ITEM_EMBER_DEINTERLACE, {NULL, "blend", "weave", "progressive"}},
    {"deflicker", CONFIG_OPL_EMBER_DEFLICKER, CONFIG_ITEM_EMBER_DEFLICKER, {NULL, "on", "off"}},
    {"shading", CONFIG_OPL_EMBER_SHADING, CONFIG_ITEM_EMBER_SHADING, {NULL, "15", "24", "24d"}},
    {"dither", CONFIG_OPL_EMBER_DITHER, CONFIG_ITEM_EMBER_DITHER, {NULL, "on", "off"}},
    {"timing", CONFIG_OPL_EMBER_TIMING, CONFIG_ITEM_EMBER_TIMING, {NULL, "auto", "ntsc", "pal"}},
    {"controller", CONFIG_OPL_EMBER_CONTROLLER, CONFIG_ITEM_EMBER_CONTROLLER, {NULL, "auto", "analog", "d2a"}},
    {"memory card", CONFIG_OPL_EMBER_MEMORY_CARD, CONFIG_ITEM_EMBER_MEMORY_CARD, {NULL, "vmc", "ps2", "ps1", "mmce"}},
    {"menu", CONFIG_OPL_EMBER_MENU, CONFIG_ITEM_EMBER_MENU, {NULL, "on", "alt", "off"}},
    {"debug", CONFIG_OPL_EMBER_DEBUG, NULL, {NULL, "on", "off"}},
};

// An out-of-range value (hand-edited, or from a later build) must not be written into anyone's file.
int cueGetSetting(config_set_t *configSet, const char *configKey, int setting)
{
    const char *const *values = emberSettings[setting].values;
    int value;

    if (!configGetInt(configSet, configKey, &value) || value < 0 || value >= EMBER_VALUES_MAX || (value > 0 && values[value] == NULL))
        return EMBER_SETTING_UNSET;
    return value;
}

static void cueWantSetting(cue_setting_t *list, int *count, int setting, int value)
{
    if (value == EMBER_SETTING_UNSET)
        return;

    list[*count].key = emberSettings[setting].key;
    list[*count].value = emberSettings[setting].values[value];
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

// A network read may return just the data preceding an error. Never use
// that prefix alone to choose an exit device or rewrite the settings.
static int cueReadSettings(int fd, char *text, int limit)
{
    int len = 0;
    while (len < limit) {
        int n = read(fd, text + len, limit - len);
        if (n < 0)
            return -1;
        if (n == 0)
            break;
        len += n;
    }
    return len;
}

// Ember takes the last occurrence of any of the three global exit keys.
static int cueSettingsExitPathIsApa(const char *text, int len)
{
    int start = 0, apa = 0;

    while (text != NULL && start < len) {
        int end = start;
        while (end < len && text[end] != '\n')
            end++;
        if (cueLineSetsKey(&text[start], end - start, "exit path") ||
            cueLineSetsKey(&text[start], end - start, "exit_path") ||
            cueLineSetsKey(&text[start], end - start, "exitpath")) {
            const char *v = (const char *)memchr(&text[start], ':', end - start) + 1;
            while (v < &text[end] && (*v == ' ' || *v == '\t'))
                v++;
            apa = &text[end] - v > 5 && strncasecmp(v, "hdd", 3) == 0 &&
                  (v[3] == '0' || v[3] == '1') && v[4] == ':' && (unsigned char)v[5] > ' ';
        }
        start = end + 1;
    }
    return apa;
}

int cueEmberExitPathIsApa(const char *emberElf)
{
    const char *slash = (emberElf != NULL) ? strrchr(emberElf, '/') : NULL;
    const char *back = (emberElf != NULL) ? strrchr(emberElf, '\\') : NULL;
    char path[320];
    char *text;
    int fd, len, apa;

    if (back != NULL && (slash == NULL || back > slash))
        slash = back;
    if (slash == NULL ||
        snprintf(path, sizeof(path), "%.*s%s", (int)(slash - emberElf + 1), emberElf, EMBER_SETTINGS_NAME) >= (int)sizeof(path))
        return 0;
    fd = open(path, O_RDONLY);
    if (fd < 0)
        return 0;
    text = (char *)malloc(CUE_SETTINGS_MAX);
    len = (text != NULL) ? cueReadSettings(fd, text, CUE_SETTINGS_MAX) : -1;
    close(fd);
    apa = len > 0 && cueSettingsExitPathIsApa(text, len);
    free(text);
    return apa;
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
        len = cueReadSettings(fd, before, CUE_SETTINGS_MAX + 1);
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
                (void)restored; // the restore runs either way; only a LOG build reports it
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
    cue_setting_t game[EMBER_SETTING_COUNT];
    int nGame = 0;
    int i, n;
    char path[768];
    char sep;

    if (devPrefix == NULL || name == NULL || name[0] == '\0' ||
        !cueNameLaunchable(name) || configSet == NULL)
        return 0;

    for (i = 0; i < EMBER_SETTING_COUNT; i++) {
        if (emberSettings[i].gameKey != NULL)
            cueWantSetting(game, &nGame, i, cueGetSetting(configSet, emberSettings[i].gameKey, i));
    }
    if (nGame == 0)
        return 1;

    sep = cueSep(devPrefix);
    n = snprintf(path, sizeof(path), "%s%s%c%s%c%s%c%s", devPrefix, cueEmberFolder(devPrefix), sep,
                 EMBER_GAMES_FOLDER, sep, name, sep, EMBER_SETTINGS_NAME);
    if (n <= 0 || n >= (int)sizeof(path)) {
        LOG("[CUE] Ember game settings path is too long -- per-game settings left untouched\n");
        return 0;
    }
    return cueRewriteSettingsFile(path, game, nGame);
}

void cueApplySettings(const char *devPrefix, const char *name, config_set_t *configSet)
{
    cue_setting_t global[EMBER_SETTING_COUNT + 3];
    int nGlobal = 0;
    int i, n;
    char path[768];

    if (devPrefix == NULL)
        return;

    for (i = 0; i < EMBER_SETTING_COUNT; i++)
        cueWantSetting(global, &nGlobal, i, gEmberSettings[i]);
    if (gEmberExitPathSet) {
        // Ember takes the last of three spellings, so the other two go with it.
        static const char *const exitKeys[] = {"exit_path", "exitpath", "exit path"};
        for (i = 0; i < 3; i++) {
            global[nGlobal].key = exitKeys[i];
            global[nGlobal++].value = (i == 2 && gEmberExitPath[0] != '\0') ? gEmberExitPath : NULL;
        }
    }

    if (nGlobal > 0) {
        n = snprintf(path, sizeof(path), "%s%s%c%s", devPrefix, cueEmberFolder(devPrefix), cueSep(devPrefix), EMBER_SETTINGS_NAME);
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
    char gamesDir[288], gameDir[320];
    if (out == NULL || outSize <= 0)
        return 0;
    out[0] = '\0';
    if (devPrefix == NULL || name == NULL || name[0] == '\0')
        return 0;
    cueBuildGamesDir(devPrefix, gamesDir, sizeof(gamesDir));
    if (gamesDir[0] == '\0' ||
        snprintf(gameDir, sizeof(gameDir), "%s%c%s", gamesDir, cueSep(devPrefix), name) >= (int)sizeof(gameDir))
        return 0;
    return cueScanImageDirectory(gameDir, cueSep(devPrefix), out, outSize, 0);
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
    int count, resolved, scanned = 0;
    if (out == NULL || outSize <= 0)
        return 0;
    out[0] = '\0';

    // A multi-disc folder is identified by disc 1 -- the first discs.txt entry -- whichever disc
    // starts, matching the RetroGEM convention instead of whichever CUE readdir lists first.
    count = cueReadDiscListWithImage(devPrefix, name, &list, out, outSize, &scanned);
    if (count > 0)
        resolved = cueBuildDiscPath(devPrefix, name, list->names[0], out, outSize);
    else
        resolved = count == 0 && (scanned ? out[0] != '\0' : cueResolveGameImage(devPrefix, name, out, outSize) == 1);
    free(list);
    return resolved;
}

void cueSendGameID(const char *devPrefix, const char *name)
{
    char imagePath[640];
    char gameID[RETROGEM_GAMEID_MAX];
    const bool toCards = gEmberMmceGameID && gMMCEEnableGameID;

    if ((!gPopstarterRetroGemGameID && !toCards) || devPrefix == NULL || name == NULL || name[0] == '\0')
        return;

    // Best-effort launch metadata, never a gate. The art/CFG memo resolves the same image.
    if (!cueResolveFirstDiscImage(devPrefix, name, imagePath, sizeof(imagePath)) ||
        !retrogemGetPs1ImageGameID(imagePath, gameID, sizeof(gameID)) || gameID[0] == '\0')
        return;
    if (gPopstarterRetroGemGameID)
        displayRetroGemGameID(gameID, 2);
    if (toCards)
        mmceSendGameID(gameID, NULL, 0);
}

int cueGameHasImage(const char *devPrefix, const char *name)
{
    return gCueSupport.gameHasImage(devPrefix, name);
}

// Info-screen #Size of an Ember row: the sum of the .bin tracks at the top of the game folder (a
// multi-track .cue names several, so the .cue alone says nothing). Top level only, as Ember reads.
unsigned int cueGameSizeMB(const char *devPrefix, const char *name, u8 &image, bool &measured)
{
    char gamesDir[288], gameDir[320], filePath[640];
    struct dirent *de;
    struct stat st;
    u64 total = 0;
    int best = CUE_IMAGE_PENDING, uncertain = CUE_IMAGE_PENDING;
    bool complete = true;
    measured = false;

    if (devPrefix == NULL || name == NULL || name[0] == '\0')
        return 0;
    cueBuildGamesDir(devPrefix, gamesDir, sizeof(gamesDir));
    if (gamesDir[0] == '\0' || snprintf(gameDir, sizeof(gameDir), "%s%c%s", gamesDir, cueSep(devPrefix), name) >= (int)sizeof(gameDir))
        return 0;
    // UDPFS and BDM DREAD already return file mode and the complete 64-bit size. Do not issue
    // a GETSTAT RPC for every track. Keep a separate raw directory handle (never mix
    // it with a POSIX DIR), and reject a failed listing rather than caching a partial size.
    if (!strncmp(devPrefix, "udpfs:", 6) || !strncmp(devPrefix, "mass", 4)) {
        int fd = fileXioDopen(gameDir);
        if (fd < 0)
            return 0;
        iox_dirent_t entry;
        int result;
        while ((result = fileXioDread(fd, &entry)) > 0) {
            entry.name[sizeof(entry.name) - 1] = '\0';
            const int kind = cueNameIsDiscImage(entry.name, (int)strlen(entry.name));
            const unsigned int mode = entry.stat.mode & 0xf000;
            if (!kind || mode == FIO_S_IFDIR || (kind != CUE_IMAGE_BIN && kind >= best))
                continue;
            if (mode == FIO_S_IFREG) {
                if (kind == CUE_IMAGE_BIN)
                    total += ((u64)entry.stat.hisize << 32) | (u32)entry.stat.size;
            } else {
                if (snprintf(filePath, sizeof(filePath), "%s%c%s", gameDir, cueSep(devPrefix), entry.name) >= (int)sizeof(filePath) ||
                    stat(filePath, &st) != 0) {
                    if (kind == CUE_IMAGE_BIN)
                        complete = false;
                    if (kind < uncertain)
                        uncertain = kind;
                    continue;
                }
                if (!S_ISREG(st.st_mode))
                    continue;
                if (kind == CUE_IMAGE_BIN)
                    total += (u64)st.st_size;
            }
            if (kind < best)
                best = kind;
        }
        fileXioDclose(fd);
        measured = result == 0 && complete;
        if (result == 0 && best != CUE_IMAGE_PENDING && best <= uncertain)
            image = (u8)best;
        return measured ? (unsigned int)(total >> 20) : 0;
    }

    DIR *dir = opendir(gameDir);
    if (dir == NULL)
        return 0;
    int readError;
    for (;;) {
        errno = 0;
        de = readdir(dir);
        readError = errno;
        if (de == NULL)
            break;
        const int kind = cueNameIsDiscImage(de->d_name, (int)strlen(de->d_name));
        if (!kind || (kind != CUE_IMAGE_BIN && kind >= best))
            continue;
        if (snprintf(filePath, sizeof(filePath), "%s%c%s", gameDir, cueSep(devPrefix), de->d_name) >= (int)sizeof(filePath) ||
            stat(filePath, &st) != 0) {
            if (kind == CUE_IMAGE_BIN)
                complete = false;
            if (kind < uncertain)
                uncertain = kind;
            continue;
        }
        if (!S_ISREG(st.st_mode))
            continue;
        if (kind < best)
            best = kind;
        if (kind == CUE_IMAGE_BIN)
            total += (u64)st.st_size;
    }
    closedir(dir);
    measured = readError == 0 && complete;
    if (readError == 0 && best != CUE_IMAGE_PENDING && best <= uncertain)
        image = (u8)best;
    return measured ? (unsigned int)(total >> 20) : 0;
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

const char *cueImageFormat(u8 image)
{
    static const char *const formats[] = {"CUE", "EXE", "BIN"};

    if (image < CUE_IMAGE_CUE || image > CUE_IMAGE_BIN)
        return NULL;
    return formats[image - CUE_IMAGE_CUE];
}

const char *cueImageFormat(const base_game_info_t *game)
{
    return cueIsCueEntry(game) ? cueImageFormat(game->media) : NULL;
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

    n = cueScanDir(devPrefix, &entries);
    if (n < 0)
        return -1; // could not read the device -> caller preserves its list
    if (n == 0) {
        free(entries);
        free(*outGames);
        *outGames = NULL;
        return 0;
    }

    games = (base_game_info_t *)memalign(64, n * sizeof(base_game_info_t));
    if (games == NULL) {
        free(entries);
        return -1;
    }
    memset(games, 0, n * sizeof(base_game_info_t));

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
    }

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
// On allocation failure leave the arrays untouched and signal an incomplete scan.
int ps1DropTwins(base_game_info_t *rows, void *parallel, size_t stride, int vcdCount, int cueCount, int prefer)
{
    int out = 0, total = vcdCount + cueCount;

    if (prefer == PS1_DUP_BOTH || vcdCount <= 0 || cueCount <= 0)
        return total;

    // Index only the preferred core's keys. Keep the row order and partition
    // metadata untouched until every lookup is complete; keys point into rows.
    const int preferredStart = prefer == PS1_DUP_EMBER ? vcdCount : 0;
    const int preferredCount = prefer == PS1_DUP_EMBER ? cueCount : vcdCount;
    const char **keys = (const char **)calloc((size_t)preferredCount, sizeof(*keys));
    unsigned char *drop = (unsigned char *)calloc(total, 1);
    if (keys == NULL || drop == NULL) {
        free(keys);
        free(drop);
        return -1;
    }
    for (int i = 0; i < preferredCount; i++)
        keys[i] = ps1TwinKey(rows[preferredStart + i].name);
    auto compare = [](const void *a, const void *b) -> int {
        return strcasecmp(*(const char *const *)a, *(const char *const *)b);
    };
    qsort(keys, preferredCount, sizeof(*keys), compare);
    const int first = prefer == PS1_DUP_EMBER ? 0 : vcdCount;
    const int end = prefer == PS1_DUP_EMBER ? vcdCount : total;
    for (int i = first; i < end; i++) {
        const char *key = ps1TwinKey(rows[i].name);
        drop[i] = bsearch(&key, keys, preferredCount, sizeof(*keys), compare) != NULL;
    }
    free(keys);
    for (int i = 0; i < total; i++) {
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

int ps1FillGameList(const char *devPrefix, base_game_info_t **outGames, int previousCount, const char *cuePrefix, int knownPops)
{
    base_game_info_t *vcdGames = NULL, *cueGames = NULL, *merged = NULL;
    int vcdCount, cueCount, retainedVcd = 0, retainedCue = 0, total, i;

    ps1ScanIncomplete = 0;
    if (outGames == NULL)
        return 0;

    vcdCount = vcdFillGameList(devPrefix, &vcdGames, knownPops);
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

    // Each half already owns a suitably aligned row array. With a single contributing
    // core and no retained rows there are no cross-core duplicates or copies to make.
    if (!retainedVcd && !retainedCue && (!vcdCount || !cueCount)) {
        merged = vcdCount ? vcdGames : cueGames;
        free(vcdCount ? cueGames : vcdGames);
        if (gAutosort && total > 1)
            qsort(merged, total, sizeof(base_game_info_t), &ps1RowCmp);
        free(*outGames);
        *outGames = merged;
        return total;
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

    const int filtered = ps1DropTwins(merged, NULL, 0, vcdTotal, cueTotal, gPs1Duplicates);
    if (filtered < 0)
        ps1ScanIncomplete = 1;
    else
        total = filtered;

    // As before, keep the two cores' scan order when sorting is disabled.
    if (gAutosort && total > 1)
        qsort(merged, total, sizeof(base_game_info_t), &ps1RowCmp);

    *outGames = merged;
    return total;
}

// Filesystem counterpart to the APA vcdgames.bin cache. This is opt-in via
// the existing Remember Game List bit, and trusted only on a page's first
// PS1 read of the session. The file lives on the actual game source.
struct Ps1CacheHeader {
    u32 magic, recordSize, count, filters, checksum;
};

// Version 2 rejects old snapshots and detects damaged records. Rows are zero-initialized
// by the live scanners; the checksum includes every serialized byte and the filter signature.
static constexpr u32 PS1_CACHE_MAGIC = 0x32535052u;

static u32 ps1CacheChecksum(const base_game_info_t *rows, u32 count, u32 filters)
{
    u32 hash = 2166136261u ^ filters;
    const unsigned char *bytes = (const unsigned char *)rows;
    for (size_t i = 0; i < (size_t)count * sizeof(*rows); i++) {
        hash ^= bytes[i];
        hash *= 16777619u;
    }
    return hash;
}

// UI requests are sticky for the session: an explicit refresh must never be
// satisfied from the first-read snapshot, even if the device is still offline.
// Separate per-mode bytes avoid a shared read/modify/write with the IO worker.
static volatile unsigned char ps1CacheRefreshRequested[32];
static volatile u32 ps1CacheFilterGeneration;

void ps1CacheForceRefresh(int mode)
{
    if (mode >= 0 && mode < 32)
        ps1CacheRefreshRequested[mode] = 1;
}

void ps1CacheFiltersChanged(void)
{
    ps1CacheFilterGeneration = ps1CacheFilterGeneration + 1;
}

static u32 ps1CacheFilters(int emberOnly)
{
    return (gVcdFirstDiscOnly ? 1u : 0u) | (gAutosort ? 2u : 0u) |
           (gVcdHideGameId ? 4u : 0u) | (emberOnly ? 8u : 0u) |
           ((u32)gPs1Duplicates << 4);
}

static int ps1LoadCache(const char *path, const char *root, base_game_info_t **outGames, u32 filters)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL)
        return -1;
    Ps1CacheHeader h;
    const u32 maxCount = (0x7fffffffu - sizeof(h)) / sizeof(base_game_info_t);
    if (fread(&h, sizeof(h), 1, file) != 1 || h.magic != PS1_CACHE_MAGIC ||
        h.recordSize != sizeof(base_game_info_t) || h.filters != filters ||
        h.count == 0 || h.count > maxCount ||
        fseek(file, 0, SEEK_END) != 0 ||
        ftell(file) != (long)(sizeof(h) + h.count * sizeof(base_game_info_t)) ||
        fseek(file, sizeof(h), SEEK_SET) != 0) {
        fclose(file);
        return -1;
    }
    base_game_info_t *rows = (base_game_info_t *)memalign(64, h.count * sizeof(*rows));
    int ok = rows != NULL && fread(rows, sizeof(*rows), h.count, file) == h.count &&
             ps1CacheChecksum(rows, h.count, h.filters) == h.checksum;
    fclose(file);
    for (u32 i = 0; ok && i < h.count; i++) {
        const base_game_info_t &row = rows[i];
        ok = memchr(row.name, 0, sizeof(row.name)) != NULL &&
             memchr(row.startup, 0, sizeof(row.startup)) != NULL &&
             memchr(row.extension, 0, sizeof(row.extension)) != NULL &&
             row.name[0] && row.format == GAME_FORMAT_ISO && row.parts == 1;
        if (!ok)
            break;
        if (cueIsCueEntry(&row))
            ok = cueNameLaunchable(row.name) && row.media >= CUE_IMAGE_CUE && row.media <= CUE_IMAGE_PENDING;
        else
            ok = !(filters & 8u) && !strcmp(row.extension, ".VCD") &&
                 row.vcdFolder <= 10 && !strpbrk(row.name, ":/\\") &&
                 strcasecmp(row.name, "POPSTARTER") != 0;
    }
    if (!ok) {
        free(rows);
        return -1;
    }
    // Restore the string-only side effect of the live enumeration for lazy ID resolution.
    for (u32 i = 0; i < h.count; i++) {
        if (cueIsCueEntry(&rows[i]))
            gVcdSupport.noteScanDir(rows[i].name, root, PS1_ROW_CUE);
        else {
            char dir[256];
            if (rows[i].vcdFolder == 0)
                snprintf(dir, sizeof(dir), "%s%s", root, POPS_FOLDER);
            else
                snprintf(dir, sizeof(dir), "%s%s%d", root, POPS_FOLDER, rows[i].vcdFolder - 1);
            gVcdSupport.noteScanDir(rows[i].name, dir);
        }
    }
    free(*outGames);
    *outGames = rows;
    return (int)h.count;
}

// SELECT bypasses the cache loader. Verify the body too before skipping a write.
static int ps1CacheUnchanged(const char *path, const Ps1CacheHeader &expected, const base_game_info_t *rows)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL)
        return 0;
    Ps1CacheHeader h;
    int same = fread(&h, sizeof(h), 1, file) == 1 &&
               h.magic == expected.magic && h.recordSize == expected.recordSize &&
               h.count == expected.count && h.filters == expected.filters &&
               h.checksum == expected.checksum;
    const unsigned char *data = reinterpret_cast<const unsigned char *>(rows);
    size_t remaining = (size_t)expected.count * sizeof(*rows);
    unsigned char buffer[512];
    while (same && remaining > 0) {
        const size_t bytes = remaining < sizeof(buffer) ? remaining : sizeof(buffer);
        same = fread(buffer, 1, bytes, file) == bytes && !memcmp(buffer, data, bytes);
        data += bytes;
        remaining -= bytes;
    }
    same = same && fgetc(file) == EOF && !ferror(file);
    fclose(file);
    return same;
}

static void ps1SaveCache(const char *path, const base_game_info_t *rows, int count, u32 filters, int repair)
{
    if (count <= 0) {
        remove(path);
        return;
    }
    if (rows == NULL || (u32)count > (0x7fffffffu - sizeof(Ps1CacheHeader)) / sizeof(*rows))
        return;
    Ps1CacheHeader h = {PS1_CACHE_MAGIC, sizeof(base_game_info_t), (u32)count, filters,
                        ps1CacheChecksum(rows, (u32)count, filters)};
    if (!repair && ps1CacheUnchanged(path, h, rows))
        return;

    // One aligned write from offset zero, rather than separate header/row writes.
    // The optional cache must never make listing fail under memory pressure.
    size_t bytes = sizeof(h) + (size_t)count * sizeof(*rows);
    unsigned char *buffer = (unsigned char *)memalign(64, bytes);
    if (buffer == NULL)
        return;
    memcpy(buffer, &h, sizeof(h));
    memcpy(buffer + sizeof(h), rows, bytes - sizeof(h));
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd >= 0) {
        int ok = write(fd, buffer, bytes) == (ssize_t)bytes;
        if (close(fd) < 0) // success is the IOP's descriptor, not 0
            ok = 0;
        if (!ok)
            remove(path); // a short write never leaves a trusted snapshot
    }
    free(buffer);
}

int ps1ReadCachedList(const char *root, base_game_info_t **outGames, int previousCount,
                      int mode, int bit, int readOnly, int emberOnly, const char *cuePrefix, int knownPops)
{
    // Separate from the PS2 first-read latch: either view may be opened first.
    static u32 usedModes;
    const u32 mask = mode >= 0 && mode < 32 ? 1u << mode : 0;
    const int first = mask && !(usedModes & mask) && !ps1CacheRefreshRequested[mode];
    // An unavailable source has not had its first usable read yet.
    if (bit >= 0 && bit < 32)
        usedModes |= mask;
    ps1ScanIncomplete = 0;
    // A split SMB Ember share cannot be identified by its mount alias alone.
    if (outGames == NULL || bit < 0 || bit >= 32 || !(gGameListCache & (1u << bit)) ||
        root == NULL || root[0] == '\0' || (cuePrefix != NULL && strcmp(root, cuePrefix) != 0))
        return emberOnly ? cueFillGameList(root, outGames) : ps1FillGameList(root, outGames, previousCount, cuePrefix, knownPops);

    char path[256];
    const int n = snprintf(path, sizeof(path), "%sps1games.bin", root);
    if (n < 0 || n >= (int)sizeof(path))
        return emberOnly ? cueFillGameList(root, outGames) : ps1FillGameList(root, outGames, previousCount, cuePrefix, knownPops);
    const u32 filterGeneration = ps1CacheFilterGeneration;
    const u32 filters = ps1CacheFilters(emberOnly);
    int repair = 0;
    if (first && previousCount == 0) {
        int count = ps1LoadCache(path, root, outGames, filters);
        if (count >= 0) {
            ps1ScanIncomplete = 0;
            return count;
        }
        repair = 1; // even a same-length corrupt file must be replaced after a successful scan
    }
    int count = emberOnly ? cueFillGameList(root, outGames) :
                            ps1FillGameList(root, outGames, previousCount, cuePrefix, knownPops);
    if (!readOnly && count >= 0 && !ps1ScanIncomplete &&
        filters == ps1CacheFilters(emberOnly) && filterGeneration == ps1CacheFilterGeneration)
        ps1SaveCache(path, *outGames, count, filters, repair);
    return count;
}
