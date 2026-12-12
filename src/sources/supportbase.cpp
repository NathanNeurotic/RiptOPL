#include "include/ilinkid.h"
#include "include/diaglog.h"
#include "include/host.h"
#include <limits.h>
#include "include/opl.h"
#include "include/riptlite.h"
#include "include/lang.h"
#include "include/util.h"
#include "include/iosupport.h"
#include "include/system.h"
#include "include/supportbase.h"
#include "include/supportbaseint.h" // SupportBase gSupportBase
#include "include/folderbrowse.h"   // FOLDER_SUB_MAX + folder-browse subpath state
#include "include/vcdsupport.h"     // vcdExtractGameId + VCD_ID_MAX -- VCD per-game CFG keying
#include "include/cuesupport.h"     // cueIsCueEntry -- Ember rows key their CFG by folder name too
#include "include/gui.h"            // guiMsgBox (sbCheatsMissingContinue confirm)
#include "include/ioman.h"
#include "include/extern_irx.h" // usbd_irx + usbhdfsd_irx, written to SYS-CONF for a USB IGR Path
#include "modules/iopcore/common/cdvd_config.h"
#include "include/cheatman.h"
#include "include/cheatconfig.h"
#include "include/tar.h" // CHT/cht.tar cheat archives (#154)
#ifdef RETROACHIEVEMENTS
#include "include/rawatch.h" // RA watch lists, loaded next to the cheats
#include "include/ranet.h"   // raAskPC/raNetTestLink -- the menu-side PC client exchange
#include "include/rahash.h"  // raHashIsoDirect -- the image hash, no mounting
#include "include/rahunt.h"  // RA/<startup>.ach, what is left to hunt, for the in-game menu
#endif
#include "include/pggsm.h"
#include "include/cheatman.h"
#include "include/ps2cnf.h"
#include "include/gui.h"
#include "include/bdmsupport.h"
#include "include/ethsupport.h"
#include "include/udpfssupport.h"
#include "include/hddsupport.h"
#include "include/mmcesupport.h"

#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>              // fileXioMount("iso:", ***), fileXioUmount("iso:")
#include <io_common.h>                // FIO_MT_RDONLY
#include "include/ps2sdkapi_compat.h" // lseek64

#include "../modules/isofs/zso.h"

// forward declaration (was declared in the header before it became file-local)
static int sbFileExists(const char *path);

/// internal linked list used to populate the list from directory listing
struct game_list_t
{
    base_game_info_t gameinfo;
    struct game_list_t *next;
};

struct game_cache_list
{
    unsigned int count;
    base_game_info_t *games;
};

// The module-state instance. Its state is only what the host-test extraction spans do not pin into
// supportbase.cpp as file-scope statics (see supportbaseint.h); everything else stays free.
SupportBase gSupportBase;

int sbIsSameSize(const char *prefix, int prevSize)
{
    int size = -1;
    char path[256];
    snprintf(path, sizeof(path), "%sul.cfg", prefix);

    int fd = openFile(path, O_RDONLY);
    if (fd >= 0) {
        size = getFileSize(fd);
        close(fd);
    }

    return size == prevSize;
}

int sbCreateSemaphore(void)
{
    ee_sema_t sema;

    sema.option = sema.attr = 0;
    sema.init_count = 1;
    sema.max_count = 1;
    return CreateSema(&sema);
}

// 0 = Not ISO disc image, GAME_FORMAT_OLD_ISO = legacy ISO disc image (filename follows old naming requirement), GAME_FORMAT_ISO = plain ISO image.
int isValidIsoName(char *name, int *pNameLen)
{
    // Old ISO image naming format: SCUS_XXX.XX.ABCDEFGHIJKLMNOP.iso

    // Minimum is 17 char, GameID (11) + "." (1) + filename (1 min.) + ".iso" (4)
    int size = strlen(name);
    // Guard against short directory entries (e.g. "." / "..") before indexing
    // name[size - 4], which would otherwise underflow the buffer.
    if (size < 5)
        return 0;
    if (strcasecmp(&name[size - 4], ".iso") == 0 || strcasecmp(&name[size - 4], ".zso") == 0) {
        if ((size >= 17) && (name[4] == '_') && (name[8] == '.') && (name[11] == '.')) {
            *pNameLen = size - 16;
            return GAME_FORMAT_OLD_ISO;
        } else if (size >= 5) {
            *pNameLen = size - 4;
            return GAME_FORMAT_ISO;
        }
    }

    return 0;
}

static int GetStartupExecName(const char *path, char *filename, int maxlength)
{
    char ps2disc_boot[CNF_PATH_LEN_MAX] = "";
    const char *key;
    int ret;

    if ((ret = ps2cnfGetBootFile(path, ps2disc_boot)) == 0) {
        int length = 0;
        const char *start;

        /* Skip the device name part of the path ("cdrom0:\"). */
        key = ps2disc_boot;

        for (; *key != ':'; key++) {
            if (*key == '\0') {
                LOG("GetStartupExecName: missing ':' (%s).\n", ps2disc_boot);
                return -1;
            }
        }

        ++key;
        while (*key == '\\') {
            key++;
        }

        start = key;

        while ((*key != ';') && (*key != '\0')) {
            length++;
            key++;
        }

        if (length > maxlength) {
            length = maxlength;
        }

        if (length == 0) {
            LOG("GetStartupExecName: serial len 0 ':' (%s).\n", ps2disc_boot);
            return -1;
        }

        strncpy(filename, start, length);
        filename[length] = '\0';
        LOG("GetStartupExecName: serial len %d %s \n", length, filename);

        return 0;
    } else {
        LOG("GetStartupExecName: Could not get BOOT2 parameter.\n");
        return ret;
    }
}

static void freeISOGameListCache(struct game_cache_list *cache);

static int loadISOGameListCache(const char *path, struct game_cache_list *cache, bool progress)
{
    char filename[272];
    freeISOGameListCache(cache);
    snprintf(filename, sizeof(filename), "%s/%s", path, progress ? "games.part" : "games.bin");
    errno = 0;
    FILE *file = fopen(filename, "rb");
    if (file == NULL)
        return errno == ENOENT ? ENOENT : EIO;

    long size = fseek(file, 0, SEEK_END) == 0 ? ftell(file) : -1;
    if (size <= 0 || size % sizeof(base_game_info_t) != 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return EIO;
    }
    const size_t count = size / sizeof(base_game_info_t);
    base_game_info_t *games = static_cast<base_game_info_t *>(memalign(64, size));
    if (games == NULL) {
        fclose(file);
        return ENOMEM;
    }
    const size_t got = fread(games, sizeof(base_game_info_t), count, file);
    if (fclose(file) != 0 || got != count) {
        free(games);
        return EIO;
    }
    cache->count = count;
    cache->games = games;
    return 0;
}

static void freeISOGameListCache(struct game_cache_list *cache)
{
    if (cache->games != NULL) {
        free(cache->games);
        cache->games = NULL;
        cache->count = 0;
    }
}

// Set while the list of a read-only device is read: its games.bin cache is not written, as the server would
// drop it and every refresh would write it again (belomaxorka / YAOPL afe59be2).
int sbListCacheReadOnly;

// Cache Game List: set by sbListCacheFirstRead for the next sbReadList only. glcUsedModes holds the
// pages that have had their one saved list this session, so Refresh, a replug or a delete reads the folders.
static int sbListCacheTrust;
static unsigned int glcUsedModes;

void sbListCacheFirstRead(int mode, int bit)
{
    unsigned int m = 1u << mode;
    // A BDM device whose driver is not classified (BDM_TYPE_UNKNOWN, -1) has no row: it reads its folders.
    sbListCacheTrust = bit >= 0 && bit < 32 && ((gGameListCache >> bit) & 1) && !(glcUsedModes & m);
    glcUsedModes |= m;
}

// Only finished scans write games.bin. A failed flush invalidates the file just like a short write.
static int writeISOGameListCache(const char *path, const base_game_info_t *list, int count, bool progress = false)
{
    char filename[272];
    snprintf(filename, sizeof(filename), "%s/%s", path, progress ? "games.part" : "games.bin");
    FILE *file = fopen(filename, "wb");
    if (file == NULL)
        return EIO;
    int result = fwrite(list, sizeof(base_game_info_t), count, file) == (size_t)count ? 0 : EIO;
    if (fclose(file) != 0)
        result = EIO;
    if (result != 0)
        remove(filename);
    return result;
}

// A checkpoint is a source of disc metadata only. It can contain missing or stale rows,
// so never let it replace games.bin or satisfy Remember Game List without a directory scan.
static int saveISOScanProgress(const char *path, const struct game_cache_list *cache, const struct game_list_t *head, int count)
{
    if (sbListCacheReadOnly || count <= 0)
        return 0;
    const int saved = cache != NULL ? (int)cache->count : 0;
    base_game_info_t *list = static_cast<base_game_info_t *>(memalign(64, sizeof(base_game_info_t) * (count + saved)));
    if (list == NULL)
        return ENOMEM;
    int n = 0;
    for (const struct game_list_t *game = head; n < count && game != NULL; game = game->next)
        memcpy(&list[n++], &game->gameinfo, sizeof(base_game_info_t));
    const int read = n;
    for (int i = 0; i < saved; i++) {
        int reached = 0;
        for (int j = 0; j < read && !reached; j++)
            reached = strncmp(list[j].name, cache->games[i].name, ISO_GAME_NAME_MAX + 1) == 0 &&
                      strncmp(list[j].extension, cache->games[i].extension, ISO_GAME_EXTENSION_MAX + 1) == 0;
        if (!reached)
            memcpy(&list[n++], &cache->games[i], sizeof(base_game_info_t));
    }
    const int result = writeISOGameListCache(path, list, n, true);
    free(list);
    return result;
}

static int updateISOGameList(const char *path, const struct game_cache_list *cache, const struct game_list_t *head, int count)
{
    const struct game_list_t *game;
    int result, i, modified;
    base_game_info_t *list;

    if (sbListCacheReadOnly)
        return 0;

    modified = 0;
    if (cache != NULL) {
        if ((head != NULL) && (count > 0)) {
            // The cache is written in list order, so an unchanged directory reproduces it position
            // for position. Any difference in count, or at any position, means rewrite it. (This
            // is what the old nested loop computed: its inner loop compared the same pair,
            // cache->games[i], cache->count times, and read past the cache when games were added.)
            if (count != cache->count) {
                LOG("updateISOGameList: game count changed.\n");
                modified = 1;
            } else {
                for (i = 0, game = head; i < count && game != NULL; i++, game = game->next) {
                    if (strncmp(cache->games[i].name, game->gameinfo.name, ISO_GAME_NAME_MAX + 1) != 0 || strncmp(cache->games[i].extension, game->gameinfo.extension, ISO_GAME_EXTENSION_MAX + 1) != 0) {
                        LOG("updateISOGameList: game added or reordered.\n");
                        modified = 1;
                        break;
                    }
                }
            }
        } else {
            modified = 1; // the folder was read and is empty now: drop the saved list below
        }
    } else {
        modified = ((head != NULL) && (count > 0)) ? 1 : 0;
    }

    if (!modified)
        return 0;
    LOG("updateISOGameList: caching new game list.\n");

    result = 0;
    if ((head != NULL) && (count > 0)) {
        list = (base_game_info_t *)memalign(64, sizeof(base_game_info_t) * count);

        if (list != NULL) {
            // Convert the linked list into a flat array, for writing performance.
            game = head;
            for (i = 0; (i < count) && (game != NULL); i++, game = game->next) {
                // copy one game, advance
                memcpy(&list[i], &game->gameinfo, sizeof(base_game_info_t));
            }
            result = writeISOGameListCache(path, list, i);
            free(list);
        } else
            result = ENOMEM;
    } else {
        // Last game deleted.
        char filename[272];
        snprintf(filename, sizeof(filename), "%s/games.bin", path);
        if (remove(filename) != 0 && errno != ENOENT)
            result = EIO;
    }

    return result;
}

// Is filename exactly this entry's name followed by its extension? The bounded reads also keep a
// damaged games.bin entry (no terminator) from reading past its own fields.
static int isoCacheEntryMatches(const base_game_info_t *game, const char *filename)
{
    const char *nameEnd = static_cast<const char *>(memchr(game->name, '\0', sizeof(game->name)));
    size_t nameLen;

    if (nameEnd == NULL || memchr(game->extension, '\0', sizeof(game->extension)) == NULL)
        return 0;
    nameLen = (size_t)(nameEnd - game->name);
    return strncmp(filename, game->name, nameLen) == 0 && strcmp(filename + nameLen, game->extension) == 0;
}

/* Queries for the game entry, based on filename. Only the new filename format is supported
   (filename.ext).

   *hint is the index of the previous match (start it at -1). updateISOGameList writes the cache in
   list order, which is the REVERSE of the order the next scan reads the directory (scanForISO
   prepends), so the next file is normally the entry just before the last one found -- or just
   after it, if the order ever runs the other way. Those two are tried first; anything else falls
   back to the full search. This used to be a full search with an snprintf per entry for EVERY
   file, i.e. O(n^2) formatting work on the IO worker on every PS2 list scan. */
static int queryISOGameListCache(const struct game_cache_list *cache, base_game_info_t *ginfo, const char *filename, int *hint)
{
    int i, found = -1;
    int count = (int)cache->count;

    if (*hint - 1 >= 0 && *hint - 1 < count && isoCacheEntryMatches(&cache->games[*hint - 1], filename))
        found = *hint - 1;
    else if (*hint + 1 >= 0 && *hint + 1 < count && isoCacheEntryMatches(&cache->games[*hint + 1], filename))
        found = *hint + 1;
    else {
        for (i = 0; i < count; i++) {
            if (isoCacheEntryMatches(&cache->games[i], filename)) {
                found = i;
                break;
            }
        }
    }

    if (found < 0)
        return ENOENT;

    memcpy(ginfo, &cache->games[found], sizeof(base_game_info_t));
    *hint = found;
    return 0;
}

static int sbReadListErrno; // see sbGetReadListError

int sbGetReadListError(void)
{
    return sbReadListErrno;
}

// How often a scan that keeps reading new discs saves what it has read (saveISOScanProgress).
#define ISO_SCAN_SAVE_INTERVAL (5 * CLOCKS_PER_SEC)

// folderlist (folder-browse only, else NULL) collects subdirectory rows in a list SEPARATE from
// glist so they never reach the games.bin cache (updateISOGameList would otherwise cache them as
// phantom entries and poison its change-detection). Folder rows are not counted in the return value.
static int scanForISO(char *path, char type, struct game_list_t **glist, struct game_list_t **folderlist)
{
    int count = 0;
    struct game_cache_list cache = {0, NULL};
    base_game_info_t cachedGInfo;
    char fullpath[256];
    struct dirent *dirent;
    DIR *dir;

    // A previous launch may have interrupted a refresh of an older complete list.
    // Prefer its checkpoint for lookups, but always enumerate before trusting any rows.
    const int progress = loadISOGameListCache(path, &cache, true);
    const int loaded = progress == 0 ? 0 : loadISOGameListCache(path, &cache, false);
    const bool cacheLoaded = loaded == 0;
    bool checkpoint = progress != ENOENT;
    const bool canSave = !sbListCacheReadOnly && (cacheLoaded || loaded == ENOENT);
    int cacheHint = -1; // index of the last cache hit (queryISOGameListCache)

    // Cache Game List: the saved rows, in the order a scan of the unchanged folder gives, without
    // reading the folder. games.bin never holds folder rows, so folder browsing always reads it.
    if (cacheLoaded && !checkpoint && sbListCacheTrust && folderlist == NULL) {
        for (int i = (int)cache.count - 1; i >= 0; i--) {
            struct game_list_t *next = static_cast<game_list_t *>(malloc(sizeof(struct game_list_t)));
            if (!next)
                break; // Out of memory
            memcpy(&next->gameinfo, &cache.games[i], sizeof(base_game_info_t));
            next->gameinfo.name[ISO_GAME_NAME_MAX] = '\0';
            next->gameinfo.startup[GAME_STARTUP_MAX] = '\0';
            next->gameinfo.extension[ISO_GAME_EXTENSION_MAX] = '\0';
            next->next = *glist;
            *glist = next;
            count++;
        }
        freeISOGameListCache(&cache);
        return count;
    }

    // The rows this call adds go on the front of *glist: a scan stopped part way takes back exactly those.
    struct game_list_t *const entryHead = *glist;
    int stopped = 0;
    // Dirty disc metadata survives a failed periodic save. Limit retries on a slow device.
    int unsaved = 0;
    clock_t lastSaveAttempt = clock();
    int listFailed = 0; // the listing ended on a read error, not at the folder's end

    errno = 0; // so the failure branch reads THIS opendir's errno
    if ((dir = opendir(path)) != NULL) {
        int pathLen = snprintf(fullpath, sizeof(fullpath), "%s", path);
        if (pathLen < 0 || pathLen >= (int)sizeof(fullpath) - 1) {
            closedir(dir);
            freeISOGameListCache(&cache);
            return 0;
        }
        size_t base_path_len = (size_t)pathLen;
        fullpath[base_path_len] = '/';

        for (;;) {
            errno = 0;
            if ((dirent = readdir(dir)) == NULL) {
                listFailed = errno != 0;
                break;
            }
            // A launch or exit is stopping the worker: no more disc probes for a menu about to go.
            if (ioAbortRequested()) {
                stopped = 1;
                break;
            }
            int NameLen;
            int format = isValidIsoName(dirent->d_name, &NameLen);

            if (format <= 0 || NameLen > ISO_GAME_NAME_MAX) {
                // Not a launchable ISO. With folder browsing on, a subdirectory here becomes a
                // GAME_FORMAT_FOLDER row. d_type is untrustworthy on MMCE clone firmware (mmceman
                // passes card-mode bits verbatim), so confirm it is a directory with an opendir probe
                // rather than trusting the dirent flag. Leading-dot entries ("."/".."/hidden) are
                // skipped. Folders go on the separate folderlist so the cache never sees them.
                if (folderlist != NULL && dirent->d_name[0] != '.') {
                    size_t dnlen = strlen(dirent->d_name);
                    if (dnlen <= ISO_GAME_NAME_MAX && base_path_len + 1 + dnlen < sizeof(fullpath)) {
                        strcpy(fullpath + base_path_len + 1, dirent->d_name);
                        DIR *probe = opendir(fullpath);
                        if (probe != NULL) {
                            closedir(probe);
                            struct game_list_t *fnode = static_cast<game_list_t *>(malloc(sizeof(struct game_list_t)));
                            if (fnode != NULL) {
                                base_game_info_t *fg = &fnode->gameinfo;
                                memset(fg, 0, sizeof(base_game_info_t));
                                fg->format = GAME_FORMAT_FOLDER;
                                fg->media = type;
                                strncpy(fg->name, dirent->d_name, sizeof(fg->name) - 1);
                                fg->name[sizeof(fg->name) - 1] = '\0';
                                fnode->next = *folderlist;
                                *folderlist = fnode;
                            }
                        }
                    }
                }
                continue; // Skip files that cannot be supported properly.
            }

            // d_name is filesystem-provided and can exceed what fits in fullpath
            // (NameLen bounds the stripped name, not the raw d_name plus the path
            // prefix); guard the total length so the strcpy cannot overflow fullpath[256].
            if (base_path_len + 1 + strlen(dirent->d_name) >= sizeof(fullpath))
                continue;

            strcpy(fullpath + base_path_len + 1, dirent->d_name);

            struct game_list_t *next = static_cast<game_list_t *>(malloc(sizeof(struct game_list_t)));
            if (!next) {
                listFailed = 1; // Never publish an allocation-limited scan as complete.
                break;
            }

            next->next = *glist;
            *glist = next;
            base_game_info_t *game = &next->gameinfo;
            memset(game, 0, sizeof(base_game_info_t));

            if (format == GAME_FORMAT_OLD_ISO) {
                // old iso format can't be cached
                strncpy(game->name, &dirent->d_name[GAME_STARTUP_MAX], NameLen);
                game->name[NameLen] = '\0';
                strncpy(game->startup, dirent->d_name, GAME_STARTUP_MAX - 1);
                game->startup[GAME_STARTUP_MAX - 1] = '\0';
                strncpy(game->extension, &dirent->d_name[GAME_STARTUP_MAX + NameLen], sizeof(game->extension) - 1);
                game->extension[sizeof(game->extension) - 1] = '\0';
            } else if (cacheLoaded && queryISOGameListCache(&cache, &cachedGInfo, dirent->d_name, &cacheHint) == 0) {
                // use cached entry
                memcpy(game, &cachedGInfo, sizeof(base_game_info_t));
            } else {
                // need to mount and read SYSTEM.CNF
                char startup[GAME_STARTUP_MAX];
                int MountFD = fileXioMount("iso:", fullpath, FIO_MT_RDONLY);

                if (MountFD < 0 || GetStartupExecName("iso:/SYSTEM.CNF;1", startup, GAME_STARTUP_MAX - 1) != 0) {
                    fileXioUmount("iso:");
                    *glist = next->next;
                    free(next);
                    continue;
                }

                strcpy(game->startup, startup);
                strncpy(game->name, dirent->d_name, NameLen);
                game->name[NameLen] = '\0';
                strncpy(game->extension, &dirent->d_name[NameLen], sizeof(game->extension) - 1);
                game->extension[sizeof(game->extension) - 1] = '\0';

                fileXioUmount("iso:");
                unsaved++;
            }

            game->parts = 1;
            game->media = type;
            game->format = format;
            game->sizeMB = 0;

            count++;

            if (canSave && unsaved > 0 && clock() - lastSaveAttempt >= ISO_SCAN_SAVE_INTERVAL) {
                if (saveISOScanProgress(path, cacheLoaded ? &cache : NULL, *glist, count) == 0) {
                    checkpoint = true;
                    unsaved = 0;
                }
                // Throttle failed attempts too. Stop and listing errors still retry dirty data immediately.
                lastSaveAttempt = clock();
            }
        }
        closedir(dir);
    } else {
        // opendir() failed: the directory could not be READ (device unreadable / bus wedged), which
        // is DISTINCT from a readable-but-empty directory (that opens fine and returns count 0). Signal
        // a read FAILURE with a negative return so sbReadList can preserve the last-good list instead
        // of blanking it on a transient wedge (MMCE<->MX4SIO SIO2 contention). Crucially, do NOT call
        // updateISOGameList here -- writing count 0 would rewrite the on-disk list cache to EMPTY,
        // persisting a transient failure across reboots.
        sbReadListErrno = errno;
        if (cacheLoaded)
            freeISOGameListCache(&cache);
        return -1;
    }

    // Stopped part way: the rows read so far are not the folder's list, so the scan reports a failed read (the caller
    // keeps the list it had). The discs it read are kept all the same (saveISOScanProgress), with the saved rows it
    // did not reach, so the next scan goes on from here instead of starting over.
    if (stopped) {
        if (canSave && unsaved > 0)
            saveISOScanProgress(path, cacheLoaded ? &cache : NULL, *glist, count);
        while (*glist != entryHead) {
            struct game_list_t *next = (*glist)->next;
            free(*glist);
            *glist = next;
        }
        if (cacheLoaded)
            freeISOGameListCache(&cache);
        sbReadListErrno = EINTR;
        return -1;
    }

    // A listing cut short by a read error (MX4SIO shares SIO2 with the memory cards) is not the folder: its rows are
    // listed, but games.bin keeps the saved rows it did not reach. Taken for the whole folder, it cut games.bin down
    // to the rows read, or deleted it when that was none, and the next scans read those discs again.
    if (listFailed) {
        if (canSave && unsaved > 0)
            saveISOScanProgress(path, cacheLoaded ? &cache : NULL, *glist, count);
        if (cacheLoaded)
            freeISOGameListCache(&cache);
        return count;
    }

    if (canSave) {
        // Even a checkpoint matching every row must be promoted to a complete list.
        const bool promote = progress == 0 && count > 0;
        const game_cache_list *previous = cacheLoaded && !promote ? &cache : NULL;
        if (updateISOGameList(path, previous, *glist, count) == 0 && checkpoint) {
            char filename[272];
            snprintf(filename, sizeof(filename), "%s/games.part", path);
            remove(filename);
        }
    }
    freeISOGameListCache(&cache);

    return count;
}

// Folder browsing: the current subpath below CD/DVD that the path composers inject. Set by sbReadList
// (from the sub it is scanning) and re-set explicitly by each device's launch/delete/rename leg via
// sbSetBrowseSub(folderGetSub(mode)), so a game inside a subfolder resolves correctly even when the
// launch does not go through a fresh scan (e.g. the Favourites tab launching another device's game).
static char sbBrowseSub[FOLDER_SUB_MAX] = "";

void sbSetBrowseSub(const char *sub)
{
    if (sub == NULL)
        sub = "";
    snprintf(sbBrowseSub, sizeof(sbBrowseSub), "%s", sub);
}

// De-duplicate folder rows across the CD and DVD passes (a single logical subfolder can hold both
// media, e.g. CD/RPGs and DVD/RPGs -> one "RPGs" row). Keeps the first occurrence, frees the rest.
// Returns the count of remaining unique folders.
static int sbDedupFolderList(struct game_list_t **head)
{
    int n = 0;
    struct game_list_t *a = *head;
    while (a != NULL) {
        struct game_list_t *b = a;
        while (b->next != NULL) {
            if (strcasecmp(b->next->gameinfo.name, a->gameinfo.name) == 0) {
                struct game_list_t *dup = b->next;
                b->next = dup->next;
                free(dup);
            } else {
                b = b->next;
            }
        }
        n++;
        a = a->next;
    }
    return n;
}

int sbReadList(base_game_info_t **list, const char *prefix, const char *sub, int *fsize, int *gamecount)
{
    int fd = -1, size, id = 0, ulError = 0;
    int count, cdRet, dvdRet;
    char path[256];
    const int atRoot = (sub == NULL || sub[0] == '\0');

    // Make this the active subpath for the path composers used before the next scan (size stat /
    // launch). A device leg also re-sets it explicitly at launch time.
    sbSetBrowseSub(sub);
    sbReadListErrno = 0;

    // Build into a LOCAL list and leave the caller's *list/*gamecount/*fsize UNTOUCHED until we know
    // the scan actually reached the device. On a TOTAL device-read failure (every directory's opendir
    // failed AND no ul.cfg) we keep the old list -- so a transient bus wedge (e.g. the MMCE<->MX4SIO
    // SIO2 contention) preserves the last-good list on screen instead of blanking it (issue: MMCE
    // lists vanish on a contended bus). A readable-but-empty device still shows empty (scan returns 0,
    // not < 0). Device removal is handled separately by page-visibility, not here.
    base_game_info_t *newlist = NULL;
    int newfsize = -1;

    // temporary storage for the game names
    struct game_list_t *dlist_head = NULL;
    // Folder rows (kept out of the games.bin cache). Collected only when folder browsing is on AND the
    // caller opted in by passing a non-NULL sub. A NULL sub is the opt-OUT signal for devices that do
    // not participate in folder browsing (ETH/SMB, which uses a "\\" separator): without this gate a
    // subdirectory in an SMB share would be listed as an ordinary, un-navigable, unlaunchable row on a
    // device whose updateMenuFromGameList never flags it as a folder. The folder-capable callers
    // (bdm/mmce/udpfs) always pass folderGetSub(mode), which is non-NULL ("" at the device root).
    struct game_list_t *folder_head = NULL;
    struct game_list_t **folderlist = (gEnableFolderNav && sub != NULL) ? &folder_head : NULL;

    // count iso games in "cd" directory (descending into the browse subpath when set)
    if (atRoot)
        snprintf(path, sizeof(path), "%sCD", prefix);
    else
        snprintf(path, sizeof(path), "%sCD/%s", prefix, sub);
    cdRet = scanForISO(path, SCECdPS2CD, &dlist_head, folderlist);
    count = cdRet;

    // count iso games in "dvd" directory
    if (atRoot)
        snprintf(path, sizeof(path), "%sDVD", prefix);
    else
        snprintf(path, sizeof(path), "%sDVD/%s", prefix, sub);
    dvdRet = scanForISO(path, SCECdPS2DVD, &dlist_head, folderlist);
    sbListCacheTrust = 0; // one list only; see sbListCacheFirstRead

    // Stopped part way by a launch: what was read is not the folder's contents, so the page keeps the list it had, as
    // for a device that would not answer. Replacing it would free the rows the launch is reading its game from.
    if (ioAbortRequested()) {
        while (dlist_head != NULL) {
            struct game_list_t *cur = dlist_head;
            dlist_head = dlist_head->next;
            free(cur);
        }
        while (folder_head != NULL) {
            struct game_list_t *cur = folder_head;
            folder_head = folder_head->next;
            free(cur);
        }
        sbReadListErrno = EINTR;
        return fsize == NULL ? -1 : *gamecount;
    }

    if (dvdRet >= 0) {
        count = count < 0 ? dvdRet : count + dvdRet;
    }

    // Merge the CD/DVD folder rows into one deduped set.
    int fcount = (folder_head != NULL) ? sbDedupFolderList(&folder_head) : 0;

    // Normalise a total-failure count to 0 up front, so every allocation/copy below works off a
    // non-negative game count. (A failed scan emits no folders, so fcount is 0 here today, but this
    // keeps the invariant explicit and robust to future changes.)
    if (count < 0)
        count = 0;

    // count and process games in ul.cfg -- a device-ROOT concept (USBLD split games live at the
    // library root); never present or scanned inside a browse subfolder.
    if (atRoot && fsize != NULL) {
        snprintf(path, sizeof(path), "%sul.cfg", prefix);
        fd = openFile(path, O_RDONLY);
    }
    if (fd >= 0) {
        USBExtreme_game_entry_t GameEntry;

        if (count < 0)
            count = 0;
        size = getFileSize(fd);
        const int recordSize = sizeof(USBExtreme_game_entry_t);
        const int maxEntries = INT_MAX / sizeof(base_game_info_t);
        const int ulEntries = size >= 0 ? size / recordSize : 0;
        if (size < 0)
            ulError = EIO;
        else if (size % recordSize != 0)
            ulError = EINVAL;
        else if (count > maxEntries - fcount || ulEntries > maxEntries - fcount - count)
            ulError = EOVERFLOW;
        else {
            newfsize = size;
            count += ulEntries;
        }

        int total = (count > 0 ? count : 0) + fcount;
        if (ulError == 0 && total > 0) {
            if ((newlist = (base_game_info_t *)malloc(sizeof(base_game_info_t) * total)) != NULL) {
                memset(newlist, 0, sizeof(base_game_info_t) * total);

                while (size >= recordSize) {
                    int received = 0;
                    while (received < recordSize) {
                        int got = read(fd, (char *)&GameEntry + received, recordSize - received);
                        if (got <= 0 || got > recordSize - received) {
                            ulError = EIO;
                            break;
                        }
                        received += got;
                    }
                    if (ulError != 0)
                        break;
                    size -= recordSize;
                    base_game_info_t *g = &newlist[id++];

                    // to ensure no leaks happen, we copy manually and pad the strings
                    memcpy(g->name, GameEntry.name, UL_GAME_NAME_MAX);
                    g->name[UL_GAME_NAME_MAX] = '\0';
                    memcpy(g->startup, GameEntry.startup, GAME_STARTUP_MAX);
                    g->startup[GAME_STARTUP_MAX] = '\0';
                    g->extension[0] = '\0';
                    g->parts = GameEntry.parts;
                    g->media = GameEntry.media;
                    g->format = GAME_FORMAT_USBLD;
                    g->sizeMB = 0;

                    /* TODO: size calculation is very slow
                    implmented some caching, or do not touch at all */

                    // calculate total size for individual game
                    /*int ulfd = 1;
                    u8 part;
                    unsigned int name_checksum = USBA_crc32(g->name);

                    for (part = 0; part < g->parts && ulfd >= 0; part++) {
                        snprintf(path, sizeof(path), "%sul.%08X.%s.%02x", prefix, name_checksum, g->startup, part);
                        ulfd = openFile(path, O_RDONLY);
                        if (ulfd >= 0) {
                            g->sizeMB += (getFileSize(ulfd) >> 20);
                            close(ulfd);
                        }
                    }*/
                }
            }
        }
        if (close(fd) < 0)
            ulError = EIO;
    } else if (count + fcount > 0) {
        newlist = (base_game_info_t *)malloc(sizeof(base_game_info_t) * (count + fcount));
        if (newlist != NULL)
            memset(newlist, 0, sizeof(base_game_info_t) * (count + fcount));
    }

    const int total = (count > 0 ? count : 0) + fcount;
    if (newlist != NULL) {
        // copy the dlist into the list, then append the folder rows after the games
        while ((id < total) && dlist_head) {
            struct game_list_t *cur = dlist_head;
            dlist_head = dlist_head->next;
            memcpy(&newlist[id++], &cur->gameinfo, sizeof(base_game_info_t));
            free(cur);
        }
        while ((id < total) && folder_head) {
            struct game_list_t *cur = folder_head;
            folder_head = folder_head->next;
            memcpy(&newlist[id++], &cur->gameinfo, sizeof(base_game_info_t));
            free(cur);
        }
    } else
        count = 0;

    // Free any nodes not consumed above (e.g. when the output array alloc failed).
    while (dlist_head) {
        struct game_list_t *cur = dlist_head;
        dlist_head = dlist_head->next;
        free(cur);
    }
    while (folder_head) {
        struct game_list_t *cur = folder_head;
        folder_head = folder_head->next;
        free(cur);
    }

    // A total device-read failure or failed output allocation must preserve the last-good list.
    // ISO-only callers need an explicit error so they retry instead of latching an empty library.
    if (ulError != 0 || (cdRet < 0 && dvdRet < 0 && fd < 0) || (total > 0 && newlist == NULL)) {
        if (ulError != 0)
            sbReadListErrno = ulError;
        free(newlist);
        return fsize == NULL ? -1 : *gamecount; // retain the last-good list; ISO-only callers must retry
    }

    // Success or genuinely-empty: publish the freshly-built list (frees the previous one).
    const int published = (newlist != NULL && total > 0) ? total : 0;
    free(*list);
    *list = newlist;
    if (fsize != NULL)
        *fsize = newfsize;
    *gamecount = published;

    return published;
}

extern int probed_fd;
extern u32 probed_lba;
extern u8 IOBuffer[2048];

static int ProbeZISO(int fd)
{
    struct
    {
        ZISO_header header;
        u32 first_block;
    } ziso_data;
    lseek(fd, 0, SEEK_SET);
    if (read(fd, &ziso_data, sizeof(ziso_data)) == sizeof(ziso_data) && ziso_data.header.magic == ZSO_MAGIC &&
        ziso_init(&ziso_data.header, ziso_data.first_block) == 0) { // a header it cannot read is no ZSO
        // set ISO file descriptor for ZSO reader
        probed_fd = fd;
        probed_lba = 0;
        return 1;
    } else {
        return 0;
    }
}

u32 sbGetMediaLsnCount(const char *path, u64 totalBytes)
{
    size_t len = strlen(path);
    u32 lsnCount = 0;
    int fd;

    if ((fd = open(path, O_RDONLY, 0666)) < 0)
        return 0; // cannot tell what the image is

    if (ProbeZISO(fd))
        lsnCount = ziso_total_block;
    // A ZSO file's size is its COMPRESSED size, so only its header's block count bounds the image.
    // ProbeZISO also fails on a header it could not read, so a .zso it rejects stays at 0.
    else if (len < 4 || strcasecmp(&path[len - 4], ".zso") != 0)
        lsnCount = (u32)(totalBytes / 2048);
    close(fd);

    return lsnCount;
}

u32 sbGetISO9660MaxLBA(const char *path)
{
    u32 maxLBA;
    int file;

    if ((file = open(path, O_RDONLY, 0666)) >= 0) {
        if (ProbeZISO(file)) {
            if (ziso_read_sector(IOBuffer, 16, 1) == 1) {
                maxLBA = *(u32 *)(IOBuffer + 80);
            } else {
                maxLBA = 0;
            }
        } else {
            lseek(file, 16 * 2048 + 80, SEEK_SET);
            if (read(file, &maxLBA, sizeof(maxLBA)) != sizeof(maxLBA))
                maxLBA = 0;
        }
        close(file);
    } else {
        maxLBA = 0;
    }

    return maxLBA;
}

int sbProbeISO9660(const char *path, base_game_info_t *game, u32 layer1_offset, u64 imageBytes)
{
    int result = -1, fd;
    char buffer[6];

    result = -1;
    if (game->media == SCECdPS2DVD) { // Only DVDs can have multiple layers.
        if ((fd = open(path, O_RDONLY, 0666)) >= 0) {
            if (ProbeZISO(fd)) {
                if (ziso_read_sector(IOBuffer, layer1_offset, 1) == 1 &&
                    ((IOBuffer[0x00] == 1) && (!strncmp((char *)(&IOBuffer[0x01]), "CD001", 5)))) {
                    result = 0;
                }
            } else if (imageBytes == 0 || (u64)layer1_offset * 2048 + sizeof(buffer) <= imageBytes) {
                if (lseek64(fd, (u64)layer1_offset * 2048, SEEK_SET) == (u64)layer1_offset * 2048) {
                    if ((read(fd, buffer, sizeof(buffer)) == sizeof(buffer)) &&
                        ((buffer[0x00] == 1) && (!strncmp(&buffer[0x01], "CD001", 5)))) {
                        result = 0;
                    }
                }
            }
            close(fd);
        } else
            result = fd;
    }

    return result;
}

// Compatibility modes a title needs by default, keyed by its startup ID. A default applies only while the
// game has no saved $Compatibility key, and every reader goes through sbGetCompatModes() -- the launch
// paths and the per-game screen alike -- so the screen always shows what will actually launch. Keep each
// entry evidence-backed: it changes launches for everyone who never opened that game's settings.
// `cores` and `devices` scope a default to the loader core and storage transport that actually need it
// (e.g. Wigget's MX4SIO compatibility configs in issue #711).
#define TITLE_CORE_OPL      0x1
#define TITLE_CORE_NEUTRINO 0x2
#define TITLE_CORE_ALL      (TITLE_CORE_OPL | TITLE_CORE_NEUTRINO)
static const struct
{
    const char *startup;
    int compatModes;
    int cores;
    int devices;
} sbTitleCompatDefaults[] = {
    {"SLES_511.14", COMPAT_MODE_1, TITLE_CORE_ALL, TITLE_DEV_ALL}, // Pro Evolution Soccer 2 (Europe): streamed audio breaks without Accurate Reads (upstream OPL #1686)
    {"SLUS_210.41", COMPAT_MODE_1, TITLE_CORE_ALL, TITLE_DEV_ALL}, // Shadow Hearts: Covenant (USA) disc 1: black screens / lock-ups on area changes and save loads (PCSX2 #7139: Mode 1 fixes it under OPL)
    {"SLUS_210.44", COMPAT_MODE_1, TITLE_CORE_ALL, TITLE_DEV_ALL}, // Shadow Hearts: Covenant (USA) disc 2: same engine and streaming as disc 1
    {"SLUS_201.51", COMPAT_MODE_2, TITLE_CORE_OPL, TITLE_DEV_ALL}, // Klonoa 2 (USA): gameplay micro-stutter on the OPL core, fixed by Synchronous reads (PSX-Place "Klonoa 2 & OPL"); smooth on Neutrino, so left alone there
    {"SLUS_217.23", COMPAT_MODE_6, TITLE_CORE_ALL, TITLE_DEV_ALL}, // Fatal Fury: Battle Archives Volume 2 (USA): black screen with IGR's VBLANK_END handler (upstream OPL #1762)
    // Jak and Daxter: The Precursor Legacy, every region (USA, Europe and its re-release, Japan and its
    // re-release): hangs on the "Sony presents" screen unless syscalls are unhooked and IGR is off
    // (upstream OPL #1171: "only modes 3 and 6"; PSX-Place OPL game bug reports, page 43: "Unhook
    // Syscalls, disable IGR"; a RiptOPL report of 2026-10-31). Neutrino unhooks the same IDs from its own
    // compat.toml, so the default is for the OPL core only.
    {"SCUS_971.24", COMPAT_MODE_3 | COMPAT_MODE_6, TITLE_CORE_OPL, TITLE_DEV_ALL},
    {"SCES_503.61", COMPAT_MODE_3 | COMPAT_MODE_6, TITLE_CORE_OPL, TITLE_DEV_ALL},
    {"SCES_506.14", COMPAT_MODE_3 | COMPAT_MODE_6, TITLE_CORE_OPL, TITLE_DEV_ALL},
    {"SCPS_150.21", COMPAT_MODE_3 | COMPAT_MODE_6, TITLE_CORE_OPL, TITLE_DEV_ALL},
    {"SCPS_550.04", COMPAT_MODE_3 | COMPAT_MODE_6, TITLE_CORE_OPL, TITLE_DEV_ALL},
    // MX4SIO per-game compatibility defaults contributed by Wigget (issue #711): only auto-enabled on
    // MX4SIO (BDM_TYPE_SDC) under the OPL core when no saved $Compatibility key overrides them.
    {"SCES_538.51", COMPAT_MODE_1 | COMPAT_MODE_3 | COMPAT_MODE_6, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SCUS_971.12", COMPAT_MODE_1 | COMPAT_MODE_6, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SCUS_971.24", COMPAT_MODE_1 | COMPAT_MODE_3 | COMPAT_MODE_6, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SCUS_971.98", COMPAT_MODE_6, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SCUS_972.65", COMPAT_MODE_1 | COMPAT_MODE_3 | COMPAT_MODE_6, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SCUS_973.30", COMPAT_MODE_1 | COMPAT_MODE_3 | COMPAT_MODE_6, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLES_526.36", COMPAT_MODE_1 | COMPAT_MODE_4, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLES_530.35", COMPAT_MODE_1, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_201.08", COMPAT_MODE_1, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_202.17", COMPAT_MODE_1 | COMPAT_MODE_2, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_202.23", COMPAT_MODE_1 | COMPAT_MODE_2 | COMPAT_MODE_3 | COMPAT_MODE_4 | COMPAT_MODE_5 | COMPAT_MODE_6, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_204.43", COMPAT_MODE_1 | COMPAT_MODE_2, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_204.45", COMPAT_MODE_1 | COMPAT_MODE_2, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_204.53", COMPAT_MODE_1 | COMPAT_MODE_2, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_204.88", COMPAT_MODE_6, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_206.36", COMPAT_MODE_1, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_206.40", COMPAT_MODE_1, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_206.58", COMPAT_MODE_1, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_206.68", COMPAT_MODE_1 | COMPAT_MODE_2 | COMPAT_MODE_3, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_206.75", COMPAT_MODE_1 | COMPAT_MODE_5, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_207.09", COMPAT_MODE_1, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_207.86", COMPAT_MODE_1 | COMPAT_MODE_2, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_208.27", COMPAT_MODE_1 | COMPAT_MODE_2 | COMPAT_MODE_3, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_208.73", COMPAT_MODE_1, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_208.82", COMPAT_MODE_1 | COMPAT_MODE_3, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_208.91", COMPAT_MODE_6, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_209.32", COMPAT_MODE_6, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_209.89", COMPAT_MODE_1 | COMPAT_MODE_2, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_210.91", COMPAT_MODE_1 | COMPAT_MODE_2, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_212.09", COMPAT_MODE_1 | COMPAT_MODE_2 | COMPAT_MODE_6, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_212.53", COMPAT_MODE_6, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_212.62", COMPAT_MODE_5, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_213.76", COMPAT_MODE_1, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_214.26", COMPAT_MODE_2 | COMPAT_MODE_3, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_214.43", COMPAT_MODE_1 | COMPAT_MODE_2, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_215.37", COMPAT_MODE_6, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_216.33", COMPAT_MODE_1, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_216.50", COMPAT_MODE_6, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_216.72", COMPAT_MODE_2 | COMPAT_MODE_6, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_217.23", COMPAT_MODE_1 | COMPAT_MODE_2 | COMPAT_MODE_6, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_217.25", COMPAT_MODE_6, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
    {"SLUS_217.78", COMPAT_MODE_1 | COMPAT_MODE_2 | COMPAT_MODE_3 | COMPAT_MODE_5, TITLE_CORE_OPL, TITLE_DEV_MX4SIO},
};

int sbTitleCompatDefault(config_set_t *configSet, int neutrino, int devices)
{
    int core = neutrino ? TITLE_CORE_NEUTRINO : TITLE_CORE_OPL;
    int modes = 0;
    const char *startup = NULL;
    unsigned int i;

    if (configSet == NULL || !configGetStr(configSet, CONFIG_ITEM_STARTUP, &startup) || startup == NULL)
        return 0;

    for (i = 0; i < sizeof(sbTitleCompatDefaults) / sizeof(sbTitleCompatDefaults[0]); i++) {
        if (!strcmp(startup, sbTitleCompatDefaults[i].startup) &&
            (sbTitleCompatDefaults[i].cores & core) &&
            (sbTitleCompatDefaults[i].devices & devices))
            modes |= sbTitleCompatDefaults[i].compatModes;
    }

    // A default only applies where the core implements it (Shadow Hearts' Mode 1, Fatal Fury's Mode 6 are OPL's).
    return modes & COMPAT_MODES_FOR_CORE(neutrino);
}

int sbGetCompatModes(config_set_t *configSet, int neutrino, int devices)
{
    int compatModes = 0;

    // A saved key wins even when it is 0: the per-game screen saves an explicit 0 for a title that has a
    // default, which is the only way to turn that default off.
    if (configSet != NULL && !configGetInt(configSet, CONFIG_ITEM_COMPAT, &compatModes))
        compatModes = sbTitleCompatDefault(configSet, neutrino, devices);

    return compatModes;
}

// Titles that write past the end of the IOP buffers they allocate. The OPL core's CDVDMAN gives each of
// their IOP allocations a pad sized to the overrun (IOPCORE_COMPAT_IOP_PAD); Neutrino applies its own p-membo2k to the
// same games from its compat.toml.
static const char *const sbIopPadTitles[] = {
    "SLUS_202.67", // .hack//Infection (USA): hangs loading into "The World" (neutrino #92; upstream OPL #106, #752, #1256)
    "SLES_522.37", // .hack//Infection (Europe)
    "SLKA_250.80", // .hack//Infection (Korea)
};

// Titles that read their next data too soon when it comes from anything faster than a disc drive. The OPL
// core's CDVDMAN waits as long as a disc seek before each of their non-contiguous reads
// (IOPCORE_COMPAT_SEEK_DELAY).
static const char *const sbSeekDelayTitles[] = {
    "SLUS_213.86", // Tales of the Abyss (USA): IOP crash in its SPU2 synthesizer module walking onto the field from Kaitzur (#185)
};

static int sbTitleListed(config_set_t *configSet, const char *const *titles, unsigned int count)
{
    const char *startup = NULL;
    unsigned int i;

    if (configSet == NULL || !configGetStr(configSet, CONFIG_ITEM_STARTUP, &startup) || startup == NULL)
        return 0;

    for (i = 0; i < count; i++) {
        if (!strcmp(startup, titles[i]))
            return 1;
    }

    return 0;
}

static int sbNeedsIopPad(config_set_t *configSet)
{
    return sbTitleListed(configSet, sbIopPadTitles, sizeof(sbIopPadTitles) / sizeof(sbIopPadTitles[0]));
}

static int sbNeedsSeekDelay(config_set_t *configSet)
{
    return sbTitleListed(configSet, sbSeekDelayTitles, sizeof(sbSeekDelayTitles) / sizeof(sbSeekDelayTitles[0]));
}

static const struct cdvdman_settings_common cdvdman_settings_common_sample = CDVDMAN_SETTINGS_DEFAULT_COMMON;

// Translated text is data, not a format string: a .lng line arrives unvalidated, and a stray %n or
// extra %s in it would make snprintf write or read through `arg`. Put `arg` at the first "%s" instead.
static void sbFillArg(char *out, int size, const char *tmpl, const char *arg)
{
    const char *at = strstr(tmpl, "%s");

    if (at == NULL)
        snprintf(out, size, "%s", tmpl);
    else
        snprintf(out, size, "%.*s%s%s", (int)(at - tmpl), tmpl, arg, at + 2);
}

// An IGR Path on USB (#731). After an IGR the EE core reboots the IOP from ROM and loads
// mc0:/SYS-CONF/USBD.IRX + USBHDFSD.IRX before it can open a mass: ELF, or the mc1: pair when mc0 has
// no USBD.IRX (ee_core/src/padhook.c, t_loadElf). Those are FMCB's files, so without FMCB the IGR
// dropped to the PS2 browser. Offer to write ours when an OPL-core launch will need them: ask once per
// session, never replace a file that is there, and never leave half a pair behind. Only OPL-core
// launches call this (not sbPrepare, which UDPFS also runs): Neutrino never reads the IGR path. They
// call it before any MMCE game-ID switch, so mc0: is still the boot card.
void sbEnsureIgrUsbDrivers(int compatmask)
{
    gSupportBase.ensureIgrUsbDrivers(compatmask);
}

void SupportBase::ensureIgrUsbDrivers(int compatmask)
{
    static const char *names[2] = {"USBD.IRX", "USBHDFSD.IRX"};
    const void *data[2] = {usbd_irx, usbhdfsd_irx};
    int size[2] = {size_usbd_irx, size_usbhdfsd_irx};
    int have[2][2] = {{0}}, wrote[2] = {0, 0};
    int mc, i, need[2] = {0, 0}, rc = 0;
    char dir[16], path[2][32], msg[512];

    if (igrUsbAsked_ || (compatmask & COMPAT_MODE_6) || strncmp(gExitPath, "mass", 4) != 0)
        return;
    if ((gAutoLaunchGame != NULL) || (gAutoLaunchBDMGame != NULL))
        return; // nobody at the pad to answer

    // The core commits to mc0 once mc0's USBD.IRX loads, and tries mc1 only when it does not, so
    // mc1 is not even looked at then (two memory card reads fewer on every launch).
    for (mc = 0; mc < 2 && !have[0][0]; mc++) {
        for (i = 0; i < 2; i++) {
            snprintf(path[i], sizeof(path[i]), "mc%d:/SYS-CONF/%s", mc, names[i]);
            have[mc][i] = sbFileExists(path[i]);
        }
    }
    if ((have[0][0] && have[0][1]) || (have[1][0] && have[1][1]))
        return;
    // Take a card with room for what it is missing, mc0 first as the core looks there first; mc0 is
    // forced once it has USBD.IRX. With no room anywhere, offer on the first card present anyway, so the
    // write fails with the "card full" message instead of the IGR silently dropping to the browser.
    for (mc = 0; mc < 2; mc++)
        for (i = 0; i < 2; i++)
            need[mc] += have[mc][i] ? 0 : size[i];
    if (have[0][0] || vcdMcHasSpace("mc0:", need[0]) == 1)
        mc = 0;
    else if (vcdMcHasSpace("mc1:", need[1]) == 1)
        mc = 1;
    else if (vcdMcHasSpace("mc0:", 0) >= 0)
        mc = 0;
    else if (vcdMcHasSpace("mc1:", 0) >= 0)
        mc = 1;
    else
        return; // no usable memory card to hold them

    igrUsbAsked_ = 1;
    snprintf(dir, sizeof(dir), "mc%d:/SYS-CONF", mc);
    sbFillArg(msg, sizeof(msg), _l(_STR_IGR_USB_DRIVERS_PROMPT), dir);
    if (!host::ui().msgBox(msg, 1, NULL))
        return;

    if (vcdMcHasSpace(dir, need[mc]) == 0)
        rc = -2;
    else
        mkdir(dir, 0777); // fails harmlessly when it already exists
    for (i = 0; i < 2 && rc == 0; i++) {
        if (have[mc][i])
            continue;
        snprintf(path[i], sizeof(path[i]), "%s/%s", dir, names[i]);
        rc = vcdSafeWriteFile(path[i], data[i], size[i]);
        wrote[i] = (rc == 0);
    }
    LOG("IGR: USB drivers for %s -> %s (%d)\n", gExitPath, dir, rc);
    if (rc != 0) {
        for (i = 0; i < 2; i++) {
            if (wrote[i])
                unlink(path[i]); // the core would load the one and fail the other
        }
        sbFillArg(msg, sizeof(msg), _l(_STR_IGR_USB_DRIVERS_FAILED), dir);
        host::ui().msgBox(msg, 0, NULL);
    }
}

int sbPrepare(base_game_info_t *game, config_set_t *configSet, int size_cdvdman, void **cdvdman_irx, int *patchindex, int nativeLaunch)
{
    int i;
    struct cdvdman_settings_common *settings;

    int compatmask = sbGetCompatModes(configSet, 0); // OPL core: sbPrepare patches its CDVDMAN

    char gameid[5];
    configGetDiscIDBinary(configSet, gameid);

    for (i = 0, settings = NULL; i <= size_cdvdman - (int)sizeof(cdvdman_settings_common_sample); i += 4) {
        if (!memcmp((void *)((u8 *)cdvdman_irx + i), &cdvdman_settings_common_sample, sizeof(cdvdman_settings_common_sample))) {
            settings = (struct cdvdman_settings_common *)((u8 *)cdvdman_irx + i);
            break;
        }
    }
    if (settings == NULL) {
        LOG("sbPrepare: unable to locate patch zone.\n");
        return -1;
    }

    if (game != NULL) {
        settings->NumParts = game->parts;
        settings->media = game->media;
    }
    settings->flags = 0;

    if (compatmask & COMPAT_MODE_1) {
        settings->flags |= IOPCORE_COMPAT_ACCU_READS;
    }

    // Slow Reads is Accurate Reads at the CD rate, so it turns Accurate Reads on by itself (#924).
    if (compatmask & COMPAT_MODE_8) {
        settings->flags |= IOPCORE_COMPAT_ACCU_READS | IOPCORE_COMPAT_SLOW_READS;
    }

    if (compatmask & COMPAT_MODE_2) {
        settings->flags |= IOPCORE_COMPAT_ALT_READ;
    }

    if (compatmask & COMPAT_MODE_4) {
        settings->flags |= IOPCORE_COMPAT_0_SKIP_VIDEOS;
    }

    if (compatmask & COMPAT_MODE_5) {
        settings->flags |= IOPCORE_COMPAT_EMU_DVDDL;
    }

    if (compatmask & COMPAT_MODE_6) {
        settings->flags |= IOPCORE_ENABLE_POFF;
    }

    if (sbNeedsIopPad(configSet)) {
        settings->flags |= IOPCORE_COMPAT_IOP_PAD;
    }

    // Mode 9 lets any game have the seek delay; the listed titles always get it.
    if ((compatmask & COMPAT_MODE_9) || sbNeedsSeekDelay(configSet)) {
        settings->flags |= IOPCORE_COMPAT_SEEK_DELAY;
    }

    settings->mediaLsnCount = 0; // each device leg measures it after sbPrepare; 0 = trust the PVD
    settings->fakemodule_flags = 0;
    settings->fakemodule_flags |= FAKE_MODULE_FLAG_CDVDFSV;
    settings->fakemodule_flags |= FAKE_MODULE_FLAG_CDVDSTM;

    InitGSMConfig(configSet);

    InitCheatsConfig(configSet);

    config_set_t *configGame = configGetByType(CONFIG_GAME);

#ifdef PADEMU
    gPadEmuSource = 0;
    gEnablePadEmu = 0;
    gPadEmuSettings = 0;
    gPadMacroSource = 0;
    gPadMacroSettings = 0;

    if (configGetInt(configSet, CONFIG_ITEM_PADEMUSOURCE, &gPadEmuSource)) {
        configGetInt(configSet, CONFIG_ITEM_ENABLEPADEMU, &gEnablePadEmu);
        configGetInt(configSet, CONFIG_ITEM_PADEMUSETTINGS, &gPadEmuSettings);
    } else {
        configGetInt(configGame, CONFIG_ITEM_ENABLEPADEMU, &gEnablePadEmu);
        configGetInt(configGame, CONFIG_ITEM_PADEMUSETTINGS, &gPadEmuSettings);
    }

    if (configGetInt(configSet, CONFIG_ITEM_PADMACROSOURCE, &gPadMacroSource)) {
        configGetInt(configSet, CONFIG_ITEM_PADMACROSETTINGS, &gPadMacroSettings);
    } else {
        configGetInt(configGame, CONFIG_ITEM_PADMACROSETTINGS, &gPadMacroSettings);
    }

#ifdef RETROACHIEVEMENTS
    // The experimental network gamepad (xeRAbora 2.3.0): with no pad emulator configured, or one
    // with no port ticked, it gets port 1. Network mode ignores multitap, so a mask with only
    // multitap-slot bits would leave both ordinary pads unrouted. It works only in a game RA
    // telemetry follows; elsewhere the emulator finds no gamepad state and hands the real pad back.
    int netModeSelected = gEnablePadEmu && (gPadEmuSettings & 0xFF) == PADEMU_SOURCE_NET;
    int enabledPorts = (gPadEmuSettings >> 8) & (netModeSelected ? 0x03 : 0xFF);
    if (gRANetPad && gRATelemetry && (!gEnablePadEmu || enabledPorts == 0)) {
        gEnablePadEmu = 1;
        gPadEmuSettings = PADEMU_SOURCE_NET | (1 << 8);
    } else if (netModeSelected) {
        gPadEmuSettings &= ~((1 << 24) | 0xFC00);
        if (((gPadEmuSettings >> 8) & 0x03) == 0)
            gPadEmuSettings |= (1 << 8);
    }
#endif

    if (gEnablePadEmu) {
        settings->fakemodule_flags |= FAKE_MODULE_FLAG_USBD;
    }
#endif
    // sanitise the settings
    gOSDLanguageSource = 0;
    gOSDLanguageEnable = 0;
    gOSDLanguageValue = 0;
    gOSDTVAspectRatio = 0;
    gOSDVideOutput = 0;

    if (configGetInt(configSet, CONFIG_ITEM_OSD_SETTINGS_SOURCE, &gOSDLanguageSource)) {
        configGetInt(configSet, CONFIG_ITEM_OSD_SETTINGS_ENABLE, &gOSDLanguageEnable);
        configGetInt(configSet, CONFIG_ITEM_OSD_SETTINGS_LANGID, &gOSDLanguageValue);
        configGetInt(configSet, CONFIG_ITEM_OSD_SETTINGS_TV_ASP, &gOSDTVAspectRatio);
        configGetInt(configSet, CONFIG_ITEM_OSD_SETTINGS_VMODE, &gOSDVideOutput);
    } else {
        configGetInt(configGame, CONFIG_ITEM_OSD_SETTINGS_ENABLE, &gOSDLanguageEnable);
        configGetInt(configGame, CONFIG_ITEM_OSD_SETTINGS_LANGID, &gOSDLanguageValue);
        configGetInt(configGame, CONFIG_ITEM_OSD_SETTINGS_TV_ASP, &gOSDTVAspectRatio);
        configGetInt(configGame, CONFIG_ITEM_OSD_SETTINGS_VMODE, &gOSDVideOutput);
    }

    *patchindex = i;

    if (nativeLaunch) {
        const char *consoleID = NULL;
        configGetStr(configSet, CONFIG_ITEM_ILINK_ID, &consoleID);
        if (oplParseILinkID(consoleID, settings->ilink_id) < 0) {
            diagLog("launch: invalid $ILinkID; using the real console ID");
            host::ui().msgBox(_l(_STR_LAUNCH_CONSOLE_ILINK_ID_FALLBACK), 0, NULL);
        }
    }

    // game id
    memcpy(settings->DiscID, gameid, sizeof(settings->DiscID));

    return compatmask;
}

void sbUnprepare(void *pCommon)
{
    memcpy(pCommon, &cdvdman_settings_common_sample, sizeof(struct cdvdman_settings_common));
}

int sbPrepareDeviceCompat(config_set_t *configSet, struct cdvdman_settings_common *settings, int compatmask, int devices)
{
    int effective = sbGetCompatModes(configSet, 0, devices);
    if (effective == compatmask)
        return compatmask;

    if (effective & COMPAT_MODE_1)
        settings->flags |= IOPCORE_COMPAT_ACCU_READS;
    if (effective & COMPAT_MODE_8)
        settings->flags |= IOPCORE_COMPAT_ACCU_READS | IOPCORE_COMPAT_SLOW_READS;
    if (effective & COMPAT_MODE_2)
        settings->flags |= IOPCORE_COMPAT_ALT_READ;
    if (effective & COMPAT_MODE_4)
        settings->flags |= IOPCORE_COMPAT_0_SKIP_VIDEOS;
    if (effective & COMPAT_MODE_5)
        settings->flags |= IOPCORE_COMPAT_EMU_DVDDL;
    if (effective & COMPAT_MODE_6)
        settings->flags |= IOPCORE_ENABLE_POFF;
    if (effective & COMPAT_MODE_9)
        settings->flags |= IOPCORE_COMPAT_SEEK_DELAY;

    return effective;
}

// Writes the USBLD games of list, except excludeID, to path. 0 only when every entry was written and the
// file closed cleanly: a buffered write can first fail at fclose.
static int sbWriteULCfg(const char *path, base_game_info_t **list, int gamecount, int excludeID)
{
    USBExtreme_game_entry_t GameEntry;
    int i, ok = 1;

    FILE *file = fopen(path, "wb");
    if (file == NULL)
        return -1;

    memset(&GameEntry, 0, sizeof(GameEntry));
    GameEntry.Byte08 = 0x08; // just to be compatible with original ul.cfg
    memcpy(GameEntry.magic, "ul.", 3);

    for (i = 0; ok && i < gamecount; i++) {
        base_game_info_t *game = &(*list)[i];

        if (game->format == GAME_FORMAT_USBLD && (i != excludeID)) {
            memcpy(GameEntry.startup, game->startup, GAME_STARTUP_MAX);
            memcpy(GameEntry.name, game->name, UL_GAME_NAME_MAX);
            // don't fill last symbol with zero, cause trailing symbol can be useful character
            GameEntry.parts = game->parts;
            GameEntry.media = game->media;

            ok = fwrite(&GameEntry, sizeof(GameEntry), 1, file) == 1;
        }
    }

    if (fclose(file) != 0)
        ok = 0;
    return ok ? 0 : -1;
}

// ul.cfg lists every USBLD game on the device, so it is never truncated in place (#1068): the new list
// goes to ul.cfg.new and replaces ul.cfg only after every entry and the close succeeded. A failed write
// (a full device, a drive or share dropping out) leaves ul.cfg as it was: -1. A driver that refuses to
// rename onto an existing file gets the old list removed first. If the old list cannot be removed (a
// read-only ul.cfg), it still stands: -1. If the second rename fails too, ul.cfg is written directly, as
// before. 0 = ul.cfg holds the new list; 1 = only ul.cfg.new does (rename it on a PC before the next UL
// delete or rename, which rewrites ul.cfg.new). The menu shows no error; failures are logged.
static int sbRebuildULCfg(base_game_info_t **list, const char *prefix, int gamecount, int excludeID)
{
    char path[256], staged[264];
    snprintf(path, sizeof(path), "%sul.cfg", prefix);
    snprintf(staged, sizeof(staged), "%s.new", path);

    if (sbWriteULCfg(staged, list, gamecount, excludeID) != 0) {
        unlink(staged);
        LOG("sbRebuildULCfg: writing %s failed; %s left as it was\n", staged, path);
        return -1;
    }
    if (rename(staged, path) == 0)
        return 0;
    if (unlink(path) != 0) {
        FILE *old = fopen(path, "rb");
        if (old != NULL) {
            fclose(old);
            unlink(staged);
            LOG("sbRebuildULCfg: %s cannot be replaced or removed; left as it was\n", path);
            return -1;
        }
    }
    if (rename(staged, path) == 0)
        return 0;
    if (sbWriteULCfg(path, list, gamecount, excludeID) == 0) {
        unlink(staged);
        return 0;
    }
    LOG("sbRebuildULCfg: replacing %s failed; the new list is in %s\n", path, staged);
    return 1;
}

static void sbCreatePath_name(const base_game_info_t *game, char *path, const char *prefix, const char *sep, int part, const char *game_name)
{
    // Folder browsing: a game inside a subfolder sits at <prefix>CD|DVD/<sub>/<name>. sbBrowseSub is
    // "" for the normal device-root case, so subseg collapses to nothing and the path is unchanged.
    // WITHOUT this, every consumer of sbCreatePath composed a DEVICE-ROOT path for a game the user
    // opened from a subfolder: launch open()s a file that is not there, and sbDelete unlink()s the
    // root path -- which, if a same-named ISO exists at the root, silently deletes the WRONG game.
    // ul.cfg (USBLD) is a device-root-only concept and is deliberately left unprefixed.
    char subseg[FOLDER_SUB_MAX + 2];
    if (sbBrowseSub[0] != '\0')
        snprintf(subseg, sizeof(subseg), "%s%s", sbBrowseSub, sep);
    else
        subseg[0] = '\0';

    switch (game->format) {
        case GAME_FORMAT_USBLD:
            snprintf(path, 256, "%sul.%08X.%s.%02x", prefix, USBA_crc32(game_name), game->startup, part);
            break;
        case GAME_FORMAT_ISO:
            snprintf(path, 256, "%s%s%s%s%s%s", prefix, (game->media == SCECdPS2CD) ? "CD" : "DVD", sep, subseg, game_name, game->extension);
            break;
        case GAME_FORMAT_OLD_ISO:
            snprintf(path, 256, "%s%s%s%s%s.%s%s", prefix, (game->media == SCECdPS2CD) ? "CD" : "DVD", sep, subseg, game->startup, game_name, game->extension);
            break;
        case GAME_FORMAT_FOLDER:
            path[0] = '\0'; // a folder is never launched / deleted / renamed / pathed
            break;
    }
}

void sbCreatePath(const base_game_info_t *game, char *path, const char *prefix, const char *sep, int part)
{
    sbCreatePath_name(game, path, prefix, sep, part, game->name);
}

void sbDelete(base_game_info_t **list, const char *prefix, const char *sep, int gamecount, int id)
{
    int part;
    char path[256];
    base_game_info_t *game = &(*list)[id];

    for (part = 0; part < game->parts; part++) {
        sbCreatePath(game, path, prefix, sep, part);
        unlink(path);
    }

    if (game->format == GAME_FORMAT_USBLD) {
        sbRebuildULCfg(list, prefix, gamecount, id);
    }
}

// Renames parts [0, count) of a game from one name to another; returns how many were renamed.
static int sbRenameParts(const base_game_info_t *game, const char *prefix, const char *sep, int count, const char *from, const char *to)
{
    char oldpath[256], newpath[256];
    int part;
    for (part = 0; part < count; part++) {
        sbCreatePath_name(game, oldpath, prefix, sep, part, from);
        sbCreatePath_name(game, newpath, prefix, sep, part, to);
        if (rename(oldpath, newpath) != 0)
            break;
    }
    return part;
}

void sbRename(base_game_info_t **list, const char *prefix, const char *sep, int gamecount, int id, char *newname)
{
    base_game_info_t *game = &(*list)[id];
    char oldname[UL_GAME_NAME_MAX + 1];

    int renamed = sbRenameParts(game, prefix, sep, game->parts, game->name, newname);
    if (renamed == game->parts) {
        if (game->format != GAME_FORMAT_USBLD)
            return;
        memcpy(oldname, game->name, sizeof(oldname));
        memset(game->name, 0, UL_GAME_NAME_MAX + 1);
        memcpy(game->name, newname, UL_GAME_NAME_MAX);
        if (sbRebuildULCfg(list, prefix, gamecount, -1) >= 0)
            return; // 1: the old ul.cfg is gone and ul.cfg.new lists the new name, so keep it

        memcpy(game->name, oldname, sizeof(oldname));
    }
    // A split game whose parts carry two names, or whose ul.cfg entry names neither, cannot be
    // found: put the renamed parts back and keep the old name.
    sbRenameParts(game, prefix, sep, renamed, newname, game->name);
}

// When 0 (the default, used while scrolling the game list) sbPopulateConfig skips the
// per-game size stat -- over SMB a fresh stat() of an ISO can cost several seconds, and the
// main page only needs the metadata-derived badges (#DiscType/#Media/#Format), never #Size.
// The info screen flips this on via menuRequestInfoSize() so #Size still resolves on demand;
// game->sizeMB is cached after the first resolve, so later scrolls show the size for free.
// The gate itself lives in gSupportBase (include/supportbaseint.h).
void SupportBase::setConfigStatSize(int enable)
{
    configStatSizeThread_ = enable ? GetThreadId() : -1;
}

int SupportBase::configStatSizeEnabled() const
{
    return configStatSizeThread_ >= 0 && configStatSizeThread_ == GetThreadId();
}

void sbSetConfigStatSize(int enable)
{
    gSupportBase.setConfigStatSize(enable);
}

int sbConfigStatSizeEnabled(void)
{
    return gSupportBase.configStatSizeEnabled();
}

// A game image's size in MiB. stat() first; when a driver's stat reports no size (RIPPS2 build 126 found MMCE
// showing "0 MiB"), open the file and ask for its end instead. lseek64 so images over 2 GiB do not wrap. Returns 0
// when neither works, which leaves the caller's "not measured" state as it was.
static int sbFileSizeMB(const char *path)
{
    struct stat st;
    int fd;
    s64 end;

    if (stat(path, &st) == 0 && st.st_size > 0)
        return (int)(st.st_size >> 20);
    fd = open(path, O_RDONLY);
    if (fd < 0)
        return 0;
    end = lseek64(fd, 0, SEEK_END);
    close(fd);
    return end > 0 ? (int)(end >> 20) : 0;
}

// Info-screen #Size for a PS1 row. sbPopulateConfig never stats one: its prefix is the OPL config
// root, while PS1 games live under the device's PS1 root (POPS/<name>.VCD or EMBER/games/<name>/).
// ps1Root ends in its separator. No-op off the info path, for non-PS1 rows, or once sizeMB is cached.
void sbResolvePs1Size(base_game_info_t *game, const char *ps1Root, config_set_t *config)
{
    char gamepath[256];

    if (!gSupportBase.configStatSizeEnabled() || game == NULL || ps1Root == NULL || config == NULL || game->sizeMB != 0)
        return;

    if (!strcasecmp(game->extension, ".VCD")) {
        if (vcdBuildGamePath(ps1Root, game->name, game->vcdFolder, game->extension, gamepath, sizeof(gamepath)))
            game->sizeMB = sbFileSizeMB(gamepath);
    } else if (cueIsCueEntry(game))
        game->sizeMB = cueGameSizeMB(ps1Root, game->name);
    else
        return;

    configSetInt(config, CONFIG_ITEM_SIZE, game->sizeMB);
}

config_set_t *sbPopulateConfig(base_game_info_t *game, const char *prefix, const char *sep)
{
    return sbPopulateConfigIn(game, prefix, sep, NULL);
}

// CFG folder index for a whole-list pass (CFG Titles). That pass asks every row for its config, and most rows
// have no CFG file: each one used to cost a failed open (two for a PS1 row with an id), which over UDPFS is a
// network round trip per row. While armed, the first config read lists <prefix>CFG once, and every later read
// skips a file the listing does not hold. The match ignores letter case, so a hit on a case-sensitive server
// only costs the open it always did. A listing that fails part way is not trusted: reads go ahead as before.
// Owned by the arming thread; any other thread (the Info screen, a save) reads files directly.
static struct
{
    int armed;
    int owner;
    int builds;      // listings this pass: a list that mixes devices (Favourites) would re-list per row
    int valid;       // dir was listed completely
    char dir[256];   // "<prefix>CFG<sep>"
    char **names;    // sorted, case-insensitively
    int count;
} sbCfgIndex;

static void sbCfgIndexDrop(void)
{
    for (int i = 0; i < sbCfgIndex.count; i++)
        free(sbCfgIndex.names[i]);
    free(sbCfgIndex.names);
    sbCfgIndex.names = NULL;
    sbCfgIndex.count = 0;
    sbCfgIndex.valid = 0;
    sbCfgIndex.dir[0] = '\0';
}

void sbCfgIndexArm(int on)
{
    sbCfgIndexDrop();
    sbCfgIndex.armed = on;
    sbCfgIndex.builds = 0;
    sbCfgIndex.owner = on ? GetThreadId() : -1;
}

static int sbCfgNameCmp(const void *a, const void *b)
{
    return strcasecmp(*(char *const *)a, *(char *const *)b);
}

static void sbCfgIndexBuild(const char *dir)
{
    sbCfgIndexDrop();
    snprintf(sbCfgIndex.dir, sizeof(sbCfgIndex.dir), "%s", dir);
    // opendir wants the folder without its trailing separator on some drivers.
    char folder[256];
    snprintf(folder, sizeof(folder), "%s", dir);
    size_t n = strlen(folder);
    if (n > 0 && (folder[n - 1] == '/' || folder[n - 1] == '\\'))
        folder[n - 1] = '\0';
    errno = 0;
    DIR *d = opendir(folder);
    if (d == NULL) {
        sbCfgIndex.valid = errno == ENOENT || errno == ENOTDIR; // no CFG folder: no CFG files
        return;
    }
    int cap = 0;
    for (;;) {
        errno = 0;
        struct dirent *de = readdir(d);
        if (de == NULL) {
            sbCfgIndex.valid = errno == 0;
            break;
        }
        size_t len = strlen(de->d_name);
        if (len < 5 || strcasecmp(de->d_name + len - 4, ".cfg") != 0)
            continue;
        if (sbCfgIndex.count == cap) {
            int grown = cap ? cap * 2 : 64;
            char **next = (char **)realloc(sbCfgIndex.names, (size_t)grown * sizeof(char *));
            if (next == NULL)
                break; // valid stays 0: read files directly
            sbCfgIndex.names = next;
            cap = grown;
        }
        if ((sbCfgIndex.names[sbCfgIndex.count] = strdup(de->d_name)) == NULL)
            break;
        sbCfgIndex.count++;
    }
    closedir(d);
    if (sbCfgIndex.valid && sbCfgIndex.count > 1)
        qsort(sbCfgIndex.names, sbCfgIndex.count, sizeof(char *), sbCfgNameCmp);
}

// 1 when path ("<dir><name>.cfg") is known not to exist; 0 when it may exist or nothing is known.
static int sbCfgIndexMissing(const char *path)
{
    if (!sbCfgIndex.armed || sbCfgIndex.owner != GetThreadId() || path == NULL)
        return 0;
    const char *slash = strrchr(path, '/'), *back = strrchr(path, '\\');
    const char *file = (back != NULL && (slash == NULL || back > slash)) ? back + 1 : (slash != NULL ? slash + 1 : NULL);
    if (file == NULL || (size_t)(file - path) >= sizeof(sbCfgIndex.dir))
        return 0;
    if (strncmp(sbCfgIndex.dir, path, (size_t)(file - path)) != 0 || sbCfgIndex.dir[file - path] != '\0') {
        if (++sbCfgIndex.builds > 4) {
            sbCfgIndexDrop(); // rows from several devices: plain reads are cheaper than re-listing
            sbCfgIndex.armed = 0;
            return 0;
        }
        char dir[256];
        memcpy(dir, path, (size_t)(file - path));
        dir[file - path] = '\0';
        sbCfgIndexBuild(dir);
    }
    if (!sbCfgIndex.valid)
        return 0;
    if (sbCfgIndex.count == 0)
        return 1;
    return bsearch(&file, sbCfgIndex.names, sbCfgIndex.count, sizeof(char *), sbCfgNameCmp) == NULL;
}

config_set_t *sbPopulateConfigIn(base_game_info_t *game, const char *prefix, const char *sep, const char *cfgDir)
{
    char path[256];
    struct stat st;

    // VCD data is keyed primarily by the full filename basename; a strict leading disc ID is only
    // a compatibility fallback when the filename CFG is absent. Everything else keys by startup ID.
    // WHY: game->startup is char[13] (GAME_STARTUP_MAX 12) and vcdsupport.c copies the WHOLE VCD
    // basename into it, so keying a VCD by startup TRUNCATES at 12 chars -- "Final Fantasy VII
    // (Disc 1)" and "(Disc 2)" both become "Final Fantas" and SHARE one CFG file, silently
    // cross-applying per-game core/VMC/video/GSM settings. Real PS2 disc IDs are 11 chars and fit,
    // which is why the official base never exhibits this; VCD names do not.
    //
    // An Ember (.CUE) row has the same problem -- its startup is the game FOLDER name cut to 12
    // ("Crash Bandicoot (USA)" and "Crash Bandicoot 2 ..." shared CFG/Crash Bandic.cfg), and a
    // Favourites proxy has no startup at all (CFG/.cfg) -- so it keys by the full name as well. It is a
    // PS1 row for the size stat and disc badges below, too.
    const int isVcd = !strcasecmp(game->extension, ".VCD");
    const int isPs1 = isVcd || cueIsCueEntry(game);
    const char *cfgKey = isPs1 ? game->name : game->startup;

    // cfgDir, if set, keeps the settings instead of the game's device, which is read-only (belomaxorka / YAOPL
    // 7781959c): a save there would be acknowledged and dropped.
    if (cfgDir != NULL)
        snprintf(path, sizeof(path), "%s%s.cfg", cfgDir, cfgKey);
    else
        snprintf(path, sizeof(path), "%sCFG%s%s.cfg", prefix, sep, cfgKey);
    config_set_t *config = configAlloc(0, NULL, path);
    if (config == NULL)
        return NULL;
    // A row with no key (a folder row, a Favourites proxy) has no CFG of its own: CFG/.cfg was opened, and missed,
    // for each one on every pass (UDPFS log, 11 Dec).
    int configLoaded = cfgKey[0] != '\0' && !sbCfgIndexMissing(path) && configRead(config); // Does not matter if the config file could be loaded or not.
    if (cfgDir == NULL && !isPs1) {
        if (configLoaded)
            config->allowEmptyFileRemoval();
        else
            config->allowEmptyFileRemovalAfterWrite();
    }
    if (!configLoaded && cfgDir != NULL) {
        // Nothing saved in cfgDir yet: a CFG that a PC manager put on the device still applies, and the next
        // save goes to cfgDir. The device is never written to.
        char devicePath[256];

        snprintf(devicePath, sizeof(devicePath), "%sCFG%s%s.cfg", prefix, sep, cfgKey);
        if (config->rename(devicePath)) {
            configLoaded = configRead(config);
            config->rename(path);
        }
    }

    // PS1 rows (both cores): CFG/<title id>.cfg, keyed by the same id the cover art uses (original
    // #1049), so an installer-written or PSBBN/RetroGEM-style per-game CFG applies whatever the row is
    // called. CFG/<name>.cfg stays the identity and the only save target: its own values always win,
    // and the id file is never written -- the first save copies what it supplied into the name cfg.
    // Without a name cfg the id file supplies settings too (what the VCD-only filename-id fallback
    // did); beside one it fills only the display metadata the name cfg lacks (plain keys: Title,
    // Description, Genre, ...), so a settings key never crosses into a cfg the user already saved.
    // Zero disc IO: the memo answers from the free filename parse or an id the art path already
    // settled at scan time (PS1 games.bin), which keeps the CFG Titles all-rows pass from opening disc images.
    if (isPs1) {
        char idKey[VCD_ID_MAX];
        if (ps1RowIdCached(game->name, isVcd ? PS1_ROW_VCD : PS1_ROW_CUE, idKey, sizeof(idKey), prefix) && strcmp(idKey, cfgKey) != 0) {
            snprintf(path, sizeof(path), "%sCFG%s%s.cfg", prefix, sep, idKey);
            config_set_t *byId = sbCfgIndexMissing(path) ? NULL : configAlloc(0, NULL, path);
            if (byId != NULL) {
                if (configRead(byId)) {
                    bool wasModified = config->modified();
                    for (const config_value_t *v = byId->entries(); v != NULL; v = v->next) {
                        const char *have = NULL;
                        if (v->key[0] == '#' || (configLoaded && v->key[0] == '$') ||
                            (configGetStr(config, v->key, &have) && have != NULL && have[0] != '\0'))
                            continue;
                        configSetStr(config, v->key, v->val);
                    }
                    if (!wasModified)
                        config->clearModified(); // loaded data only: never dirties the name cfg
                }
                configFree(byId);
            }
        }
    }

    // Get game size if not already set (deferred off the scroll path; see sbConfigStatSizeEnabled). A .VCD (PS1) has
    // no meaningful ISO size and its file lives in POPS/, not CD/DVD/, so statting the CD/DVD path always
    // misses, leaves sizeMB at 0, never caches, and re-probes the shared MMCE bus on every info entry (#120).
    // Hard-stop it by EXTENSION here (not mutable view state) so a .VCD can never reach the ISO stat path,
    // even for stale/invalid row state (game->sizeMB stays 0 -> "0 MiB" is still written below).
    // Folder browsing: prepend the current subpath so the stat resolves a game that lives inside a
    // subfolder. sbBrowseSub is "" at the device root, collapsing subseg away. Without this a
    // folder-nav game stats a path that does not exist and silently reports 0 MiB.
    char subseg[FOLDER_SUB_MAX + 2];
    if (sbBrowseSub[0] != '\0')
        snprintf(subseg, sizeof(subseg), "%s%s", sbBrowseSub, sep);
    else
        subseg[0] = '\0';

    if (gSupportBase.configStatSizeEnabled() && !isPs1 && game->sizeMB == 0) {
        char gamepath[256];

        if (game->format == GAME_FORMAT_ISO) {
            snprintf(gamepath, sizeof(gamepath), "%s%s%s%s%s%s%s", prefix, sep, game->media == SCECdPS2CD ? "CD" : "DVD", sep, subseg, game->name, game->extension);

            game->sizeMB = sbFileSizeMB(gamepath);
        } else if (game->format == GAME_FORMAT_OLD_ISO) {
            snprintf(gamepath, sizeof(gamepath), "%s%s%s%s%s%s.%s%s", prefix, sep, game->media == SCECdPS2CD ? "CD" : "DVD", sep, subseg, game->startup, game->name, game->extension);

            game->sizeMB = sbFileSizeMB(gamepath);
        } else if (game->format == GAME_FORMAT_USBLD) {
            // Calculate total size for multi-part USBLD games
            int part;
            unsigned int name_checksum = USBA_crc32(game->name);

            for (part = 0; part < game->parts; part++) {
                snprintf(gamepath, sizeof(gamepath), "%sul.%08X.%s.%02x", prefix, name_checksum, game->startup, part);
                if (stat(gamepath, &st) == 0)
                    game->sizeMB += (st.st_size >> 20);
            }
        }
    }

    configSetStr(config, CONFIG_ITEM_NAME, game->name);
    configSetInt(config, CONFIG_ITEM_SIZE, game->sizeMB);

    if (game->format != GAME_FORMAT_USBLD) {
        if (!strcmp(game->extension, ".iso"))
            configSetStr(config, CONFIG_ITEM_FORMAT, "ISO");
        else if (!strcmp(game->extension, ".zso"))
            configSetStr(config, CONFIG_ITEM_FORMAT, "ZSO");
        else if (isVcd) // a UDPFS POPS/*.cue is listed as a VCD row: badge the file it is
            configSetStr(config, CONFIG_ITEM_FORMAT, game->media == CUE_IMAGE_CUE ? "CUE" : "VCD");
        else if (cueImageFormat(game) != NULL)
            configSetStr(config, CONFIG_ITEM_FORMAT, cueImageFormat(game)); // Ember: the image it boots, not "ELF"
    } else if (game->format == GAME_FORMAT_USBLD)
        configSetStr(config, CONFIG_ITEM_FORMAT, "UL");

    // #System/#Media/#DiscType badges: a PS1 (POPSTARTER/.VCD) disc is always a CD; PS2 uses
    // game->media. A folder row is not a disc -- leave the disc attributes unset so no disc badge
    // renders on it. This call SUPERSEDES the bare CONFIG_ITEM_MEDIA write that used to live here:
    // sbSetDiscAttributes stamps #Media itself, plus the #System and #DiscType axes that the bare
    // write never set. Without it, sbSetDiscAttributes had exactly ONE caller (hddsupport.c), so
    // the #System glyph was blank on USB, iLink, MX4SIO, BDM-HDD, SMB, UDPFS and FAV -- every
    // library except APA-HDD -- while the adjacent #Media badge drew fine, leaving a visible hole
    // in the shipped Coverflow theme.
    if (game->format != GAME_FORMAT_FOLDER) {
        sbSetDiscAttributes(config, isPs1, isPs1 || game->media == SCECdPS2CD);
    }

    // #Startup is the GAME ID a theme displays. A PS2 game has a real disc id in game->startup; a
    // VCD had nothing, so it stamped the whole FILENAME and themes rendered that -- long titles then
    // overflowed into the cover art (#380). Prefer the PS1 disc id parsed out of the name.
    //
    // vcdExtractGameId is PURE STRING PARSING -- no file IO -- so this is free on the config path.
    // The richer retrogemGetVcdGameID() (which reads SYSTEM.CNF from inside the image) is NOT used
    // here on purpose: it opens and reads the .VCD, and this runs per selection. That resolver stays
    // where it is, on the launch path.
    //
    // DISPLAY ONLY. The per-game CONFIG KEY above deliberately still uses cfgKey (the filename for a
    // VCD): the id is absent whenever the file is not named AAAA_NNN.NN*, so keying configs by it
    // would silently split one game's settings across two files as soon as extraction failed.
    // Identity and display are separate concerns; only display changes here.
    if (isVcd) {
        char vcdId[VCD_ID_MAX];
        // Config population is navigation metadata and must never inspect the disc image. Use the
        // free filename parse only; the optional deep resolver is owned solely by an ItemText theme
        // demand and updates its display memo asynchronously. Identity remains the VCD filename.
        configSetStr(config, CONFIG_ITEM_STARTUP,
                     vcdExtractGameId(game->name, vcdId, sizeof(vcdId)) ? vcdId : game->name);
    } else {
        configSetStr(config, CONFIG_ITEM_STARTUP, game->startup);
    }

    return config;
}

// Names already at the device root, read with one listing, so only missing folders are created: each
// mkdir is a network round trip on UDPFS/SMB, and on a case-sensitive server a fixed "THM" beside the
// user's "thm" would be a second, empty folder. NULL when the root cannot be listed: then every folder
// is created as before, each mkdir failing harmlessly where one exists.
static char *sbListRootNames(const char *path)
{
    DIR *d = path != NULL ? opendir(path) : NULL;
    if (d == NULL)
        return NULL;
    size_t used = 0, cap = 256;
    char *names = (char *)malloc(cap);
    struct dirent *de;
    while (names != NULL && (de = readdir(d)) != NULL) {
        size_t len = strlen(de->d_name) + 1;
        if (used + len + 1 > cap) {
            char *grown = (char *)realloc(names, cap * 2 + len);
            if (grown == NULL) {
                free(names);
                names = NULL;
                break;
            }
            names = grown;
            cap = cap * 2 + len;
        }
        memcpy(names + used, de->d_name, len);
        used += len;
    }
    closedir(d);
    if (names != NULL)
        names[used] = '\0'; // list ends with an empty name
    return names;
}

static int sbRootHas(const char *names, const char *folder)
{
    for (const char *n = names; n != NULL && *n != '\0'; n += strlen(n) + 1)
        if (strcasecmp(n, folder) == 0)
            return 1;
    return 0;
}

static void sbCreateFoldersFromList(const char *path, const char **folders, const char *existing)
{
    int i;
    char fullpath[256];
    size_t len = path ? strlen(path) : 0;
    char sep = '/';

    if (len > 0 && (path[len - 1] == '/' || path[len - 1] == '\\')) {
        sep = '\0';
    } else if (path != NULL && strncmp(path, "smb", 3) == 0) {
        sep = '\\';
    }

    for (i = 0; folders[i] != NULL; i++) {
        if (sbRootHas(existing, folders[i]))
            continue;
        if (sep != '\0')
            snprintf(fullpath, sizeof(fullpath), "%s%c%s", path, sep, folders[i]);
        else
            snprintf(fullpath, sizeof(fullpath), "%s%s", path, folders[i]);
        mkdir(fullpath, 0777);
    }
}

void sbMakeDirTree(const char *path)
{
    char temp[256];
    size_t len = path ? strlen(path) : 0;
    if (len == 0 || len >= sizeof(temp))
        return;

    memcpy(temp, path, len + 1);

    while (len > 0 && (temp[len - 1] == '/' || temp[len - 1] == '\\')) {
        temp[--len] = '\0';
    }

    char *colon = strchr(temp, ':');
    char *p = colon ? colon + 1 : temp;
    while (*p == '/' || *p == '\\')
        p++;

    for (; *p != '\0'; p++) {
        if (*p == '/' || *p == '\\') {
            char sep = *p;
            *p = '\0';
            mkdir(temp, 0777);
            *p = sep;
        }
    }
    mkdir(temp, 0777);
}

void sbCreateFolders(const char *path, int createDiscImgFolders)
{
    const char *basicFolders[] = {"CFG", "THM", "LNG", "ART", "VMC", "CHT", "APPS", "POPS",
#ifdef RETROACHIEVEMENTS
                                  // RA watch lists, one <startup>.wl per tracked game. Sits at the
                                  // root of each activated device exactly like CHT/, per the
                                  // folders-vs-settings rule: library folders go to the device
                                  // root, never to the memory card and never to the CWD.
                                  "RA",
#endif
                                  NULL};
    const char *discImgFolders[] = {"CD", "DVD", NULL};

    sbMakeDirTree(path);
    char *existing = sbListRootNames(path);
    sbCreateFoldersFromList(path, basicFolders, existing);

    if (createDiscImgFolders)
        sbCreateFoldersFromList(path, discImgFolders, existing);
    free(existing);
}

/*
  Offer the user a way OUT of the launch when cheats did not load (#265).

  THE UNWIND IS THE WHOLE POINT OF THIS HELPER. Every leg reaches the cheat check AFTER
  sbPrepare(), which finds its patch zone by SEARCHING THE IRX IMAGE for the sample pattern in
  cdvdman_settings_common_sample. Returning to the menu without restoring that pattern would leave
  the zone unrecognisable, and the NEXT launch's sbPrepare would fail to locate it -- so a single
  cancel would break every subsequent launch until reboot. Doing it here rather than in the call
  sites means no leg can forget.

  pCommon must be the settings' common block. NOTE it is NOT always &settings->common: in
  ethsupport, hddsupport and udpfssupport the cheat check runs BEFORE `settings` is assigned, so
  those legs pass the same expression sbPrepare's index yields, ((u8 *)irx + index).

  NOTE(rebuild): the fork appends its multi-location cheat search log to the not-found text; that
  refinement returns with the fork's search-everywhere sbLoadCheats.

  Returns 1 to continue the launch, 0 if the user cancelled (caller must return immediately).
*/
#define CHT_TAR_MEMBER_MAX (1024 * 1024)

/*
  Cheat search log (#265): the locations sbLoadCheats actually probed this run, appended to the
  "no cheats found" text so the user is told exactly where OPL looked. Paths are not translatable
  text, so this is appended to the localized string rather than needing a new .lng label.
*/
static char cheatSearchLog[512];

static void sbCheatLogAppend(const char *what)
{
    size_t used = strlen(cheatSearchLog);

    if (used + 2 >= sizeof(cheatSearchLog))
        return; // full: drop rather than truncate mid-path, which would mislead

    snprintf(cheatSearchLog + used, sizeof(cheatSearchLog) - used, "%s%s", used ? "\n" : "", what);
}

static const char *sbGetCheatSearchLog(void)
{
    return cheatSearchLog;
}

/*
  Build the "no cheats found" text with the locations actually probed appended (#265). Returns a
  static buffer, valid until the next call. If the log is somehow empty the localized string is
  returned unchanged, so this can never render a bare header with nothing under it.
*/
static const char *sbCheatsNotFoundText(void)
{
    static char msg[640];
    const char *log = sbGetCheatSearchLog();

    if (log == NULL || log[0] == 0)
        return _l(_STR_NO_CHEATS_FOUND);

    snprintf(msg, sizeof(msg), "%s\n\n%s", _l(_STR_NO_CHEATS_FOUND), log);

    return msg;
}

int sbCheatsMissingContinue(void *pCommon, int cheatResult)
{
    const char *text = (cheatResult == -ENOENT) ? sbCheatsNotFoundText() : _l(_STR_ERR_CHEATS_LOAD_FAILED);

    // Autolaunch has no user at the pad; never block an unattended boot on a prompt.
    if ((gAutoLaunchGame != NULL) || (gAutoLaunchBDMGame != NULL)) {
        LOG("Cheats error (autolaunch: continuing)\n");
        return 1;
    }

    // Cheats switched on for ALL games (the global default, no per-game $CheatsSource): most titles
    // have no .cht at all, so a missing file is the expected case there, not something to stop
    // every such launch for. Only a per-game enable -- the user asked for cheats on THIS title --
    // or a file that exists but will not load still asks.
    if (cheatResult == -ENOENT && GetCheatsFromGlobalDefault()) {
        LOG("Cheats: no cheat file for this title (cheats on for all games) -- continuing\n");
        return 1;
    }

    // guiMsgBox returns 1 for accept (gSelectButton) and 0 for the other button -- it returns its
    // internal terminate code minus one. Testing for 2 here made "continue without cheats" cancel the
    // launch too, so a title with cheats enabled but no .cht file could never start from the menu.
    // addAccept draws both icons.
    if (host::ui().msgBox(text, 1, NULL))
        return 1;

    // NULL from the lean Neutrino legs, which prepare nothing.
    if (pCommon != NULL)
        sbUnprepare(pCommon);
    LOG("Cheats error: user cancelled the launch\n");

    return 0;
}

// Load a prebuilt PS2RD cheat image from <path>IMG/<file>.img, gated by the per-game $EnableImage.
// Mirrors sbLoadCheats; uses a 256-byte path (NOT wOPL's 64, which truncates BDM prefixes). 0 ok, -1 fail.
int sbLoadImage(const char *path, const char *file)
{
    char imgfile[256];

    if (!GetImageEnabled())
        return 0;

    snprintf(imgfile, sizeof(imgfile), "%sIMG/%s.img", path, file);
    LOG("Loading Cheat Image %s\n", imgfile);
    if (LoadImage(imgfile) < 0) {
        LOG("Error: failed to load cheat image\n");
        return -1;
    }
    LOG("Cheat image found\n");
    return 0;
}

// Stamp the console/media identity attributes every game config carries. #System is the console
// axis a theme maps to a PS1/PS2 glyph; #Media stays the disc axis; #DiscType is the combined
// console+media token so one AttributeImage glyph can distinguish PS1-CD from PS2-CD (issue #49).
void sbSetDiscAttributes(config_set_t *config, int isPS1, int isCD)
{
    configSetStr(config, CONFIG_ITEM_SYSTEM, isPS1 ? "PS1" : "PS2");
    configSetStr(config, CONFIG_ITEM_MEDIA, isCD ? "CD" : "DVD");
    configSetStr(config, CONFIG_ITEM_DISCTYPE, isPS1 ? "PS1CD" : (isCD ? "PS2CD" : "PS2DVD"));
}

// Select mode (cheatMode 1): the game's remembered picks first (upstream #1748), then the picker --
// except on an autolaunch, which has no one at the pad and runs the remembered picks as they are.
static void sbCheatsSelect(int cheatMode, config_set_t *configSet)
{
    if (cheatMode != 1)
        return;
    cheatConfigLoadSelections(configSet);
    if ((gAutoLaunchGame == NULL) && (gAutoLaunchBDMGame == NULL))
        host::ui().manageCheats(configSet);
}

int sbLoadCheats(const char *path, const char *file, config_set_t *configSet)
{
    // 256, not 64: the path prefix here is a full device root (e.g. "mass0:/" plus an OPL data
    // folder), and a 64-byte buffer silently TRUNCATED the "<path>CHT/<file>.cht" it builds -- so
    // cheats simply never loaded on longer BDM paths, with no diagnostic. Matches the fork.
    char cheatfile[256];
    int cheatMode = 0;
    // Set when a cheat source EXISTS but would not load: that is a load failure the user must be told
    // about, never "no cheats found" -- even when a later candidate (the other spelling) is absent.
    int foundBroken = 0;

    cheatSearchLog[0] = 0;

    if (GetCheatsEnabled()) {
        /*
          Try lowercase then UPPERCASE (#265). PFS (HDD) is case-sensitive and the BDM FAT drivers do
          not fold case on lookup either, so a file saved as "<ID>.CHT" -- which is what several
          published cheat packs ship -- was simply invisible. Both spellings go into the search log so
          the user is told exactly what was looked for.
        */
        static const char *chtExt[] = {"cht", "CHT"};
        unsigned int ext;

        cheatMode = -1;

        for (ext = 0; ext < sizeof(chtExt) / sizeof(chtExt[0]); ext++) {
            snprintf(cheatfile, sizeof(cheatfile), "%sCHT/%s.%s", path, file, chtExt[ext]);
            LOG("Loading Cheat File %s\n", cheatfile);
            sbCheatLogAppend(cheatfile);

            if ((cheatMode = load_cheats(cheatfile)) >= 0) {
                LOG("Cheats found\n");
                sbCheatsSelect(cheatMode, configSet);
                return cheatMode;
            }

            // Distinguish absent from unreadable PER CANDIDATE. Probing only the last spelling tried
            // called an existing-but-broken "<ID>.cht" absent whenever "<ID>.CHT" was missing.
            errno = 0;
            int probe = open(cheatfile, O_RDONLY);
            if (probe >= 0) {
                close(probe);
                foundBroken = 1;
            } else if (errno == EACCES || errno == EBUSY) {
                // The driver found the file and refused it (SMB: access denied, or held by a dead
                // session). NOT EIO: SMB answers a MISSING file with -EIO (smbman-ra smb.c, the
                // default arm after STATUS_OBJECT_NAME_NOT_FOUND), so counting EIO would prompt on
                // every cheats-for-all-games launch from a share.
                foundBroken = 1;
            }
        }

        // CHT/cht.tar -- a flat ustar of <startup>.cht members at a device root -- comes AFTER the
        // game's own loose CHT/<startup>.cht, cross-device (the tar engine's own device order). The
        // kits ship a cht.tar, so a user's own .cht must win over the shipped pack, never be shadowed.
        char member[64];
        if (snprintf(member, sizeof(member), "%s.cht", file) < (int)sizeof(member)) {
            const TarEntryBase *entry = tarFind(TAR_KIND_CHT, member);
            sbCheatLogAppend("CHT/cht.tar");
            /*
              Retry the member in UPPERCASE (#265). tarFind matches the archived name byte-for-byte,
              so a pack built with "<ID>.CHT" members missed entirely. Only the EXTENSION is
              re-cased -- the startup id is already canonical uppercase (SLUS_123.45).
            */
            if (entry == NULL && snprintf(member, sizeof(member), "%s.CHT", file) < (int)sizeof(member))
                entry = tarFind(TAR_KIND_CHT, member);
            // A member that is there but empty or over the cap is a source that will not load, not "no
            // cheats".
            if (entry != NULL) {
                if (entry->rawSize > 0 && entry->rawSize <= CHT_TAR_MEMBER_MAX) {
                    // rawSize+1: tar members carry no NUL and the parser needs a terminator.
                    char *tarBuf = (char *)malloc(entry->rawSize + 1);
                    if (tarBuf != NULL) {
                        if (tarRead(TAR_KIND_CHT, entry, tarBuf, entry->rawSize) == entry->rawSize) {
                            tarBuf[entry->rawSize] = '\0';
                            cheatMode = load_cheats_buf(tarBuf);
                        } else
                            cheatMode = -1;
                        free(tarBuf);
                        if (cheatMode >= 0) {
                            LOG("Cheats found in CHT/cht.tar (%s)\n", tarGetDevicePrefix(TAR_KIND_CHT));
                            sbCheatsSelect(cheatMode, configSet);
                            return cheatMode;
                        }
                    }
                }
                LOG("Error: cht.tar member is empty, too large or failed to load\n");
                foundBroken = 1;
            }
        }

        // Absent everywhere -> "No cheats found" (which cheats-on-for-all-games skips); anything
        // that existed and failed -> the "failed to load cheats" message, never -ENOENT.
        if (!foundBroken)
            cheatMode = -ENOENT;
        else if (cheatMode == -ENOENT)
            cheatMode = -EIO;
        LOG("Error: failed to load cheats\n");
    }

    return cheatMode;
}

int sbNeutrinoHandCheats(const char *startup, const char *neutrinoPath, const char *extraArgs)
{
    const u32 *list;
    int pairs;

    if (!GetCheatsEnabled() || startup == NULL)
        return sysNeutrinoHandCheats(NULL, neutrinoPath, extraArgs, NULL, 0); // clears the last hand-over
    set_cheats_list();
    list = GetCheatsList();
    for (pairs = 0; pairs < MAX_CHEATLIST / 2 && list[pairs * 2] != 0; pairs++)
        ;
    if (pairs == 0)
        LOG("[NEUTRINO] cheats on, but none enabled for %s -- nothing to hand over\n", startup);
    return sysNeutrinoHandCheats(startup, neutrinoPath, extraArgs, list, pairs);
}

int sbNeutrinoLoadCheats(const char *prefix, const char *startup, config_set_t *configSet, const char *neutrinoPath, const char *extraArgs)
{
    int result;

    InitCheatsConfig(configSet);
    // No data home mounted (an APA disk without its OPL partition): there is no CHT/ folder to read,
    // so launch without cheats, as the native HDD leg does. The NULL startup still clears the last
    // launch's hand-over, so its file cannot ride along on this one.
    if (prefix == NULL)
        return sbNeutrinoHandCheats(NULL, neutrinoPath, extraArgs);
    if (GetCheatsEnabled() && (result = sbLoadCheats(prefix, startup, configSet)) < 0 && !sbCheatsMissingContinue(NULL, result))
        return -1;
    return sbNeutrinoHandCheats(startup, neutrinoPath, extraArgs);
}

#ifdef RETROACHIEVEMENTS
#define RA_ORBIT_SNAPSHOT_MAX 1216 // NULD's one-packet snapshot (release.json snapshot_bytes_max)

void sbNeutrinoPrepareRA(const char *prefix, const char *startup, const char *driver, const char *neutrinoPath, const char *extraArgs)
{
    unsigned char ip[4], mask[4], gateway[4], peer[4];
    int networkGame;

    sysNeutrinoHandRA(NULL, NULL, NULL, 0, 0, NULL, NULL, NULL, 0);
    // Both modes: Caduceus's engine receives the same wire protocol as the xeRAbora PC.
    if (!gRATelemetry || (gRAMode != RA_MODE_XERABORA && gRAMode != RA_MODE_CADUCEUS) || prefix == NULL ||
        startup == NULL || driver == NULL || neutrinoPath == NULL)
        return;
    // No saved watch list: nothing to track, so launch quietly before any runtime check could warn.
    if (sbReadWatchList(prefix, startup) <= 0)
        return;
    // NULD parity (launcher.c ra_game_ok): achievements through Neutrino never run for HD Loader games.
    if (!strcmp(driver, "apa")) {
        LOG("[RA] HD Loader game %s: Neutrino launch stays untracked (NULD parity)\n", startup);
        host::ui().warningId(_STR_RA_NEUTRINO_HDL_UNTRACKED, 6);
        return;
    }
    // raagent sends each snapshot in ONE packet and skips anything larger. It reads the direct entries
    // only and ignores a pointer-chain tail (xeRAbora PROTOCOL.md), so chain-based achievements do not
    // track; the hand-over below carries the direct entries.
    if (!sysNeutrinoRARuntime(neutrinoPath, extraArgs) || GetWatchBytes() > RA_ORBIT_SNAPSHOT_MAX)
        goto untracked;
    networkGame = !strcmp(driver, "udpfs") || !strcmp(driver, "udp") || !strcmp(driver, "udpbd") || !strcmp(driver, "udpfsbd");
    if (networkGame) {
        // The game's transport brings the adapter up with the static address; DHCP has none to hand over.
        if (ps2_ip_use_dhcp)
            goto untracked;
        for (int i = 0; i < 4; i++)
            ip[i] = ps2_ip[i];
    } else {
        // A resident UDP transport owns the NIC: raLaunchNetworkUp would drop the list without a word.
        if (raNetNicBusy())
            goto untracked;
        // Raises the network and, for Caduceus, rechecks the session; when it clears the list it has
        // already said why.
        raLaunchNetworkUp();
        if (GetWatchCount() <= 0)
            return;
        if (ethGetNetConfig(ip, mask, gateway) < 0)
            goto untracked;
    }
    if (!(ip[0] | ip[1] | ip[2] | ip[3]))
        goto untracked;
    if (gRAHostIp[0] | gRAHostIp[1] | gRAHostIp[2] | gRAHostIp[3]) {
        for (int i = 0; i < 4; i++)
            peer[i] = gRAHostIp[i];
    } else {
        unsigned int verified = raNetPeerIP();
        if (verified == 0) {
            // No support check or link test this boot (always so on Auto Loading): find the PC the
            // way the link test does, rather than launching untracked.
            char line1[96], line2[96];
            raNetQuickFirstContact(1); // the game is waiting: an absent PC costs 1.5 s, not 3
            raNetTestLink(line1, sizeof(line1), line2, sizeof(line2));
            raNetQuickFirstContact(0);
            verified = raNetPeerIP();
        }
        memcpy(peer, &verified, sizeof(peer)); // network byte order
    }
    if (!(peer[0] | peer[1] | peer[2] | peer[3]) || peer[0] >= 224 || peer[0] == 127)
        goto untracked;
    {
        struct ra_watch_file header = {RA_WATCH_MAGIC, RA_WATCH_VERSION, (unsigned int)GetWatchCount(), (unsigned int)GetWatchBytes()};
        int size = (int)sizeof(header) + (int)header.count * (int)sizeof(unsigned int);
        unsigned char *file = static_cast<unsigned char *>(malloc(size));
        if (file == NULL)
            goto untracked;
        memcpy(file, &header, sizeof(header));
        memcpy(file + sizeof(header), GetWatchList(), size - sizeof(header));
        sysNeutrinoSetRANetDown(ethDeinitModules); // the platform layer cannot name the network stack itself
        int result = sysNeutrinoHandRA(startup, neutrinoPath, extraArgs, networkGame, !strcmp(driver, "ata"), ip, peer, file, size);
        free(file);
        if (result == 0)
            return;
    }
untracked:
    LOG("[RA] ORBIT Neutrino handoff unavailable for %s; launch remains untracked\n", startup);
    host::ui().warningId(_STR_RA_NEUTRINO_UNTRACKED, 6);
}
#endif

// Δ1 (NHDDL-parity): a resolved neutrino.elf is only USABLE if its install is complete. Neutrino
// chdir()s to the elf's dir (our -cwd) then opens config/system.toml; if absent it falls back to a
// FLAT "system.toml" (SAS layout); if NEITHER loads it returns -1 = black screen post-teardown
// (neutrino ee/loader/src/main.c:486-505). Mirror that EXACT detection so we never reject a valid
// install: accept the elf only when config/system.toml OR flat system.toml sits beside it. A stale
// folder (elf only, no config) is skipped so probing continues to a good install instead of
// shadowing it. Uses its own buffer so the caller's returned path is untouched.
static const char *sbLastPathSeparator(const char *path)
{
    const char *slash;
    const char *backslash;

    if (path == NULL)
        return NULL;
    slash = strrchr(path, '/');
    backslash = strrchr(path, '\\');
    if (backslash != NULL && (slash == NULL || backslash > slash))
        return backslash;
    return slash;
}

static int sbNeutrinoInstallComplete(const char *elfPath)
{
    if (elfPath == NULL)
        return 0;
    const char *slash = sbLastPathSeparator(elfPath);
    char probe[320]; // longest caller path (~160) + "/config/system.toml" with headroom -- a TRUNCATED
                     // probe would miss a real toml and reject a VALID install (PR #81 review)
    int dirLen;
    char sep;

    if (slash == NULL) // no directory component -- can't derive cwd; don't reject (custom path edge)
        return 1;
    dirLen = (int)(slash - elfPath);
    sep = *slash;

    snprintf(probe, sizeof(probe), "%.*s%cconfig%csystem.toml", dirLen, elfPath, sep, sep);
    if (sbFileExists(probe))
        return 1;
    snprintf(probe, sizeof(probe), "%.*s%csystem.toml", dirLen, elfPath, sep);
    return sbFileExists(probe);
}

// Δ5 (NHDDL-parity visibility): a stale/old neutrino folder winning silently was undiagnosable.
// LOG the resolved pick + its version.txt (if present, like NHDDL's splash) at the single return
// point. Returns the path unchanged so call sites read `return sbNeutrinoResolved(path)`.
static const char *sbNeutrinoResolved(const char *path)
{
    if (path == NULL)
        return NULL;
    const char *slash = sbLastPathSeparator(path);
    if (slash != NULL) {
        char vpath[320], ver[128]; // same headroom rationale as sbNeutrinoInstallComplete's probe
        int fd;
        snprintf(vpath, sizeof(vpath), "%.*s%cversion.txt", (int)(slash - path), path, *slash);
        fd = open(vpath, O_RDONLY, 0666);
        if (fd >= 0) {
            int n = read(fd, ver, sizeof(ver) - 1);
            close(fd);
            if (n > 0) {
                char *nl;
                ver[n] = '\0';
                nl = strpbrk(ver, "\r\n");
                if (nl != NULL)
                    *nl = '\0';
                LOG("[NEUTRINO] using %s (%s)\n", path, ver);
                return path;
            }
        }
    }
    LOG("[NEUTRINO] using %s\n", path);
    return path;
}

// Probe the ACTIVE game device for a co-located neutrino.elf: (A) the games-folder prefix, then
// (B) the bare device root. Returns the resolved path of the first COMPLETE install (Δ1), or NULL.
// Shared by the AUTO tier (one candidate among several) and the "Game's Device" pick (the ONLY
// candidate -- a NULL here is surfaced to the user, no MC fallback). activePrefix NULL/"" -> NULL
// (e.g. HDD passes NULL: raw APA is not POSIX-open()-reachable).
static const char *sbNeutrinoProbeGameDevice(const char *activePrefix)
{
    if (activePrefix == NULL || activePrefix[0] == '\0')
        return NULL;

    char devRoot[64]; // bare device-root token, e.g. "mass0:" (everything up to & incl. ':')
    const char *colon = strchr(activePrefix, ':');
    size_t rootLen = (colon != NULL) ? (size_t)(colon - activePrefix + 1) : 0;
    if (rootLen > 0 && rootLen < sizeof(devRoot)) {
        memcpy(devRoot, activePrefix, rootLen);
        devRoot[rootLen] = '\0';
    } else {
        devRoot[0] = '\0';
    }
    const char *bases[2] = {activePrefix, devRoot}; // (A) the games-folder prefix, (B) the device root
    static const char *forms[] = {
        "%sNEUTRINO/neutrino.elf",
        "%sneutrino/neutrino.elf",
        "%sNEUTRINO/NEUTRINO.ELF",
        "%sneutrino/NEUTRINO.ELF",
    };
    static char probe[160];
    for (int b = 0; b < 2; b++) {
        if (bases[b] == NULL || bases[b][0] == '\0')
            continue;
        if (b == 1 && !strcmp(bases[1], bases[0]))
            continue; // a prefix that IS the bare root (e.g. "pfs0:") -- do not probe it twice
        for (int i = 0; i < (int)(sizeof(forms) / sizeof(forms[0])); i++) {
            snprintf(probe, sizeof(probe), forms[i], bases[b]);
            // Δ1: a stale elf-only folder on the game device must NOT count as a valid install.
            if (sbFileExists(probe) && sbNeutrinoInstallComplete(probe))
                return sbNeutrinoResolved(probe);
        }
    }
    return NULL;
}

// The deinit exception mask an external-loader handoff needs for the device holding its ELF.
// sysLoadELFKeepIOP opens that ELF only AFTER OPL's teardown. UNMOUNT_EXCEPTION spares the owning
// mount, which is enough for ordinary filesystems. PFS also needs KEEP_PFS_FDS_EXCEPTION because
// hddCleanUp's PDIOC_CLOSEALL would invalidate the mount before the ELF open. That narrow flag is
// deliberately separate from KEEPIOP_EXCEPTION: Neutrino/POPSTARTER reset the IOP themselves after
// loading and should keep the normal pad teardown used on every non-PFS backend.
int sbLoaderDeinitException(const char *loaderPath)
{
    int exception = UNMOUNT_EXCEPTION;

    if (loaderPath != NULL && !strncasecmp(loaderPath, "pfs", 3)) {
        exception |= KEEP_PFS_FDS_EXCEPTION;
        // pfs1: is normally a transient HDD scratch mount and must not inherit the broad
        // UNMOUNT_EXCEPTION used by unrelated Apps/Ember handoffs. Preserve it only when the
        // resolved child ELF itself is explicitly on pfs1:.
        if (!strncasecmp(loaderPath, "pfs1:", 5))
            exception |= KEEP_PFS1_EXCEPTION;
    }
    return exception;
}

int sbNeutrinoDeinitException(const char *neutrinoPath)
{
    return sbLoaderDeinitException(neutrinoPath);
}

// ---- Neutrino launch-args parse / assemble (the "Launch Args" picker) ----------------
// naAppend joins a token onto out with a single separating space; naAppendKV joins "<key><val>".
static int naAppend(char *out, int outSize, const char *tok)
{
    size_t len = strlen(out), tokenLen = strlen(tok);
    int separator = len > 0;
    if (outSize <= 0 || len + separator + tokenLen >= (size_t)outSize)
        return 0;
    if (separator)
        out[len++] = ' ';
    memcpy(out + len, tok, tokenLen + 1);
    return 1;
}

static int naAppendKV(char *out, int outSize, const char *key, const char *val)
{
    char tmp[256];
    int len = snprintf(tmp, sizeof(tmp), "%s%s", key, val);
    return len >= 0 && len < (int)sizeof(tmp) && naAppend(out, outSize, tmp);
}

static int sbFileExists(const char *path)
{
    if (path == NULL)
        return 0;
    int fd = open(path, O_RDONLY, 0666);
    if (fd < 0)
        return 0;
    close(fd);
    return 1;
}


static int sbPathToken(const char *path, char *token, int tokenSize, const char **tail)
{
    const char *colon;
    int n;

    if (path == NULL || token == NULL || tokenSize <= 1)
        return 0;
    colon = strchr(path, ':');
    if (colon == NULL)
        return 0;
    n = (int)(colon - path);
    if (n <= 0 || n >= tokenSize)
        return 0;
    for (int i = 0; i < n; i++) {
        char c = path[i];
        token[i] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
    }
    token[n] = '\0';
    if (tail != NULL)
        *tail = colon + 1;
    return 1;
}

static int sbTokenStemIs(const char *token, const char *stem)
{
    int i = 0;

    while (token[i] != '\0' && stem[i] != '\0' && token[i] == stem[i])
        i++;
    if (stem[i] != '\0')
        return 0;
    if (token[i] == '\0')
        return 1;
    if (token[i] == '?' && token[i + 1] == '\0')
        return 1;
    while (token[i] >= '0' && token[i] <= '9')
        i++;
    return token[i] == '\0';
}

static int sbJoinDeviceTail(char *out, int outSize, const char *root, const char *tail)
{
    int n;
    int rootSlash;
    int tailSlash;

    if (out == NULL || outSize <= 0 || root == NULL)
        return 0;
    if (tail == NULL)
        tail = "";

    rootSlash = root[0] != '\0' && (root[strlen(root) - 1] == '/' || root[strlen(root) - 1] == '\\');
    tailSlash = tail[0] == '/' || tail[0] == '\\';

    if (rootSlash && tailSlash)
        tail++;
    else if (!rootSlash && !tailSlash && tail[0] != '\0')
        return snprintf(out, outSize, "%s/%s", root, tail) < outSize;

    n = snprintf(out, outSize, "%s%s", root, tail);
    return n >= 0 && n < outSize;
}

// How long a typed custom ELF path waits for a JUST-LOADED transport's device to mount. The BDMA
// equip's source wait, with the bootstrap resolver's extra spin-up room for ATA. Only paid when no
// device of the family was mounted at all; this runs before the launch draws "Please wait".
constexpr int SB_CUSTOM_BDM_WAIT_MS = 2000;
constexpr int SB_CUSTOM_ATA_WAIT_MS = 5000;

// BDM family named by a typed alias, or BDM_TYPE_UNKNOWN. Spellings follow the drivers' own names
// (bdmDetermineDeviceType): the iLink driver registers as "sd", MX4SIO as "sdc" or "mx4sio".
static int sbAliasBdmType(const char *token)
{
    if (sbTokenStemIs(token, "usb"))
        return BDM_TYPE_USB;
    if (sbTokenStemIs(token, "ata"))
        return BDM_TYPE_ATA;
    if (sbTokenStemIs(token, "ilink") || sbTokenStemIs(token, "sd"))
        return BDM_TYPE_ILINK;
    if (sbTokenStemIs(token, "mx4sio") || sbTokenStemIs(token, "mx4") || sbTokenStemIs(token, "sdc") ||
        !strcmp(token, "massx"))
        return BDM_TYPE_SDC;
    return BDM_TYPE_UNKNOWN;
}

// Probe massN:<tail> on every mounted slot of one BDM family (BDM_TYPE_UNKNOWN = every slot), in
// slot order: a family can hold several devices and the file may sit on any of them.
static int sbProbeBdmSlots(int bdmType, const char *tail, char *out, int outSize)
{
    int slots[MAX_BDM_DEVICES];
    int n = 0;

    if (bdmType == BDM_TYPE_UNKNOWN) {
        for (int i = 0; i < MAX_BDM_DEVICES; i++)
            slots[n++] = i;
    } else {
        n = bdmGetDeviceSlotsByType(bdmType, slots, MAX_BDM_DEVICES);
    }

    for (int i = 0; i < n; i++) {
        char root[12];
        snprintf(root, sizeof(root), "mass%d:", slots[i]);
        if (sbJoinDeviceTail(out, outSize, root, tail) && sbFileExists(out))
            return 1;
    }
    out[0] = '\0';
    return 0;
}

// Resolve aliases by SEMANTIC backend, not by their spelling. In particular massN: is a mounted
// BDM slot whose driver may be USB, MX4SIO, iLink, ATA or a network block transport; typed aliases
// are therefore normalized to the live massN: namespace only after the driver stack is resident.
int sbResolveCustomLoaderPath(const char *requested, char *out, int outSize)
{
    char token[24];
    const char *tail = NULL;

    if (out == NULL || outSize <= 0)
        return 0;
    out[0] = '\0';
    if (requested == NULL || requested[0] == '\0')
        return 0;

    // HTTP is a streaming backend, not an ioman filesystem. There is no path sysLoadELFKeepIOP can
    // open directly, so never pretend a URL is a loader filesystem; the caller falls through.
    if (!strncasecmp(requested, "http://", 7) || !strncasecmp(requested, "https://", 8)) {
        LOG("[CORE PATH] HTTP URL cannot host a directly-opened ELF: %s\n", requested);
        return 0;
    }

    if (!sbPathToken(requested, token, sizeof(token), &tail)) {
        if (sbFileExists(requested)) {
            snprintf(out, outSize, "%s", requested);
            return 1;
        }
        return 0;
    }

    // Memory-card aliases: mc:, mc?: -> both slots; an explicit mc0:/mc1: remains exact.
    if (sbTokenStemIs(token, "mc")) {
        int explicitSlot = -1;
        // mc: / mc?: mean "try both". A numeric spelling is exact; never reinterpret mc2:/mc10:
        // as a request for slots 0/1.
        if (token[2] != '\0' && token[2] != '?') {
            if ((token[2] < '0' || token[2] > '1') || token[3] != '\0')
                return 0;
            explicitSlot = token[2] - '0';
        }
        for (int slot = 0; slot < 2; slot++) {
            int use = explicitSlot >= 0 ? explicitSlot : slot;
            char root[8];
            snprintf(root, sizeof(root), "mc%d:", use);
            if (sbJoinDeviceTail(out, outSize, root, tail) && sbFileExists(out))
                return 1;
            if (explicitSlot >= 0)
                break;
        }
        out[0] = '\0';
        return 0;
    }

    // MMCE aliases work even with the games page disabled. Unitless mmce: tries both physical slots.
    if (sbTokenStemIs(token, "mmce")) {
        int explicitSlot = -1;
        // As with mcN:, an explicit MMCE slot is exact. Reject impossible numeric slots rather
        // than silently falling back to whichever card happens to be in slot 0/1.
        if (token[4] != '\0' && token[4] != '?') {
            if ((token[4] < '0' || token[4] > '1') || token[5] != '\0')
                return 0;
            explicitSlot = token[4] - '0';
        }
        mmceLoadModules();
        for (int slot = 0; slot < 2; slot++) {
            int use = explicitSlot >= 0 ? explicitSlot : slot;
            char root[10];
            snprintf(root, sizeof(root), "mmce%d:", use);
            if (sbJoinDeviceTail(out, outSize, root, tail) && sbFileExists(out))
                return 1;
            if (explicitSlot >= 0)
                break;
        }
        out[0] = '\0';
        return 0;
    }

    // SMB is a real filesystem only after the configured share is open.
    if (LITE_HAS_TCPIP && sbTokenStemIs(token, "smb")) {
        char smbTail[320];

        // smb: and smb0: name the one configured share. Do not alias an explicit smb1:/etc.
        // back onto smb0:, because a full path with a unit number must remain truthful.
        if (strcmp(token, "smb") != 0 && strcmp(token, "smb0") != 0)
            return 0;

        // smbman paths throughout this tree use backslashes. Accept the user-facing smb:/...
        // spelling but canonicalize it before both the existence probe and the later handoff.
        snprintf(smbTail, sizeof(smbTail), "%s", tail != NULL ? tail : "");
        for (char *p = smbTail; *p != '\0'; p++) {
            if (*p == '/')
                *p = '\\';
        }

        if (ethEnsureSMBShareConnected() &&
            sbJoinDeviceTail(out, outSize, "smb0:", smbTail) && sbFileExists(out))
            return 1;
        out[0] = '\0';
        return 0;
    }

    // UDPFS directory mode is likewise an ioman filesystem; explicit use may arm it even when its
    // game page is disabled, provided another network stack has not already claimed SMAP.
    if (LITE_HAS_TCPIP && !strcmp(token, "udpfs")) {
        if (udpfsEnsureReady(3000) &&
            sbJoinDeviceTail(out, outSize, "udpfs:", tail) && sbFileExists(out))
            return 1;
        out[0] = '\0';
        return 0;
    }

    // UDPBD and UDPFS disk-image modes are BDM transports. Their user-facing aliases are converted
    // to the mounted massN: filesystem before the ELF is opened.
    if (LITE_HAS_TCPIP && (!strcmp(token, "udpbd") || !strcmp(token, "udpfsbd") || !strcmp(token, "udpfsd"))) {
        int protocol = !strcmp(token, "udpbd") ? NET_BOOT_UDPBD : NET_BOOT_UDPFS;
        char root[BDM_DEVICE_ROOT_MAX];
        if (bdmEnsureNetworkSourceModules(protocol, 3000) &&
            bdmGetDeviceRootByType(BDM_TYPE_UDPBD, root, sizeof(root)) &&
            sbJoinDeviceTail(out, outSize, root, tail) && sbFileExists(out))
            return 1;
        out[0] = '\0';
        return 0;
    }

    // APA/PFS custom paths address OPL's live data-home mount. A bare pfs: aliases pfs0:.
    if (sbTokenStemIs(token, "pfs")) {
        if (!hddModulesAreLoaded() && !hddLoadModulesReady()) {
            out[0] = '\0';
            return 0;
        }
        hddLoadSupportModules();
        if (gHDDPrefix == NULL) {
            out[0] = '\0';
            return 0;
        }
        if (!strcmp(token, "pfs") || !strcmp(token, "pfs?")) {
            if (sbJoinDeviceTail(out, outSize, "pfs0:", tail) && sbFileExists(out))
                return 1;
        } else {
            snprintf(out, outSize, "%s", requested);
            if (sbFileExists(out))
                return 1;
        }
        out[0] = '\0';
        return 0;
    }

    // hdd: / hdd0: identify the live APA HDD side, not an independently openable filesystem.
    // Translate them only onto the OPL data-home partition that hddsupport has ALREADY selected and
    // mounted on pfs0:. Never mount an arbitrary partition merely because a custom loader string
    // named it. A nonzero explicit HDD unit would otherwise silently read hdd0:, so fail it closed.
    if (sbTokenStemIs(token, "hdd")) {
        const char *rel = tail;

        if (strcmp(token, "hdd") != 0 && strcmp(token, "hdd?") != 0 && strcmp(token, "hdd0") != 0)
            return 0;
        if (!hddModulesAreLoaded() && !hddLoadModulesReady()) {
            out[0] = '\0';
            return 0;
        }
        hddLoadSupportModules();
        if (gHDDPrefix == NULL || rel == NULL) {
            out[0] = '\0';
            return 0;
        }

        while (*rel == '/' || *rel == '\\')
            rel++;

        // Explicit physical-home spellings are accepted only when they describe the partition that
        // is actually mounted. This preserves the old +OPL/__common forms without borrowing pfs1:.
        int liveHome = hddGetLiveOplHomeSelection();
        if (!strncasecmp(rel, "+OPL/", 5)) {
            if (liveHome != HDD_OPL_HOME_PLUS)
                return 0;
            rel += 5;
        } else if (!strncasecmp(rel, "__common/OPL/", 13)) {
            if (liveHome != HDD_OPL_HOME_COMMON)
                return 0;
            rel += 13;
        }

        // Normal hdd:/path means "path inside the live OPL data home".
        if (sbJoinDeviceTail(out, outSize, gHDDPrefix, rel) && sbFileExists(out))
            return 1;

        // Historical __common installs sometimes placed Neutrino/POPS at the partition root rather
        // than under OPL/. When the data-home prefix is a subdirectory, try that SAME mounted
        // partition's root too. This is still pfs0: -- no second partition is mounted or guessed.
        if (strcmp(gHDDPrefix, "pfs0:") != 0 &&
            sbJoinDeviceTail(out, outSize, "pfs0:", rel) && sbFileExists(out))
            return 1;

        out[0] = '\0';
        return 0;
    }

    // Internal ROM aliases. Unitless rom: means the normal rom0: device; an explicit romN:
    // remains exact instead of being silently rewritten to rom0:.
    if (sbTokenStemIs(token, "rom")) {
        if (!strcmp(token, "rom") || !strcmp(token, "rom?")) {
            if (sbJoinDeviceTail(out, outSize, "rom0:", tail) && sbFileExists(out))
                return 1;
        } else {
            snprintf(out, outSize, "%s", requested);
            if (sbFileExists(out))
                return 1;
        }
        out[0] = '\0';
        return 0;
    }

    // Local BDM. massN: names one live mount slot and stays literal: there is nothing to activate, and
    // slot numbers follow mount order, so an absent slot fails fast instead of starting the boot-dir
    // resolver's USB -> MX4SIO -> iLink+ATA ladder (~14 s, with every transport left resident). Bare
    // mass: searches whatever is mounted now. Neither loads anything.
    if (sbTokenStemIs(token, "mass")) {
        if (token[4] >= '0' && token[4] <= '9') {
            char root[sizeof(token) + 1];
            snprintf(root, sizeof(root), "%s:", token);
            if (sbJoinDeviceTail(out, outSize, root, tail) && sbFileExists(out))
                return 1;
            out[0] = '\0';
            return 0;
        }
        return sbProbeBdmSlots(BDM_TYPE_UNKNOWN, tail, out, outSize);
    }

    // A typed alias names a device family, learned from each mounted slot's driver rather than from
    // the spelling. Search the mounted devices of that family first. Only when none holds the file is
    // the one named transport brought up (its games page may be off) with a short, bounded wait for a
    // device; a device that is present but lacks the file costs no wait. No other family is touched.
    {
        int bdmType = sbAliasBdmType(token);
        if (bdmType != BDM_TYPE_UNKNOWN) {
            if (sbProbeBdmSlots(bdmType, tail, out, outSize))
                return 1;
            if (bdmEnsureTypedSource(bdmType, bdmType == BDM_TYPE_ATA ? SB_CUSTOM_ATA_WAIT_MS : SB_CUSTOM_BDM_WAIT_MS) &&
                sbProbeBdmSlots(bdmType, tail, out, outSize))
                return 1;
            out[0] = '\0';
            return 0;
        }
    }

    // host:, cdfs:, and any other already-registered filesystem stay literal.
    if (sbFileExists(requested)) {
        snprintf(out, outSize, "%s", requested);
        return 1;
    }
    return 0;
}

// Compatibility for an untouched legacy "HDD (APA)" picker migration. The old picker did not
// encode path case and historically accepted all four common folder/file case combinations on PFS.
// New custom full paths remain exact: this helper is reached only while the legacy APA marker is
// still present. HDD support owns the APA/PFS namespace and resolves each RELATIVE candidate only
// inside the already-selected live data-home mount.
static const char *sbResolveMigratedApaNeutrino(void)
{
    static const char *variants[] = {
        "neutrino/neutrino.elf",
        "NEUTRINO/neutrino.elf",
        "neutrino/NEUTRINO.ELF",
        "NEUTRINO/NEUTRINO.ELF",
    };
    // STATIC: sbNeutrinoResolved() hands back the pointer it is given, and the launch legs keep using
    // the result long after this frame is gone (preflight, argv, the handoff after deinit).
    static char resolved[320];

    // The marker only survives while gNeutrinoPath is the migrated hdd:/ alias, so the custom tier has
    // just tried to bring the HDD up and mount the data home. If that failed, do not load or mount
    // again once per case variant -- on a console without an HDD each attempt is a failed ATA load.
    if (!hddModulesAreLoaded() || gHDDPrefix == NULL)
        return NULL;

    for (int i = 0; i < (int)(sizeof(variants) / sizeof(variants[0])); i++) {
        if (hddResolveLiveOplDataPath(variants[i], resolved, sizeof(resolved)) &&
            sbNeutrinoInstallComplete(resolved))
            return sbNeutrinoResolved(resolved);
    }
    return NULL;
}

// The memory-card install spots: every folder/file case combination on mc0 and mc1. mcman compares
// entry names case-sensitively, so each spelling really is a different file.
static const char *sbProbeNeutrinoMc(void)
{
    static const char *candidates[] = {
        NEUTRINO_PATH,
        NEUTRINO_ALT_PATH,
        "mc0:/neutrino/neutrino.elf",
        "mc1:/neutrino/neutrino.elf",
        "mc0:/neutrino/NEUTRINO.ELF",
        "mc1:/neutrino/NEUTRINO.ELF",
        "mc0:NEUTRINO/NEUTRINO.ELF",
        "mc1:/NEUTRINO/NEUTRINO.ELF",
        "mc0:/APPS/neutrino/neutrino.elf", // NHDDL's first memory-card spot
        "mc1:/APPS/neutrino/neutrino.elf",
    };
    for (int i = 0; i < (int)(sizeof(candidates) / sizeof(candidates[0])); i++) {
        if (sbFileExists(candidates[i]) && sbNeutrinoInstallComplete(candidates[i]))
            return sbNeutrinoResolved(candidates[i]);
    }
    return NULL;
}

// An untouched migrated picker choice (the marker configReadNeutrinoGlobals keeps while the path is
// still NEUTRINO_MIGRATED_*_PATH). The exact custom tier has already tried the visible path; this
// repeats the old picker's case-tolerant probe of the same device, still ahead of the game device.
static const char *sbResolveMigratedNeutrino(void)
{
    if (gNeutrinoDevice == NEUTRINO_DEV_MC)
        return sbProbeNeutrinoMc();
    if (gNeutrinoDevice == NEUTRINO_DEV_APA_HDD)
        return sbResolveMigratedApaNeutrino();
    return NULL;
}

// Resolve the Neutrino core ELF: probe the install locations users actually use (folder-case
// and leading-slash variants on mc0/mc1) and return the first COMPLETE install (Δ1), or NULL.
// Centralised so the bdm + mmce launch paths stay in sync.
const char *sbResolveNeutrinoPath(const char *activePrefix)
{
    static char custom[320];

    // One deterministic policy for every launch:
    //   1) user-entered full path,
    //   2) the active game's device,
    //   3) mc0:/mc1:,
    //   4) any other mounted BDM device, then mmce0:/mmce1: (not for an MX4SIO game).
    // A Memory Card or HDD (APA) choice from the retired picker was migrated into gNeutrinoPath at
    // config load; while that path is untouched, tier 1 also repeats the old picker's case variants.
    if (gNeutrinoPath[0] != '\0' &&
        sbResolveCustomLoaderPath(gNeutrinoPath, custom, sizeof(custom)) &&
        sbNeutrinoInstallComplete(custom))
        return sbNeutrinoResolved(custom);

    {
        const char *migratedHit = sbResolveMigratedNeutrino();
        if (migratedHit != NULL)
            return migratedHit;
    }

    {
        const char *gameHit = sbNeutrinoProbeGameDevice(activePrefix);
        if (gameHit != NULL)
            return gameHit;
    }

    {
        const char *mcHit = sbProbeNeutrinoMc();
        if (mcHit != NULL)
            return mcHit;
    }

    // 4) Any other mounted BDM device, as NHDDL does (massX:/neutrino/neutrino.elf). Without it a game
    // on MX4SIO with Neutrino only on the USB stick fell back to the OPL core. Mounted roots only: no
    // device is started here. The handoff keeps this device's mount too (deinitEx's second mode).
    for (int mode = BDM_MODE; mode <= BDM_MODE_LAST; mode++) {
        const char *root = bdmModeMountedRoot(mode);
        if (root == NULL || (activePrefix != NULL && !strncmp(activePrefix, root, strlen(root))))
            continue; // not mounted, or the game's own device (tier 2 already looked there)
        char rootDir[BDM_DEVICE_ROOT_MAX + 2]; // "massN:/", the form NHDDL probes
        snprintf(rootDir, sizeof(rootDir), "%s/", root);
        const char *otherHit = sbNeutrinoProbeGameDevice(rootDir);
        if (otherHit != NULL)
            return otherHit;
    }
    // ...and an MMCE card's own file system, as NHDDL does, except for a game on MX4SIO: NHDDL and NULD
    // never use MMCE alongside MX4SIO (both on SIO2).
    if (!bdmModeIsSIO2(host::app().pathToMode(activePrefix))) {
        static const char *mmceRoots[] = {"mmce0:/", "mmce1:/"};
        for (int i = 0; i < 2; i++) {
            if (activePrefix != NULL && !strncmp(activePrefix, mmceRoots[i], 5))
                continue; // the game's own card: tier 2 already looked there
            const char *mmceHit = sbNeutrinoProbeGameDevice(mmceRoots[i]);
            if (mmceHit != NULL)
                return mmceHit;
        }
    }

    LOG("[NEUTRINO] no complete install found (custom -> game device -> mc0/mc1 -> other devices)\n");
    return NULL;
}

void neutrinoArgsParse(const char *in, neutrino_args_t *na)
{
    memset(na, 0, sizeof(*na));
    if (in == NULL)
        return;

    char buf[256];
    snprintf(buf, sizeof(buf), "%s", in);

    int breakSeen = 0;
    char *tok = strtok(buf, " \t");
    while (tok != NULL) {
        if (breakSeen || strcmp(tok, "--b") == 0) {
            breakSeen = 1; // --b and everything after it is for the ELF: keep verbatim, in order
            naAppend(na->extra, sizeof(na->extra), tok);
        } else if (strcmp(tok, "-qb") == 0) {
            na->qb = 1;
        } else if (strcmp(tok, "-dbc") == 0) {
            na->dbc = 1;
        } else if (strcmp(tok, "-logo") == 0) {
            na->logo = 1;
        } else if (strncmp(tok, "-cwd=", 5) == 0) {
            snprintf(na->cwd, sizeof(na->cwd), "%s", tok + 5);
        } else if (strncmp(tok, "-cfg=", 5) == 0) {
            snprintf(na->cfg, sizeof(na->cfg), "%s", tok + 5);
        } else if (strncmp(tok, "-elf=", 5) == 0) {
            snprintf(na->elf, sizeof(na->elf), "%s", tok + 5);
        } else if (strncmp(tok, "-ata0id=", 8) == 0) {
            snprintf(na->ata0id, sizeof(na->ata0id), "%s", tok + 8);
        } else if (strncmp(tok, "-ata0=", 6) == 0) {
            snprintf(na->ata0, sizeof(na->ata0), "%s", tok + 6);
        } else if (strncmp(tok, "-ata1=", 6) == 0) {
            snprintf(na->ata1, sizeof(na->ata1), "%s", tok + 6);
        } else {
            naAppend(na->extra, sizeof(na->extra), tok); // unknown/future flag -> preserved
        }
        tok = strtok(NULL, " \t");
    }
}

int neutrinoArgsAssemble(const neutrino_args_t *na, char *out, int outSize)
{
    if (out == NULL || outSize <= 0)
        return 0;
    out[0] = '\0';
    int ok = 1;
    if (na->qb)
        ok &= naAppend(out, outSize, "-qb");
    if (na->dbc)
        ok &= naAppend(out, outSize, "-dbc");
    if (na->logo)
        ok &= naAppend(out, outSize, "-logo");
    if (na->cwd[0])
        ok &= naAppendKV(out, outSize, "-cwd=", na->cwd);
    if (na->cfg[0])
        ok &= naAppendKV(out, outSize, "-cfg=", na->cfg);
    if (na->elf[0])
        ok &= naAppendKV(out, outSize, "-elf=", na->elf);
    if (na->ata0[0])
        ok &= naAppendKV(out, outSize, "-ata0=", na->ata0);
    if (na->ata0id[0])
        ok &= naAppendKV(out, outSize, "-ata0id=", na->ata0id);
    if (na->ata1[0])
        ok &= naAppendKV(out, outSize, "-ata1=", na->ata1);
    if (na->extra[0]) // extra (may hold "--b ...") goes LAST so the break + ELF args stay at the tail
        ok &= naAppend(out, outSize, na->extra);
    return ok;
}

// Resolve the per-game VMC slots ($VMC_0/$VMC_1) into discrete Neutrino "-mcN=<prefix>VMC/<name>.bin"
// arg strings (issue #47: pass an OPL-configured VMC to Neutrino on launch). vmcPrefix is the device
// path prefix ending in its separator (e.g. "mass0:/" or "mmce0:/"); the VMC file lives at
// <vmcPrefix>VMC/<name>.bin -- the same location OPL's own mcemu uses, and the same path scheme as
// the already-working -dvd arg. Each configured slot becomes its OWN argv entry in sysLaunchNeutrino,
// so a VMC name containing a space is delivered to Neutrino intact instead of being shredded by the
// whitespace args tokenizer (the root cause of #47). Unconfigured slots are left empty. Call BEFORE
// deinit() frees the config/device data; vmcArgs is caller-owned storage that must outlive the launch.
void sbBuildVmcNeutrinoArgs(config_set_t *configSet, const char *vmcPrefix, neutrino_vmc_args_t *vmcArgs)
{
    int slot;
    char vmcName[32];

    if (vmcArgs == NULL)
        return;
    for (slot = 0; slot < NEUTRINO_VMC_SLOTS; slot++)
        vmcArgs->arg[slot][0] = '\0';

    if (configSet == NULL || vmcPrefix == NULL)
        return;

    for (slot = 0; slot < NEUTRINO_VMC_SLOTS; slot++) {
        vmcName[0] = '\0';
        configGetVMC(configSet, vmcName, sizeof(vmcName), slot);
        if (vmcName[0] != '\0') {
            // Per-slot disable (parity-audit #14): the user toggled this slot off without deleting
            // its card name. Skipping the -mc emission is the whole mechanism -- the empty arg also
            // drops the slot from vmcSlotMask, so the MMCE gameID card-switch re-arms for it and the
            // game sees the real card in that slot.
            int slotDisabled = 0;
            configGetVMCDisable(configSet, slot, &slotDisabled);
            if (slotDisabled) {
                LOG("[NEUTRINO] VMC slot %d (%s) disabled per-game -- launching without it\n", slot, vmcName);
                continue;
            }
            // Δ2 (NHDDL-parity): Neutrino ABORTS the whole boot when a -mcN VMC file can't be opened
            // post-reset (no "boot without VMC" fallback -- neutrino fhi_config.c) = black screen. Verify
            // the .bin exists NOW (mounts are still up; this runs pre-deinit) and skip the arg with a
            // toast instead of handing Neutrino an unopenable path. The game then boots with its real
            // card rather than dying. NHDDL never hits this class -- it emits no -mc args at all.
            char binPath[160]; // matches neutrino_vmc_args_t arg sizing: bdmPrefix(96)+"VMC/"+name(31)+".bin"
            int b = snprintf(binPath, sizeof(binPath), "%sVMC/%s.bin", vmcPrefix, vmcName);
            if (b >= (int)sizeof(binPath) || !sbFileExists(binPath)) {
                LOG("[NEUTRINO] VMC slot %d (%s) not found/oversize -- launching without it\n", slot, vmcName);
                host::ui().warning(_l(_STR_NEUTRINO_VMC_MISSING), 6);
                vmcArgs->arg[slot][0] = '\0';
                continue;
            }
            int n = snprintf(vmcArgs->arg[slot], sizeof(vmcArgs->arg[slot]), "-mc%d=%s", slot, binPath);
            if (n >= (int)sizeof(vmcArgs->arg[slot])) { // "-mc0=" + path overflowed the arg buffer
                LOG("[NEUTRINO] VMC slot %d arg truncated (%d bytes) -- launching without it\n", slot, n);
                host::ui().warning(_l(_STR_NEUTRINO_VMC_MISSING), 6);
                vmcArgs->arg[slot][0] = '\0';
            }
        }
    }
}

#ifdef RETROACHIEVEMENTS
/* What is left to hunt, from RA/<file>.ach beside the watch list (achievements.cpp saves it when the game's
   Achievements page reads its set from the xeRAbora PC), packed as the in-game menu reads it (rahunt.cpp). Static:
   the launch copies it into module storage (system.cpp), which the game leaves alone. RIPPS2 build 94. */
static unsigned char sbRaHunt[RA_HUNT_BLOB];
static int sbRaHuntCount, sbRaHuntBytes, sbRaHuntTotal, sbRaHuntUnlocked;
static char sbRaHuntFile[32];

const unsigned char *sbGetRaHunt(const char *file, int *count, int *bytes, int *total, int *unlocked)
{
    if (file == NULL || strcmp(file, sbRaHuntFile)) // another game's: a launch path that reads no watch list
        sbRaHuntTotal = 0;
    *count = sbRaHuntCount;
    *bytes = sbRaHuntBytes;
    *total = sbRaHuntTotal;
    *unlocked = sbRaHuntUnlocked;
    return sbRaHuntTotal > 0 ? sbRaHunt : NULL;
}

static void sbLoadRaHunt(const char *path, const char *file)
{
    char achPath[256], *text;
    ra_hunt_t *list;
    FILE *f;
    int len, n, i;

    sbRaHuntCount = sbRaHuntBytes = sbRaHuntTotal = sbRaHuntUnlocked = 0;
    snprintf(sbRaHuntFile, sizeof(sbRaHuntFile), "%s", file);
    if (snprintf(achPath, sizeof(achPath), "%sRA/%s.ach", path, file) >= (int)sizeof(achPath) ||
        (f = fopen(achPath, "rb")) == NULL)
        return;
    fseek(f, 0, SEEK_END);
    len = (int)ftell(f);
    fseek(f, 0, SEEK_SET);
    text = len > 0 && len <= 256 * 1024 ? (char *)malloc(len + 1) : NULL;
    list = text != NULL ? (ra_hunt_t *)malloc(sizeof(ra_hunt_t) * RA_HUNT_MAX) : NULL;
    if (list != NULL) {
        len = (int)fread(text, 1, len, f);
        text[len] = '\0';
        if ((n = raHuntRead(text, len, list, RA_HUNT_MAX)) > 0) {
            for (i = 0; i < n; i++)
                sbRaHuntUnlocked += list[i].unlocked;
            sbRaHuntTotal = n;
            sbRaHuntBytes = raHuntBlob(list, n, sbRaHunt, sizeof(sbRaHunt), &sbRaHuntCount);
            if (sbRaHuntCount < sbRaHuntTotal - sbRaHuntUnlocked)
                sbRaHuntCount = sbRaHuntBytes = 0; // too many to carry: the counts only (docs/IGR.md)
        }
    }
    free(list);
    free(text);
    fclose(f);
}

/*
  RA: load this game's watch list from <path>RA/<file>.wl.

  Mirrors sbLoadCheats' shape rather than upstream's single fixed path, so RA and
  CHT behave the same way for the user:

    * a 256-byte path, because the prefix here is a full device root plus an OPL
      data folder and a shorter buffer truncates it silently -- the exact bug that
      made cheats never load on longer BDM paths;
    * both spellings of the extension, because PFS (HDD) is case-sensitive and the
      BDM FAT drivers do not fold case on lookup either.

  No tar variant: cht.tar exists because published cheat packs ship that way.
  Watch lists are generated per game by the PC client, so there is nothing to pack
  and inventing an ra.tar would be a format nobody writes.

  A missing list is NOT an error -- the game simply is not tracked -- so this is
  deliberately quiet and its result is advisory. Returns the entry count, or
  negative when there is no usable list.
*/
int sbReadWatchList(const char *path, const char *file)
{
    static const char *wlExt[] = {"wl", "WL"};
    unsigned int ext;
    int result = -1;

    sbRaHuntCount = sbRaHuntTotal = 0;
    if (path == NULL || file == NULL)
        return -1;
    sbLoadRaHunt(path, file);

    for (ext = 0; ext < sizeof(wlExt) / sizeof(wlExt[0]); ext++) {
        char wlPath[256];

        if (snprintf(wlPath, sizeof(wlPath), "%sRA/%s.%s", path, file, wlExt[ext]) >= (int)sizeof(wlPath))
            continue;

        if ((result = LoadWatchListFile(wlPath, file)) >= 0)
            break;
    }

    if (result < 0)
        LOG("RA: no watch list for %s under %sRA/\n", file, path);
    return result;
}

int sbGameRAOff(config_set_t *configSet)
{
    int off = 0;

    if (!configGetInt(configSet, CONFIG_ITEM_RA_DISABLE, &off) || !off)
        return 0;
    sysNeutrinoHandRA(NULL, NULL, NULL, 0, 0, NULL, NULL, NULL, 0);
    ClearWatchList();
    sbRaHuntCount = sbRaHuntBytes = sbRaHuntTotal = sbRaHuntUnlocked = 0;
    LOG("RA: off for this game, launching without achievements\n");
    return 1;
}

int sbLoadWatchList(const char *path, const char *file)
{
    int result = sbReadWatchList(path, file);
    if (result >= 0)
        raLaunchNetworkUp(); // the in-game DEV9 driver needs the adapter already up
    return result;
}

/* ------------------------------------------------------------------ */
/* RA: the hash log. One file, <path>RA/hashes.txt, opened around a    */
/* check; the crumb trail shows how far a check got even when the      */
/* console hangs partway through (LOG output is invisible in the menu  */
/* on hardware). ranet.c drops its network crumbs here too. The log    */
/* handle lives in gSupportBase (include/supportbaseint.h).            */

void raHashLogOpen(const char *path)
{
    gSupportBase.hashLogOpen(path);
}

void SupportBase::hashLogOpen(const char *path)
{
    char dir[128], file[192];

    hashLogClose();

    snprintf(dir, sizeof(dir), "%sRA", path);
    mkdir(dir, 0777);
    snprintf(file, sizeof(file), "%sRA/hashes.txt", path);

    raHashlog_ = fopen(file, "a");
    if (raHashlog_ == NULL)
        LOG("RA: could not open %s for writing\n", file);
    else
        LOG("RA: writing hashes to %s\n", file);
}

/* A crumb into the same file: shows how far things got even after a
   hang. Not static: ranet.c reports what arrives on the network port
   here, otherwise a network failure is known only by its outcome. */
void raHashStep(const char *what)
{
    gSupportBase.hashStep(what);
}

void SupportBase::hashStep(const char *what)
{
    if (raHashlog_ == NULL)
        return;

    fprintf(raHashlog_, "  step: %s\n", what);
    fflush(raHashlog_);
}

void raHashLogAdd(const char *name, const char *startup, const char *hash)
{
    gSupportBase.hashLogAdd(name, startup, hash);
}

void SupportBase::hashLogAdd(const char *name, const char *startup, const char *hash)
{
    if (raHashlog_ == NULL)
        return;

    fprintf(raHashlog_, "%-60s %-12s %s\n", name, startup, hash);
    fflush(raHashlog_);
}

void raHashLogClose(void)
{
    gSupportBase.hashLogClose();
}

void SupportBase::hashLogClose()
{
    if (raHashlog_ != NULL) {
        fclose(raHashlog_);
        raHashlog_ = NULL;
    }
}

/* ------------------------------------------------------------------ */
/* RA: hash of ONE image, the one selected in the menu. Computed on    */
/* demand; hashing every image during the scan would hold the console  */
/* on the splash screen. The image's folder is not known in advance,   */
/* so DVD is tried first, then CD, the way OPL itself lays them out.   */

/* One result-to-notice mapping for ISO, VCD and HDL support checks. The hash-log steps tell a
   failed transport apart from a companion that ignored the request. */
static void sbShowAskResult(int q, const char *hash, const char *info, const char *info2)
{
    if (q == 0) {
        raHashStep("7-list-received");
        host::ui().raNotice(info[0] ? info : _l(_STR_RA_SUPPORTED),
                            info2[0] ? info2 : _l(_STR_RA_START_TO_TRACK));
    } else if (q == 1) {
        raHashStep("7-pc-does-not-know-image");
        host::ui().raNotice(_l(_STR_RA_UNKNOWN_IMAGE), hash);
    } else if (q == -9) {
        raHashStep("7-caduceus-session-offline");
        host::ui().raNotice(_l(_STR_RA_CADUCEUS_OFFLINE), _l(_STR_RA_CADUCEUS_SIGN_IN));
    } else if (q == -7) {
        raHashStep("7-pc-still-identifying");
        host::ui().raNotice(_l(_STR_RA_STILL_IDENTIFYING), _l(_STR_RA_TRY_AGAIN));
    } else if (q == -8) {
        /* NIC owned by a UDP transport (the settlement): the ask was
           refused without touching the network. The hash is already in
           the log, so the PC-side path to a .wl stays open. */
        raHashStep("7-nic-busy-udp-transport");
        host::ui().raNotice(_l(_STR_RA_NET_BUSY), _l(raNetUdpfsNotLoaded() ? _STR_RA_UDPFS_LOAD_FIRST : _STR_RA_NET_BUSY_HASH));
    } else if (q == -1) {
        /* The console could not open a UDP socket, so nothing was
           ever sent -- report that, not a PC that never heard us. */
        raHashStep("7-no-socket-on-console");
        host::ui().raNotice(_l(_STR_RA_NO_SOCKET), _l(_STR_RA_NO_SOCKET2));
    } else {
        raHashStep("7-pc-did-not-answer");
        host::ui().raNotice(_l(_STR_RA_PC_NO_ANSWER), _l(_STR_RA_PC_NO_ANSWER2));
    }
}

static void sbHashGame(const char *path, const char *name, const char *ext, const char *startup, int format)
{
    static const char *dirs[] = {"DVD", "CD", NULL};
    char iso[256], hash[33], info[96], info2[96];
    char last_err[64] = "NOT HASHED";
    int i;

    info[0] = '\0';
    info2[0] = '\0';
    raHashLogOpen(path);
    raHashSetStepLog(&raHashStep);

    /* Split UL games are not image files; nothing to open. Say so
       instead of reporting a missing file. */
    if (format == GAME_FORMAT_USBLD) {
        raHashStep("1-ul-format-not-supported");
        raHashLogAdd(name, startup, "UL: not an image, not supported yet");
        host::ui().raNotice(_l(_STR_RA_UL_UNSUPPORTED), _l(_STR_RA_UL_UNSUPPORTED2));
        raHashSetStepLog(NULL);
        raHashLogClose();
        return;
    }

    if (!strcasecmp(ext, ".VCD")) {
        /* A USB PS1 VCD lives in <root>/POPS/. Its list is keyed by the image's path
           (raVcdWatchKey), since a BOOT name is shared by many PS1 images. */
        char root[64], boot[16], watchKey[16];
        const char *colon = strchr(path, ':');
        int n = colon ? (int)(colon - path) + 1 : 0;
        int ret = -1;

        if (n && n + 2 <= (int)sizeof(root)) {
            memcpy(root, path, n);
            root[n++] = '/';
            root[n] = '\0';
            if (vcdBuildGamePath(root, name, vcdLocateGameFolder(root, name), ext, iso, sizeof(iso)))
                ret = raHashVcd(iso, boot, sizeof(boot), hash);
            if (ret == 0)
                ret = raVcdWatchKey(iso, watchKey, sizeof(watchKey));
        }
        if (ret == 0) {
            int q = raAskPC(hash, watchKey, path, info, sizeof(info), info2, sizeof(info2));
            raHashLogAdd(name, boot, hash);
            sbShowAskResult(q, hash, info, info2);
        } else {
            snprintf(last_err, sizeof(last_err), "VCD: code %d", ret);
            raHashLogAdd(name, startup && startup[0] ? startup : "PS1", last_err);
            host::ui().raNotice(_l(_STR_RA_HASH_FAILED), _l(_STR_RA_HASH_FAILED2));
        }
        raHashSetStepLog(NULL);
        raHashLogClose();
        return;
    }

    for (i = 0; dirs[i] != NULL; i++) {
        int ret;

        /* The file name follows the game's format, the way the scan
           builds it. In the old naming scheme (OPL Manager's default:
           "SLPM_656.88.Berserk.iso") the scan strips the ID off the
           displayed name, so it has to go back in front of it here. */
        if (format == GAME_FORMAT_OLD_ISO)
            snprintf(iso, sizeof(iso), "%s%s/%s.%s%s", path, dirs[i], startup, name, ext);
        else
            snprintf(iso, sizeof(iso), "%s%s/%s%s", path, dirs[i], name, ext);
        LOG("RA: trying %s\n", iso);

        /* Direct read only. Mounting is not a fallback: on USB it hangs
           on files beyond the 2 GB mark, so falling back to it after a
           failure would hang the console instead of reporting the
           error. */
        ret = raHashIsoDirect(iso, startup, hash);

        if (ret == 0) {
            int q;

            raHashLogAdd(name, startup, hash);
            LOG("RA: hash %s = %s\n", startup, hash);

            /* Broadcast to the PC: does it know this image, and what
               should be read every frame. The list is stored next to
               the game, where the loader picks it up at launch. */
            raHashStep("6-asking-pc");
            q = raAskPC(hash, startup, path, info, sizeof(info), info2, sizeof(info2));

            sbShowAskResult(q, hash, info, info2);

            raHashSetStepLog(NULL);
            raHashLogClose();
            return;
        }

        /* Record which step failed: a bare "not hashed" says nothing. -6 is the one the user can
           actually act on -- a console that played this game off the share and was switched off
           left the image open, and the server frees it for nobody. Without that row it prints "?"
           and the rahash half of the fix lands saying nothing.
           Keep this comment OUT of the ternary chain below: a comment inside the run makes
           clang-format realign every arm of it. */
        LOG("RA: %s -> code %d\n", iso, ret);
        snprintf(last_err, sizeof(last_err), "%s: %s", dirs[i],
                 ret == -1 ? "image did not open" :
                 ret == -2 ? "not ISO9660" :
                 ret == -3 ? "ELF not found in directory" :
                 ret == -4 ? "odd ELF size" :
                 ret == -5 ? "read broke off" :
                 ret == -6 ? "image held open on the share by an earlier run" :
                             "?");
    }

    raHashLogAdd(name, startup, last_err);
    raHashSetStepLog(NULL);
    raHashLogClose();
    host::ui().raNotice(_l(_STR_RA_HASH_FAILED), _l(_STR_RA_HASH_FAILED2));
}

/* ------------------------------------------------------------------ */
/* RA: the deferred entry points. OPL talks to devices from a          */
/* dedicated I/O thread (ioPutRequest); calling file I/O from the menu */
/* handler hangs the console on USB. One check at a time: the          */
/* parameters are shared with the I/O thread, so a second request      */
/* while the worker runs would change them under it.                   */

static char ra_hash_path[256]; /* the same length discipline as sbLoadWatchList: shorter truncates silently on long BDM paths */
static char ra_hash_name[128];
static char ra_hash_ext[16];
static char ra_hash_startup[16];
static int ra_hash_format = -1; /* GAME_FORMAT_USBLD is 0: never default to it */
static int ra_hash_hdl = 0;
static unsigned int ra_hash_hdl_sector;

static void sbHashGameDeferredWorker(void);

/* The parameters are shared with the I/O thread, so a second request
   while the worker runs would change them under it. One check at a
   time; the caller tells the user. */
static volatile int ra_hash_busy = 0;

int sbHashGameBusy(void)
{
    return ra_hash_busy;
}

static void (*ra_menu_action)();

static void sbRaActionWorker()
{
    ra_menu_action();
    ra_hash_busy = 0;
}

int sbQueueRAAction(void (*action)())
{
    if (ra_hash_busy)
        return 0;
    ra_hash_busy = 1;
    ra_menu_action = action;
    if (ioPutRequest(IO_CUSTOM_SIMPLEACTION, reinterpret_cast<void *>(&sbRaActionWorker)) == IO_OK)
        return 1;
    ra_hash_busy = 0;
    return 0;
}

int sbHashGameDeferred(const char *path, const char *name, const char *ext, const char *startup, int format)
{
    if (ra_hash_busy)
        return 0;
    ra_hash_busy = 1;

    snprintf(ra_hash_path, sizeof(ra_hash_path), "%s", path ? path : "");
    snprintf(ra_hash_name, sizeof(ra_hash_name), "%s", name ? name : "");
    snprintf(ra_hash_ext, sizeof(ra_hash_ext), "%s", ext ? ext : "");
    snprintf(ra_hash_startup, sizeof(ra_hash_startup), "%s", startup ? startup : "");
    ra_hash_format = format;
    ra_hash_hdl = 0;

    if (ioPutRequest(IO_CUSTOM_SIMPLEACTION, reinterpret_cast<void *>(&sbHashGameDeferredWorker)) != IO_OK) {
        ra_hash_busy = 0;
        return 0;
    }
    return 1;
}

/* An HDLoader install has no image file: its descriptor maps the ISO's logical sectors across
   APA extents, and raHashHdl reads through that map without mounting or writing anything. */
static void sbHashHdlGame(const char *path, const char *name, const char *startup, unsigned int start_sector)
{
    char hash[33], info[96] = "", info2[96] = "", result[64];
    int status;

    raHashLogOpen(path);
    raHashSetStepLog(&raHashStep);
    status = raHashHdl(start_sector, startup, hash);
    if (status == 0) {
        raHashLogAdd(name, startup, hash);
        raHashStep("6-asking-pc");
        sbShowAskResult(raAskPC(hash, startup, path, info, sizeof(info), info2, sizeof(info2)), hash, info, info2);
    } else {
        snprintf(result, sizeof(result), "HDL: read/map/hash error %d", status);
        raHashLogAdd(name, startup, result);
        host::ui().raNotice(_l(_STR_RA_HASH_FAILED), _l(_STR_RA_HASH_FAILED2));
    }
    raHashSetStepLog(NULL);
    raHashLogClose();
}

int sbHashHdlDeferred(const char *path, const char *name, const char *startup, unsigned int start_sector)
{
    if (ra_hash_busy || !path || !path[0] || !startup || !startup[0] || !start_sector)
        return 0;
    ra_hash_busy = 1;

    snprintf(ra_hash_path, sizeof(ra_hash_path), "%s", path);
    snprintf(ra_hash_name, sizeof(ra_hash_name), "%s", name ? name : "");
    snprintf(ra_hash_startup, sizeof(ra_hash_startup), "%s", startup);
    ra_hash_hdl_sector = start_sector;
    ra_hash_hdl = 1;

    if (ioPutRequest(IO_CUSTOM_SIMPLEACTION, reinterpret_cast<void *>(&sbHashGameDeferredWorker)) != IO_OK) {
        ra_hash_busy = 0;
        return 0;
    }
    return 1;
}

static void sbHashGameDeferredWorker(void)
{
    if (ra_hash_hdl)
        sbHashHdlGame(ra_hash_path, ra_hash_name, ra_hash_startup, ra_hash_hdl_sector);
    else
        sbHashGame(ra_hash_path, ra_hash_name, ra_hash_ext, ra_hash_startup, ra_hash_format);
    ra_hash_busy = 0;
}

static void sbTestPCLinkWorker(void)
{
    char line1[96], line2[96];

    raNetTestLink(line1, sizeof(line1), line2, sizeof(line2));
    host::ui().raNotice(line1, line2);
}

void sbTestPCLinkDeferred(void)
{
    ioPutRequest(IO_CUSTOM_SIMPLEACTION, reinterpret_cast<void *>(&sbTestPCLinkWorker));
}

/* Auto Loading has no menu to run "Check RetroAchievements support" from, so a game that was never
   checked on this device had no watch list and was never tracked. Run the same check in place (the
   launch thread does its own I/O here) when RA is on and the list is missing. It also finds the PC. */
void sbAutoLaunchCheckRA(const char *path, const char *name, const char *ext, const char *startup, int format,
                         unsigned int start_sector)
{
    if (!gRATelemetry || path == NULL || !path[0] || startup == NULL || !startup[0] || format == GAME_FORMAT_FOLDER)
        return;
    if (sbReadWatchList(path, startup) > 0)
        return; // checked before: the launch reads this list
    raNetQuickFirstContact(1); // the game is waiting: an absent PC costs 1.5 s, not 3
    if (start_sector)
        sbHashHdlGame(path, name, startup, start_sector);
    else if (ext != NULL) // an HDL launch with no start sector has no image to hash
        sbHashGame(path, name, ext, startup, format);
    raNetQuickFirstContact(0);
}
#endif

// The OPL core writes the OSD history record on every launch (sysLaunchLoaderElf), and a memory card that
// follows the history (SD2PSX's history tracker) switches to the game's card on that write. Neutrino writes none,
// so a Neutrino launch left the card where it was whenever the Game ID send did not reach it (the setting off,
// or an autolaunch, which never loads mmceman). Write the same record here, before the handoff.
// Not when neutrino.elf or its working directory (a -cwd= in the args) is on a memory card or an MMCE card:
// the card could switch while Neutrino loads from it.
static int sbPathOnCard(const char *path)
{
    return !strncmp(path, "mc", 2) || !strncmp(path, "mmce", 4);
}

void sbNeutrinoAddHistory(const char *startup, const char *neutrinoPath, const char *extraArgs)
{
    if (startup == NULL || startup[0] == '\0' || neutrinoPath == NULL)
        return;
    char workDir[256];
    if (sbPathOnCard(neutrinoPath) ||
        (sysNeutrinoWorkDir(neutrinoPath, extraArgs, workDir, sizeof(workDir)) == 0 && sbPathOnCard(workDir))) {
        LOG("[NEUTRINO] history record not written: Neutrino loads from a card (%s)\n", neutrinoPath);
        return;
    }
    sysAddHistoryRecord(startup);
}

void sysNeutrinoWarnPadEmu(config_set_t *configSet)
{
#ifdef PADEMU
    // Match sbPrepare's inheritance: a present per-game source key selects the per-game values.
    // Read the config directly: APA's Neutrino path need not have called sbPrepare for this game.
    int source = 0, enabled = 0;
    config_set_t *settings = configGetByType(CONFIG_GAME);
    if (configGetInt(configSet, CONFIG_ITEM_PADEMUSOURCE, &source))
        settings = configSet;
    configGetInt(settings, CONFIG_ITEM_ENABLEPADEMU, &enabled);
    if (enabled) {
        LOG("[NEUTRINO] pad emulation configured but unsupported\n");
        // Autolaunch runs before the interactive menu: never leave it waiting for a modal.
        if (gAutoLaunchGame == NULL && gAutoLaunchBDMGame == NULL)
            host::ui().msgBox(_l(_STR_NEUTRINO_PADEMU_WARN), 0, NULL);
    }
#else
    (void)configSet;
#endif
}

// Launch Disc with Neutrino (Start menu, opt-in): the disc in the drive through Neutrino's own
// optical driver, as an original or an ESR-patched disc. Plain Launch Disc stays on the console's own
// boot. Neutrino is found as for a game with no device of its own (custom path, memory cards, mounted
// drives, MMCE). Returns only when nothing launched: SYS_DISC_CANCELLED when the user backed out,
// -1 when the reason is already on screen, -2 no usable disc.
int sbLaunchDiscNeutrino(int (*progress)(void), int esr)
{
#ifdef RETROACHIEVEMENTS
    if (host::launch().discCheckBusy())
        return -1;
#endif
    const char *neutrinoPath = sbResolveNeutrinoPath(NULL);
    if (neutrinoPath == NULL) {
        host::ui().warningId(_STR_DISC_NEUTRINO_NOT_FOUND, 6);
        return -1;
    }
    char path[320];
    snprintf(path, sizeof(path), "%s", neutrinoPath); // the resolver's buffer is reused by later lookups

    char gameid[32];
    int result = sysProbeNeutrinoDisc(progress, esr, gameid, sizeof(gameid));
    if (result < 0)
        return result == SYS_DISC_CANCELLED ? result : -2;

    result = sysNeutrinoDiscLaunch(path, esr, gPS2Logo, 1);
    if (result == -2)
        return SYS_DISC_CANCELLED; // Back on the argument preview
    if (result < 0) {
        host::ui().warningId(_STR_NEUTRINO_LAUNCH_ARGS_OVERFLOW, 6);
        return -1;
    }

    // As Launch Disc: tell an MMCE which game is about to boot (#183). An ESR disc's ID is not known yet.
    if (gameid[0] != '\0')
        mmceSendGameID(gameid, path, 0);

    // Keep the device that holds Neutrino mounted: it reads its config and modules from there (-cwd).
    const int neutrinoMode = host::app().pathToMode(path);
    host::app().deinitEx(sbNeutrinoDeinitException(path), neutrinoMode >= 0 ? neutrinoMode : IO_MODE_SELECTED_NONE,
                         IO_MODE_SELECTED_NONE);
    sysNeutrinoDiscLaunch(path, esr, gPS2Logo, 0);
    return -1; // a successful handoff never returns
}
