#include "include/host.h"
#include "include/opl.h"
#include "include/lang.h"
#include "include/util.h"
#include "include/fntsys.h"
#include "include/ioman.h"
#include "include/themes.h"
#include "include/sound.h"
#include "include/config.h"
#include "include/gui.h" // guiLock/guiUnlock -- serialize the language name-list rebuild
#include "include/sema_lock.h"
#include <dirent.h>
#include <errno.h>
#include <libmc.h>
#include <delaythread.h>
#include <fcntl.h>
#include <limits.h>
#include <unistd.h>

static int guiLangID = 0;
static char **lang_strs = internalEnglish;
static int nValidEntries = LANG_STR_COUNT;

// One language switch at a time. The IO thread switches language when a device with the saved language comes up,
// or for a queued settings load, and the GUI thread does for the settings. lngLoadFromFile reads the current strings
// before it takes the GUI lock to swap, so two switches at once would both free that one table, and guiLangID and
// nValidEntries must describe the table that is published. lngSetGuiValue holds this lock from before that read until
// the id is committed. Lock order: language switch, theme switch, GUI lock. lngInit creates it before the IO thread.
static int lngSwitchSema = -1;
static int lngPickHeld; // lngHoldPick; read and set under lngSwitchSema

static int nLanguages = 0;
static int languageCapacity = 0;
static language_t *languages;
static char **guiLangNames;
static char scannedBootDir[sizeof(gBootDir)];
static char scannedHomeDir[256];
static unsigned char scanPriority; // 2: CWD, 1: CWD/LNG, 0: other LNG locations
// Valid matching filenames, including duplicates.
static int scanFoundFiles;

// localised string getter
char *_l(unsigned int id)
{
    return lang_strs[id];
}

static void lngFreeFromFile(char **lang_strs)
{
    if (guiLangID == 0)
        return;

    int strId = 0;
    for (; strId < nValidEntries; strId++) {
        free(lang_strs[strId]);
        lang_strs[strId] = NULL;
    }
    free(lang_strs);
}

static int lngLoadFont(const char *dir, const char *name)
{
    size_t dirLen = strlen(dir);
    size_t nameLen = strlen(name);
    if (dirLen > (size_t)-1 - nameLen - sizeof("font_.ttf"))
        return -1;
    size_t pathSize = dirLen + nameLen + sizeof("font_.ttf");
    char *path = (char *)malloc(pathSize);
    if (path == NULL)
        return -1;

    snprintf(path, pathSize, "%sfont_%s.ttf", dir, name);
    LOG("LANG Custom TTF font path: %s\n", path);
    if (fntLoadDefault(path) == 0) {
        free(path);
        return 0;
    }

    snprintf(path, pathSize, "%sfont_%s.otf", dir, name);
    LOG("LANG Custom OTF font path: %s\n", path);
    if (fntLoadDefault(path) == 0) {
        free(path);
        return 0;
    }

    LOG("LANG cannot load font.\n");
    free(path);
    return -1;
}

// The arguments a printf format reads, one letter each: i int (also a '*' width or precision), l long,
// q long long, j/z/t their types, s string, w wide string, p pointer, f double, D long double.
// h and hh read a promoted int. Returns the count, or -1 for %n, an unknown conversion or overflow.
static int lngFormatArgs(const char *fmt, char *args, int size)
{
    int count = 0;

    while ((fmt = strchr(fmt, '%')) != NULL) {
        char length = 0, arg;

        fmt++;
        if (*fmt == '%') {
            fmt++;
            continue;
        }
        while (*fmt != '\0' && strchr("-+ #0'", *fmt) != NULL)
            fmt++;
        for (int part = 0; part < 2; part++) { // width, then precision
            if (part == 1) {
                if (*fmt != '.')
                    break;
                fmt++;
            }
            if (*fmt == '*') {
                if (count >= size)
                    return -1;
                args[count++] = 'i';
                fmt++;
            }
            while (*fmt >= '0' && *fmt <= '9')
                fmt++;
        }
        if (*fmt == 'h') {
            fmt += (fmt[1] == 'h') ? 2 : 1;
        } else if (*fmt == 'l' && fmt[1] == 'l') {
            length = 'q';
            fmt += 2;
        } else if (*fmt != '\0' && strchr("lqLjzt", *fmt) != NULL) {
            length = *fmt++;
        }

        if (*fmt != '\0' && strchr("diouxXc", *fmt) != NULL)
            arg = (length == 0 || length == 'L' || *fmt == 'c') ? 'i' : length;
        else if (*fmt == 's')
            arg = (length == 'l') ? 'w' : 's';
        else if (*fmt == 'p')
            arg = 'p';
        else if (*fmt != '\0' && strchr("eEfFgGaA", *fmt) != NULL)
            arg = (length == 'L') ? 'D' : 'f';
        else
            return -1;
        if (count >= size)
            return -1;
        args[count++] = arg;
        fmt++;
    }
    return count;
}

// A translated string gets the arguments its English string is given. A translation whose
// conversions read other types would read an int as a string pointer and crash (an upstream French
// "Auto start" string has %s where English has %i), so it may read the same arguments or fewer of
// them in the same order, never different ones.
static int lngFormatFits(const char *translated, const char *english)
{
    char want[16], got[16];
    int wantCount = lngFormatArgs(english, want, sizeof(want));
    int gotCount = lngFormatArgs(translated, got, sizeof(got));

    if (wantCount < 0)
        return 1; // not a format this check understands: leave the translation alone
    return gotCount >= 0 && gotCount <= wantCount && memcmp(got, want, gotCount) == 0;
}

static int lngLoadFromFile(char *path, char *name)
{
    char *dir;

    file_buffer_t *fileBuffer = openFileBuffer(path, O_RDONLY, 1, 1024);
    if (fileBuffer) {
        // file exists, try to read it and load the custom lang
        char **curL = lang_strs;
        char **newL = (char **)calloc(LANG_STR_COUNT, sizeof(char *));
        if (newL == NULL) {
            closeFileBuffer(fileBuffer);
            return 0;
        }

        int strId = 0;
        while (strId < LANG_STR_COUNT && readFileBuffer(fileBuffer, &newL[strId])) {
            strId++;
        }
        closeFileBuffer(fileBuffer);

        // A stale network path can open but return no lines. Do not publish an
        // English-filled table and label it as the selected foreign language.
        if (strId == 0) {
            free(newL);
            return 0;
        }

        LOG("LANG Loaded %d entries\n", strId);

        for (int i = 0; i < strId; i++) {
            if (newL[i] == NULL || lngFormatFits(newL[i], internalEnglish[i]))
                continue;
            LOG("LANG entry %d does not take the English arguments, using English: %s\n", i, newL[i]);
            char *english = strdup(internalEnglish[i]);
            if (english != NULL) {
                free(newL[i]);
                newL[i] = english;
            } else {
                newL[i][0] = '\0'; // no conversions left to misread
            }
        }

        int newEntries = strId;
        // if necessary complete lang with default internal
        while (strId < LANG_STR_COUNT) {
            LOG("LANG Default entry added: %s\n", internalEnglish[strId]);
            newL[strId] = internalEnglish[strId];
            strId++;
        }
        // The GUI thread draws these strings under the GUI lock, and lngAddLanguages runs this on the IO thread when
        // a device with the saved language comes up: publish the new strings and free the old ones under the same
        // lock (YAOPL b45a592d, Roman Kelesidis). lngFreeFromFile still sees the old guiLangID and nValidEntries.
        // The caller (lngSetGuiValue) holds lngSwitchSema, so curL is still the published table here.
        host::ui().lock();
        lang_strs = newL;
        lngFreeFromFile(curL);
        // remember how many entries were read from the file (for the free later)
        nValidEntries = newEntries;
        host::ui().unlock();

        // "lang_" + language name + ".lng": parent path can exceed 128 bytes.
        size_t dirLen = strlen(path) - strlen(name) - 9;
        dir = (char *)malloc(dirLen + 1);
        if (dir != NULL) {
            memcpy(dir, path, dirLen);
            dir[dirLen] = '\0';
            lngLoadFont(dir, name);
            free(dir);
        }

        return 1;
    }
    return 0;
}

char *lngGetValue(void)
{
    return guiLangNames[guiLangID];
}

static int lngEnsureCapacity(int count)
{
    if (count <= languageCapacity)
        return 1;

    int capacity = languageCapacity ? languageCapacity : 32;
    while (capacity < count) {
        if (capacity > INT_MAX / 2) {
            capacity = count;
            break;
        }
        capacity *= 2;
    }
    if ((size_t)capacity > (size_t)-1 / sizeof(*languages))
        return 0;

    language_t *expanded = (language_t *)realloc(languages, (size_t)capacity * sizeof(*languages));
    if (expanded == NULL)
        return 0;
    languages = expanded;
    languageCapacity = capacity;
    return 1;
}

static int lngReadEntry(int index, const char *path, const char *separator, const char *name, unsigned char d_type)
{
    size_t nameLen = strlen(name);
    if (d_type == DT_DIR || nameLen <= 9 || strncasecmp(name, "lang_", 5) != 0 ||
        strcasecmp(name + nameLen - 4, ".lng") != 0 || index >= INT_MAX - nLanguages - 1)
        return index;

    // Device callers use a positive return to stop polling this LNG folder;
    // count valid files even if CWD registered an identically named language.
    scanFoundFiles++;
    size_t langLen = nameLen - 9;
    int existing = -1;
    int count = nLanguages + index;
    for (int i = 0; i < count; i++) {
        if (strlen(languages[i].name) == langLen && strncasecmp(languages[i].name, name + 5, langLen) == 0) {
            existing = i;
            break;
        }
    }
    // First discovered wins unless a higher-priority CWD copy becomes readable
    // later (e.g. once network or BDM modules finish initializing).
    if (existing >= 0 && scanPriority <= languages[existing].sourcePriority)
        return index;

    size_t pathLen = strlen(path);
    size_t sepLen = strlen(separator);
    if (pathLen && (path[pathLen - 1] == '/' || path[pathLen - 1] == '\\' || path[pathLen - 1] == ':'))
        sepLen = 0;
    if (pathLen > (size_t)-1 - sepLen - nameLen - 1)
        return index;

    char *filePath = (char *)malloc(pathLen + sepLen + nameLen + 1);
    if (filePath == NULL)
        return index;
    memcpy(filePath, path, pathLen);
    if (sepLen)
        memcpy(filePath + pathLen, separator, sepLen);
    memcpy(filePath + pathLen + sepLen, name, nameLen + 1);

    // The GUI thread reads this registry (lngSetGuiValue, the language notification) while the IO
    // worker adds to it, so the array is grown, filled and a path replaced only under the GUI lock.
    if (existing >= 0) {
        host::ui().lock();
        char *oldPath = languages[existing].filePath;
        languages[existing].filePath = filePath;
        languages[existing].sourcePriority = scanPriority;
        host::ui().unlock();
        free(oldPath);
        return index;
    }

    char *langName = (char *)malloc(langLen + 1);
    if (langName == NULL) {
        free(filePath);
        return index;
    }
    memcpy(langName, name + 5, langLen);
    langName[langLen] = '\0';

    host::ui().lock();
    int added = lngEnsureCapacity(count + 1);
    if (added) {
        languages[count].filePath = filePath;
        languages[count].name = langName;
        languages[count].sourcePriority = scanPriority;
    }
    host::ui().unlock();
    if (!added) {
        free(filePath);
        free(langName);
        return index;
    }
    return index + 1;
}

static void lngRebuildLangNames(void)
{
    char **newNames = (char **)malloc((size_t)(nLanguages + 2) * sizeof(*newNames));
    if (newNames == NULL)
        return;

    newNames[0] = internalEnglish[0];
    for (int i = 0; i < nLanguages; i++)
        newNames[i + 1] = languages[i].name;
    newNames[nLanguages + 1] = NULL;
    free(guiLangNames);
    guiLangNames = newNames;
}

static int lngScanDirectory(char *path, const char *separator, unsigned char priority)
{
    if (path == NULL || path[0] == '\0' || nLanguages >= INT_MAX - 1)
        return 0;

    scanPriority = priority;
    scanFoundFiles = 0;
    int added = listDir(path, separator, INT_MAX - nLanguages - 1, &lngReadEntry);
    int found = scanFoundFiles;
    host::ui().lock();
    nLanguages += added;
    host::ui().unlock();
    scanPriority = 0;
    return found;
}

static int lngScanBootDirectory(void)
{
    if (gBootDir[0] == '\0' || strcmp(gBootDir, scannedBootDir) == 0)
        return 0;

    // Defer latching a boot path until it is readable. Storage may mount late.
    DIR *dir = opendir(gBootDir);
    if (dir == NULL)
        return 0;
    closedir(dir);

    const char *separator = strchr(gBootDir, '\\') ? "\\" : "/";
    int added = lngScanDirectory(gBootDir, separator, 2);

    char path[sizeof(gBootDir) + sizeof("/LNG")];
    size_t len = strlen(gBootDir);
    const char *join = separator;
    if (gBootDir[len - 1] == '/' || gBootDir[len - 1] == '\\' || gBootDir[len - 1] == ':')
        join = "";
    int written = snprintf(path, sizeof(path), "%s%sLNG", gBootDir, join);
    int lngReadable = 0;
    if (written >= 0 && (size_t)written < sizeof(path)) {
        // A boot device may expose its root before the LNG subfolder is ready.
        DIR *lngDir = opendir(path);
        if (lngDir != NULL) {
            closedir(lngDir);
            added += lngScanDirectory(path, separator, 1);
            lngReadable = 1;
        }
    }

    if (lngReadable)
        snprintf(scannedBootDir, sizeof(scannedBootDir), "%s", gBootDir);
    return added;
}

static void lngPublishLanguages(int mode)
{
    host::ui().lock();
    lngRebuildLangNames();
    host::ui().unlock();

    const char *saved;
    if (configGetStr(configGetByType(CONFIG_OPL), CONFIG_OPL_LANGUAGE, &saved)) {
        int id = lngFindGuiID(saved);
        if (id > 0 && lngSetGuiValue(id, 1))
            host::app().moduleUpdateMenu(mode, 0, 1);
    }
}

void lngRefreshBootLanguages(int mode)
{
    if (lngScanBootDirectory() > 0)
        lngPublishLanguages(mode);
}

static int lngScanHomeDirectory(void)
{
    const char *home = configGetHomePath();
    if (home == NULL || home[0] == '\0' || strcmp(home, gBootDir) == 0 || strcmp(home, scannedHomeDir) == 0)
        return 0;

    // Defer latching the home path until it is readable. Storage may mount late.
    DIR *dir = opendir(home);
    if (dir == NULL)
        return 0;
    closedir(dir);

    char homeBuf[sizeof(scannedHomeDir)];
    int writtenHome = snprintf(homeBuf, sizeof(homeBuf), "%s", home);
    if (writtenHome <= 0 || (size_t)writtenHome >= sizeof(homeBuf))
        return 0;

    const char *separator = strchr(homeBuf, '\\') ? "\\" : "/";
    int added = lngScanDirectory(homeBuf, separator, 2);

    char lngPath[sizeof(scannedHomeDir) + sizeof("/LNG")];
    size_t len = strlen(homeBuf);
    const char *join = separator;
    if (homeBuf[len - 1] == '/' || homeBuf[len - 1] == '\\' || homeBuf[len - 1] == ':')
        join = "";
    int written = snprintf(lngPath, sizeof(lngPath), "%s%sLNG", homeBuf, join);
    int lngReadable = 0;
    if (written >= 0 && (size_t)written < sizeof(lngPath)) {
        DIR *lngDir = opendir(lngPath);
        if (lngDir != NULL) {
            closedir(lngDir);
            added += lngScanDirectory(lngPath, separator, 1);
            lngReadable = 1;
        }
    }

    if (lngReadable || added > 0)
        snprintf(scannedHomeDir, sizeof(scannedHomeDir), "%s", homeBuf);
    return added;
}

void lngRefreshHomeLanguages(int mode)
{
    if (lngScanHomeDirectory() > 0)
        lngPublishLanguages(mode);
}

int lngAddLanguages(char *path, const char *separator, int mode)
{
    // Retry CWD and resolved settings home before scanning each newly mounted device's LNG.
    (void)lngScanBootDirectory();
    (void)lngScanHomeDirectory();
    int found = lngScanDirectory(path, separator, 0);
    lngPublishLanguages(mode);
    return found;
}

// An optional CJK font belongs to the settings home, NOT the selected UI
// language. The English UI must still be able to show Japanese game filenames.
// Do not bundle a large unlicensed font in the ELF or open it during rendering.
void lngInitFallbackFont(void)
{
    static const char *const fontNames[] = {"font_CJK.ttf", "font_CJK.otf", "font_Japanese.ttf", "font_Japanese.otf"};
    const char *home = configGetHomePath();
    if (home == NULL || home[0] == '\0')
        return;

    const size_t len = strlen(home);
    const char *sep = (home[len - 1] == '/' || home[len - 1] == ':') ? "" : "/";
    for (unsigned int i = 0; i < sizeof(fontNames) / sizeof(fontNames[0]); i++) {
        char path[256];
        int length = snprintf(path, sizeof(path), "%s%s%s", home, sep, fontNames[i]);
        if (length <= 0 || length >= (int)sizeof(path))
            continue;
        if (fntLoadFallback(path) == 0)
            return;
    }
}

void lngInit(void)
{
    if (lngSwitchSema < 0) {
        // A binary semaphore, made the way sbCreateSemaphore makes one. This layer may not call into supportbase
        // (tools/analyze_coupling.py), so it uses the kernel call, as bgm does.
        ee_sema_t sema;
        sema.option = sema.attr = 0;
        sema.init_count = 1;
        sema.max_count = 1;
        lngSwitchSema = CreateSema(&sema);
    }
    fntInit();

    lngAddLanguages(gBaseMCDir, "/", -1);
}

void lngEnd(void)
{
    lngFreeFromFile(lang_strs);

    int i = 0;
    for (; i < nLanguages; i++) {
        free(languages[i].name);
        free(languages[i].filePath);
    }

    free(guiLangNames);
    free(languages);
    languages = NULL;
    languageCapacity = nLanguages = 0;
}

void lngHoldPick(void)
{
    raii::SemaLock lock(lngSwitchSema);
    lngPickHeld = 1;
}

int lngSetGuiValue(int langID, int fromDevice)
{
    raii::SemaLock lock(lngSwitchSema);
    if (fromDevice && lngPickHeld)
        return 0; // keep the user's pick, and the strings the Settings rows point into
    if (langID >= 0 && langID <= nLanguages) {
        if (guiLangID != langID) {
            bgmMute();
            if (langID != 0) {
                // The IO worker may grow the registry or replace this path meanwhile (lngReadEntry):
                // copy the path under the GUI lock. A language's name is never moved or freed.
                char *path = NULL, *name = NULL;
                host::ui().lock();
                path = strdup(languages[langID - 1].filePath);
                name = languages[langID - 1].name;
                host::ui().unlock();
                int loaded = path != NULL && lngLoadFromFile(path, name);
                free(path);
                if (loaded) {
                    guiLangID = langID;
                    thmReload();
                    bgmUnMute();
                    return 1;
                }
                // A failed non-English load is not a request to switch to English.
                // Keep the current strings, font, theme and active language intact.
                bgmUnMute();
                return 0;
            }
            /* Switch to internalEnglish and free the previously-loaded foreign lang_strs, under the GUI lock as in
               lngLoadFromFile (lngPublishLanguages reaches this on the IO thread too). English is published
               before the old table is freed, so a frame never finds a freed table. guiLangID is still non-zero
               here so lngFreeFromFile's guard correctly allows the free; nValidEntries still holds the old
               file-entry count so the per-entry loop is correctly bounded. */
            host::ui().lock();
            char **oldL = lang_strs;
            lang_strs = internalEnglish;
            lngFreeFromFile(oldL);
            guiLangID = 0;
            nValidEntries = LANG_STR_COUNT;
            host::ui().unlock();
            // lang switched back to internalEnglish, reload default font
            fntLoadDefault(NULL);
            thmReload();
            bgmUnMute();
            return 1;
        }
    }
    return 0;
}

// Keep space for the configuration and memory-card directory metadata. mcGetInfo
// reports free 1 KiB clusters on PS2 cards; never guess when the query fails.
static int lngCacheHasRoom(const char *dir, int size)
{
    if (strncmp(dir, "mc", 2) != 0)
        return 1; // other drivers do not share a portable free-space API
    if ((dir[2] != '0' && dir[2] != '1') || dir[3] != ':')
        return 0;
    int type = 0, freeClusters = -1, format = 0, result = -1;
    if (mcGetInfo(dir[2] - '0', 0, &type, &freeClusters, &format) != 0 ||
        mcSync(MC_WAIT, NULL, &result) != 1 || result < -1 ||
        type != sceMcTypePS2 || format != MC_FORMATTED)
        return 0;
    return freeClusters >= (size + 1023) / 1024 + 64 + 2;
}

// Read/write may return a short positive count on a network or storage driver.
static int lngCacheRead(int fd, char *data, int size)
{
    for (int done = 0; done < size;) {
        int n = read(fd, data + done, size - done);
        if (n <= 0)
            return 0;
        done += n;
    }
    return 1;
}

// mcman expects paths without the slash after the device colon. A card may
// also report "changed card" on the first open (see filemgr.cpp).
static int lngCacheIsMc(const char *path)
{
    return !strncmp(path, "mc0:", 4) || !strncmp(path, "mc1:", 4);
}

static void lngCacheNormalize(char *path)
{
    if (lngCacheIsMc(path) && path[4] == '/' && path[5] != '\0')
        memmove(path + 4, path + 5, strlen(path + 5) + 1);
}

static int lngCacheOpenRead(const char *path)
{
    char normalized[256];
    if (snprintf(normalized, sizeof(normalized), "%s", path) >= (int)sizeof(normalized))
        return -1;
    lngCacheNormalize(normalized);
    int fd = -1;
    for (int tries = 0; tries < (lngCacheIsMc(path) ? 4 : 1); tries++) {
        fd = open(normalized, O_RDONLY);
        if (fd >= 0 || errno == ENOENT)
            break;
        if (lngCacheIsMc(path))
            DelayThread(50 * 1000);
    }
    return fd;
}

static int lngCacheMatches(int fd, const char *data, int size)
{
    char block[512];
    int ok = lseek(fd, 0, SEEK_END) == size && lseek(fd, 0, SEEK_SET) == 0;
    for (int done = 0; ok && done < size;) {
        int count = size - done > (int)sizeof(block) ? (int)sizeof(block) : size - done;
        ok = lngCacheRead(fd, block, count) && memcmp(block, data + done, count) == 0;
        done += count;
    }
    return ok;
}

// stat() on PS2 memory cards can report nonexistent entries as present.
// Require a readable directory with no case-insensitive match before creating.
static int lngCacheAbsent(const char *dir, const char *name)
{
    DIR *folder = opendir(dir);
    if (folder == NULL)
        return 0;
    int absent = 1;
    struct dirent *entry;
    errno = 0;
    while ((entry = readdir(folder)) != NULL) {
        if (!strcasecmp(entry->d_name, name)) {
            absent = 0;
            break;
        }
    }
    if (errno != 0)
        absent = 0;
    closedir(folder);
    return absent;
}

// 1 = a complete matching copy is available, 0 = not cached, -1 = source absent.
// Never truncate or remove an existing destination, even if it differs from the
// server's copy. A failed new write removes only the file created by this call.
static int lngCopyFile(const char *src, const char *dir, const char *fileName, int maxSize)
{
    char dst[256];
    int n = snprintf(dst, sizeof(dst), "%s%s", dir, fileName);
    if (n <= 0 || n >= (int)sizeof(dst))
        return 0;
    int in = lngCacheOpenRead(src);
    if (in < 0)
        return errno == ENOENT ? -1 : 0;
    off_t sourceSize = lseek(in, 0, SEEK_END);
    int size = sourceSize > 0 && sourceSize <= maxSize ? (int)sourceSize : 0;
    char *data = size > 0 && size <= maxSize ? (char *)malloc(size) : NULL;
    int ok = data != NULL && lseek(in, 0, SEEK_SET) == 0 && lngCacheRead(in, data, size);
    close(in);
    if (!ok) {
        free(data);
        return 0;
    }

    int existing = lngCacheOpenRead(dst);
    if (existing >= 0) {
        // An identical cache is already good, including on a full card.
        ok = lngCacheMatches(existing, data, size);
        close(existing);
        free(data);
        return ok;
    }
    if (!lngCacheHasRoom(dir, size) || !lngCacheAbsent(dir, fileName)) {
        free(data);
        return 0;
    }
    lngCacheNormalize(dst);
    // Check absence above too: not every PS2 filesystem enforces O_EXCL.
    int out = open(dst, O_WRONLY | O_CREAT | O_EXCL, 0666);
    ok = out >= 0;
    if (out >= 0) {
        for (int done = 0; ok && done < size;) {
            int count = write(out, data + done, size - done);
            if (count <= 0)
                ok = 0;
            else
                done += count;
        }
        if (close(out) < 0)
            ok = 0;
        if (ok) {
            // Read back the new file, as the File Manager does on memory cards.
            int check = lngCacheOpenRead(dst);
            ok = check >= 0 && lngCacheMatches(check, data, size) && syncPfs(dst) == 0;
            if (check >= 0)
                close(check);
        }
        if (!ok)
            unlink(dst);
    }
    free(data);
    return ok;
}

static int lngCacheDir(const char *path, char *dir, size_t size)
{
    if (path == NULL || path[0] == '\0')
        return 0;
    // Only the settings/boot directories on supported storage paths. Never
    // cache to an SMB/UDPFS share; mass may represent a BDM-backed network disk.
    if (strncmp(path, "mc0:", 4) && strncmp(path, "mc1:", 4) &&
        strncmp(path, "mass", 4) && strncmp(path, "mmce", 4) &&
        strncmp(path, "pfs", 3))
        return 0;
    size_t len = strlen(path);
    int n = snprintf(dir, size, "%s%s", path, (path[len - 1] == '/' || path[len - 1] == ':') ? "" : "/");
    return n > 0 && (size_t)n < size;
}

int lngNeedsLocalCopy(int langID)
{
    host::ui().lock();
    int needs = langID > 0 && langID <= nLanguages && languages[langID - 1].sourcePriority == 0;
    host::ui().unlock();
    return needs;
}

int lngLocalCopyHasFont(int langID)
{
    char path[256], name[96];
    host::ui().lock();
    if (langID <= 0 || langID > nLanguages) {
        host::ui().unlock();
        return 0;
    }
    int n = snprintf(path, sizeof(path), "%s", languages[langID - 1].filePath);
    int len = snprintf(name, sizeof(name), "%s", languages[langID - 1].name);
    host::ui().unlock();
    if (n <= 0 || n >= (int)sizeof(path) || len <= 0 || len >= (int)sizeof(name))
        return 0;
    char *slash = strrchr(path, '/');
    if (slash == NULL)
        slash = strrchr(path, '\\');
    if (slash == NULL)
        slash = strrchr(path, ':');
    if (slash == NULL)
        return 0;
    static const char *const exts[] = {"ttf", "otf"};
    int room = (int)(sizeof(path) - (slash + 1 - path));
    for (unsigned int i = 0; i < 2; i++) {
        if (snprintf(slash + 1, room, "font_%s.%s", name, exts[i]) >= room)
            return 0;
        int fd = lngCacheOpenRead(path);
        if (fd >= 0) {
            close(fd);
            return 1;
        }
    }
    return 0;
}

int lngKeepLocalCopy(int langID, int copyFont)
{
    char src[256], name[96];
    host::ui().lock();
    if (langID <= 0 || langID > nLanguages) {
        host::ui().unlock();
        return LNG_CACHE_FAILED;
    }
    int fromDevice = languages[langID - 1].sourcePriority == 0;
    int n = snprintf(src, sizeof(src), "%s", languages[langID - 1].filePath);
    int nameLen = snprintf(name, sizeof(name), "%s", languages[langID - 1].name);
    host::ui().unlock();
    if (!fromDevice)
        return LNG_CACHE_OK;
    if (n <= 0 || n >= (int)sizeof(src) || nameLen <= 0 || nameLen >= (int)sizeof(name))
        return LNG_CACHE_FAILED;

    char dir[256] = {0}, fileName[112];
    snprintf(fileName, sizeof(fileName), "lang_%s.lng", name);
    // The only automatic fallback is beside the ELF: boot discovery already
    // scans it. Never start another device or write to an arbitrary card.
    if (!lngCacheDir(configGetHomePath(), dir, sizeof(dir)) ||
        lngCopyFile(src, dir, fileName, 256 * 1024) != 1) {
        char first[256];
        snprintf(first, sizeof(first), "%s", dir);
        if (!lngCacheDir(gBootDir, dir, sizeof(dir)) || !strcmp(first, dir) ||
            lngCopyFile(src, dir, fileName, 256 * 1024) != 1)
            return LNG_CACHE_FAILED;
    }

    if (!copyFont)
        return LNG_CACHE_OK; // user explicitly chose a text-only cache

    char *slash = strrchr(src, '/');
    if (slash == NULL)
        slash = strrchr(src, '\\');
    if (slash == NULL)
        slash = strrchr(src, ':');
    if (slash == NULL)
        return LNG_CACHE_FONT_MISSING;
    // Follow the loader's font precedence. Do not assume a supplied font is
    // unnecessary: the built-in font does not cover every language.
    static const char *const exts[] = {"ttf", "otf"};
    for (unsigned int i = 0; i < 2; i++) {
        snprintf(fileName, sizeof(fileName), "font_%s.%s", name, exts[i]);
        int room = (int)(sizeof(src) - (slash + 1 - src));
        if (snprintf(slash + 1, room, "%s", fileName) >= room)
            return LNG_CACHE_FONT_MISSING;
        int copied = lngCopyFile(src, dir, fileName, 1024 * 1024);
        if (copied == 1)
            return LNG_CACHE_OK;
        if (copied == 0)
            return LNG_CACHE_FONT_MISSING;
    }
    return LNG_CACHE_OK; // no matching custom font exists
}

int lngGetGuiValue(void)
{
    return guiLangID;
}

int lngFindGuiID(const char *lang)
{
    if (lang) {
        int i = 0;
        for (; i < nLanguages; i++) {
            if (strcasecmp(languages[i].name, lang) == 0)
                return i + 1; // shift for Gui id
        }
    }
    return 0;
}

char **lngGetGuiList(void)
{
    return guiLangNames;
}

char *lngGetFilePath(int langID)
{
    language_t *currLang = &languages[langID - 1];
    char *path = currLang->filePath;

    return path;
}
