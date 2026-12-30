#include <new>
#include "include/host.h"
#include "include/opl.h"
#include "include/lang.h"
#include "include/gui.h"
#include "include/appsupport.h"
#include "include/themes.h"
#include "include/system.h"
#include "include/elfldr_args.h"
#include "include/ioman.h"
#include "include/util.h"

#include "include/bdmsupport.h"
#include "include/ethsupport.h"
#include "include/vcdsupport.h"
#include "include/cuesupport.h"
#include "include/hddsupport.h"
#include "include/texcache.h"
#include "include/textures.h"
#include "include/libview.h"
#include "include/gamesource.h"
#include "include/appsource.h"

#include <errno.h>

// forward declaration (stays a free helper: update() hands it the temporary discovery list)
static void appFreeLinkedList(struct app_info_linked *appsLinkedList);

static int appTitleIsPs1Elf(const char *title)
{
    int i;

    if (title == NULL)
        return 0;
    for (i = 0; title[i] != '\0'; i++) {
        if (title[i] == '[' && title[i + 1] != '\0' && title[i + 2] != '\0' &&
            title[i + 3] != '\0' && title[i + 4] != '\0' &&
            (title[i + 1] == 'P' || title[i + 1] == 'p') &&
            (title[i + 2] == 'S' || title[i + 2] == 's') && title[i + 3] == '1' && title[i + 4] == ']')
            return 1;
    }
    return 0;
}

static int appIsAlnum(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

int appTitleIsSecondaryDisc(const char *title)
{
    if (title == NULL || title[0] == '\0')
        return 0;

    static const struct
    {
        const char *word;
        int requireBracket;
    } tokens[] = {
        {"disc", 0},
        {"disk", 0},
        {"cd", 1},
    };
    for (unsigned t = 0; t < sizeof(tokens) / sizeof(tokens[0]); t++) {
        const size_t wlen = strlen(tokens[t].word);
        for (const char *p = title; *p != '\0'; p++) {
            if (tokens[t].requireBracket) {
                if (p == title || (p[-1] != '(' && p[-1] != '['))
                    continue;
            } else if (p != title && appIsAlnum(p[-1])) {
                continue;
            }
            if (strncasecmp(p, tokens[t].word, wlen) != 0)
                continue;
            const char *d = p + wlen;
            if (!tokens[t].requireBracket && *d != ' ' && *d != '#' && *d != '_' && *d != '-' && *d != '.')
                continue;
            while (*d == ' ' || *d == '_' || *d == '-' || *d == '.')
                d++;
            if (*d == '#') {
                d++;
                while (*d == ' ')
                    d++;
            }
            if (*d < '0' || *d > '9')
                continue;
            int num = 0;
            while (*d >= '0' && *d <= '9') {
                if (num < 1000)
                    num = num * 10 + (*d - '0');
                d++;
            }
            if (*d != '\0' && appIsAlnum(*d))
                continue;
            if (num >= 2)
                return 1;
        }
    }
    return 0;
}

int AppSource::appVisibleToMaster(item_list_t *itemList, int id)
{
    // Favorites owns a shallow forced-view proxy and stores master discovery ids, not whichever
    // filtered APPS row number happens to be visible today.
    if (itemList != NULL && itemList->viewOverride != ITEM_VIEW_NATIVE)
        return (id >= 0 && id < appItemCount) ? id : -1;
    return (appVisibleIds != NULL && id >= 0 && id < appVisibleCount) ? appVisibleIds[id] : -1;
}

int AppSource::appRebuildVisibleList(void)
{
    int i, view;

    free(appVisibleIds);
    appVisibleIds = NULL;
    appVisibleCount = 0;
    if (appsList == NULL || appItemCount <= 0)
        return 0;

    appVisibleIds = static_cast<int*>(malloc(appItemCount * sizeof(*appVisibleIds)));
    if (appVisibleIds == NULL)
        return 0;

    view = host::library().viewActive(APP_MODE);
    for (i = 0; i < appItemCount; i++) {
        if (gAppsHideMultiDisc && appTitleIsSecondaryDisc(appsList[i].title))
            continue;
        int tagged = appTitleIsPs1Elf(appsList[i].title);
        if (view == LIB_VIEW_MIXED || (view == LIB_VIEW_PS1_ELF && tagged) || (view == LIB_VIEW_ISO && !tagged))
            appVisibleIds[appVisibleCount++] = i;
    }
    return appVisibleCount;
}

struct config_value_t *AppSource::appGetConfigValue(int id)
{
    if (configApps == NULL)
        return NULL;
    config_value_t *cur = configApps->entries();

    while (id-- && cur != NULL) {
        cur = cur->next;
    }

    return cur;
}

static char *appGetELFName(char *name)
{
    // Looking for the ELF name
    char *pos = strrchr(name, '/');
    if (!pos)
        pos = strrchr(name, ':');
    if (pos) {
        return pos + 1;
    }

    return name;
}

static float appGetELFSize(char *path)
{
    int fd, size;
    float bytesInMiB = 1048576.0f;

    fd = open(path, O_RDONLY);
    if (fd < 0) {
        LOG("Failed to open APP %s\n", path);
        return 0.0f;
    }

    size = getFileSize(fd);
    close(fd);

    // Return size in MiB
    return (size / bytesInMiB);
}

static char *appGetBoot(char *device, int max, char *path)
{
    char *pos;

    // Looking for the boot device & filename from the path
    pos = strrchr(path, ':');
    if (pos != NULL) {
        int len = (int)(pos + 1 - path);
        if (len + 1 > max)
            len = max - 1;
        strncpy(device, path, len);
        device[len] = '\0';
    }

    return appGetELFName(path);
}

static const char *appBasename(const char *path)
{
    const char *p1, *p2, *p3, *last;

    if (path == NULL || path[0] == '\0')
        return "";

    p1 = strrchr(path, '/');
    p2 = strrchr(path, '\\');
    p3 = strrchr(path, ':');
    last = p1;
    if (p2 != NULL && (last == NULL || p2 > last))
        last = p2;
    if (p3 != NULL && (last == NULL || p3 > last))
        last = p3;
    return (last != NULL) ? last + 1 : path;
}

// POPSTARTER SMB selector detection for APPS: APPS -> SB.<game>.ELF
// Uses VCD_PREFIX_SMB. Handles '/', '\\' and ':' separators locally so
// smb0:\POPS\SB.Game.ELF is recognized without changing the generic
// appGetELFName() semantics for other callers.
static int appIsPopstarterSmb(const char *startup)
{
    const char *base = appBasename(startup);

    if (base[0] == '\0')
        return 0;
    if (strncasecmp(base, VCD_PREFIX_SMB, strlen(VCD_PREFIX_SMB)) != 0)
        return 0;
    size_t len = strlen(base);
    size_t pre = strlen(VCD_PREFIX_SMB);
    if (len <= pre + 4)
        return 0;
    const char *dot = strrchr(base, '.');
    if (dot == NULL || strcasecmp(dot, ".ELF") != 0)
        return 0;
    return 1;
}

static int appIsPopstarterElf(const char *filename, const char *title)
{
    const char *base;
    (void)title;

    if (filename != NULL && appIsPopstarterSmb(filename))
        return 1;

    // [PS1] is only an Apps/PS1ELF shelf tag. It is not proof that the executable is POPSTARTER:
    // an ordinary ELF may be categorized there and must retain the normal Apps IOP-reset question.
    // Keep title in the signature for the existing host-test/helper contract, but executable form
    // alone decides whether this launch is exempt from the prompt.
    base = appBasename(filename);
    if (base[0] != '\0') {
        if (strcasecmp(base, "POPSTARTER.ELF") == 0)
            return 1;
        if (!strncasecmp(base, "XX.", 3) ||
            !strncasecmp(base, "SB.", 3) ||
            !strncasecmp(base, "EL.", 3) ||
            !strncasecmp(base, "SM.", 3)) {
            const char *dot = strrchr(base, '.');
            if (dot != NULL && strcasecmp(dot, ".ELF") == 0)
                return 1;
        }
    }

    return 0;
}

static int appGetRebootIopConfig(config_set_t *configSet)
{
    struct config_value_t *val;

    if (configSet == NULL)
        return -1;

    for (val = configSet->entries(); val != NULL; val = val->next) {
        if (strcasecmp(val->key, "REBOOTIOP") == 0 || strcasecmp(val->key, "REBOOT_IOP") == 0) {
            if (strcasecmp(val->val, "YES") == 0 ||
                strcasecmp(val->val, "1") == 0 ||
                strcasecmp(val->val, "TRUE") == 0 ||
                strcasecmp(val->val, "ON") == 0)
                return 1;
            if (strcasecmp(val->val, "NO") == 0 ||
                strcasecmp(val->val, "0") == 0 ||
                strcasecmp(val->val, "FALSE") == 0 ||
                strcasecmp(val->val, "OFF") == 0)
                return 0;
            return -1;
        }
    }

    return -1;
}

// HANDOFFPATH=LEGACY|TYPED in the app's cfg (HANDOFF_PATH also accepted): the device spelling in the
// argv[0] this app receives. APP_HANDOFF_* on a recognised value, -1 (follow the global setting) otherwise.
static int appGetHandoffPathConfig(config_set_t *configSet)
{
    struct config_value_t *val;

    if (configSet == NULL)
        return -1;

    for (val = configSet->entries(); val != NULL; val = val->next) {
        if (strcasecmp(val->key, "HANDOFFPATH") == 0 || strcasecmp(val->key, "HANDOFF_PATH") == 0) {
            if (strcasecmp(val->val, "LEGACY") == 0 || strcasecmp(val->val, "MASS") == 0 || strcasecmp(val->val, "0") == 0)
                return APP_HANDOFF_LEGACY;
            if (strcasecmp(val->val, "TYPED") == 0 || strcasecmp(val->val, "1") == 0)
                return APP_HANDOFF_TYPED;
            return -1;
        }
    }

    return -1;
}

// The argv[0] an ELF app on a BDM device receives. Legacy: normFilename itself (mass<N>:/...). Typed: the
// same path spelled with the device's typed root (usb0:, ata0:, ilink0:, mx4sio0:), so an app that reads
// "mass" as "USB" and loads only a USB stack is told which device it is really on. The load path is always
// normFilename: RiptOPL mounts nothing under a typed name, and the child loader reads the ELF through the
// live mass<N>: mount BEFORE any IOP reset. Falls back to the legacy spelling when the device has no typed
// name (udp, cf) or the slot cannot be read, so a launch never fails for the sake of the spelling.
static const char *appChooseHandoffArgv0(int handoff, const char *normFilename, char *typedBuf, size_t typedSize)
{
    // POPSTARTER reads argv[0] as its own selector and loads its own older drivers, so it always gets the legacy spelling.
    if (handoff == APP_HANDOFF_TYPED && !appIsPopstarterElf(normFilename, NULL) &&
        bdmBuildTypedHandoffPath(normFilename, typedBuf, (int)typedSize)) {
        LOG("[APPS] handoff argv0=%s (typed) load=%s\n", typedBuf, normFilename);
        return typedBuf;
    }
    LOG("[APPS] handoff argv0=%s (legacy) load=%s\n", normFilename, normFilename);
    return normFilename;
}

#ifdef __OPLDIAG
// Ember probe (docs/EMBER-INTEGRATION-PLAN.md Phase 0): does this APPS boot path name an ember.elf?
// Basename match only, case-insensitively -- FAT is case-insensitive and Ember's install folder is
// the user's to name. Separator handling mirrors appIsPopstarterSmb above so smb0:\EMBER\ember.elf
// is recognised too, without changing appGetELFName()'s semantics for other callers.
static int appIsEmberElf(const char *startup)
{
    const char *base = appBasename(startup);

    if (base[0] == '\0')
        return 0;

    return strcasecmp(base, EMBER_ELF_NAME) == 0;
}
#endif

static unsigned int appHashStartup(const char *value)
{
    unsigned int hash = 5381;

    while (value != NULL && *value != '\0') {
        hash = ((hash << 5) + hash) ^ (unsigned char)*value;
        value++;
    }

    return hash;
}

// Canonical-identity comparison for APP dedup (#253). Identity is the resolved startup (the full
// ELF path incl. its concrete device prefix) -- NEVER the title: two distinct APPs may share a
// title, and one APP may have two titles (conf_apps.cfg key vs title.cfg). `mass:`/`mass?:` legacy
// forms are already resolved to a concrete massN: by appSetResolvedStartup, so the slot prefix also
// keeps the same relative path on two DIFFERENT physical devices distinct. Compared equal here:
// '/' vs '\\', repeated separators, trailing separators, and case (the BDM filesystems OPL scans
// apps from are FAT/exFAT -- case-insensitive; a case-differing pair on a case-sensitive fs would
// have to collide on device+path in every other respect, which does not occur in practice).
static int appStartupKeyEqual(const char *a, const char *b)
{
    if (a == NULL || b == NULL)
        return 0;
    // An empty startup is NOT an identity: it marks a record whose ELF path could not be resolved
    // (e.g. a conf_apps.cfg line with an empty value), and appBuildArtLookup already skips such
    // records as identity-less. Two of them must never merge -- one would silently vanish from the
    // list (CodeRabbit review of #255).
    if (a[0] == '\0' || b[0] == '\0')
        return 0;

    for (;;) {
        char ca = *a;
        char cb = *b;

        if (ca == '\\')
            ca = '/';
        if (cb == '\\')
            cb = '/';
        if (ca >= 'A' && ca <= 'Z')
            ca += 'a' - 'A';
        if (cb >= 'A' && cb <= 'Z')
            cb += 'a' - 'A';
        if (ca != cb)
            return 0;
        if (ca == '\0')
            return 1;
        a++;
        b++;
        if (ca == '/') {
            // Collapse separator runs; a trailing run is consumed here too, so the loop's next
            // iteration compares '\0' against '\0' -- trailing separators never differentiate.
            while (*a == '/' || *a == '\\')
                a++;
            while (*b == '/' || *b == '\\')
                b++;
        }
    }
}

// Drop duplicate discoveries from the freshly built appsList (#253: the same APP listed several
// times). The list is [legacy conf_apps.cfg entries...][scanned title.cfg entries...]; one APP
// present in BOTH channels (the normal migration path from conf_apps.cfg to per-app title.cfg)
// otherwise appears twice. First occurrence wins: order-stable, and because legacy entries sort
// first, only SCANNED records are ever dropped -- legacy records keep their indices, preserving the
// "legacy id <-> conf_apps.cfg node position" mapping appGetConfigValue relies on, the user's
// conf_apps.cfg edits, and the title that Favourites records bind to. A scanned duplicate still
// donates its argv1 (title.cfg-only metadata) to an empty-handed legacy survivor. Legacy-vs-legacy
// collisions (two conf_apps.cfg keys pointing at the same ELF) are KEPT: dropping one would shift
// the config-node mapping, and a duplicated hand-edited entry is the user's own data.
void AppSource::appDedupList(void)
{
    appDroppedCount = 0;
    if (appsList == NULL || appItemCount <= 1)
        return;

    int kept = 0;
    for (int i = 0; i < appItemCount; i++) {
        int dup = -1;
        for (int j = 0; j < kept; j++) {
            if (appStartupKeyEqual(appsList[j].startup, appsList[i].startup)) {
                dup = j;
                break;
            }
        }
        if (dup >= 0 && !appsList[i].legacy) {
            appDroppedCount++;
            LOG("APPSUPPORT dedup: dropping scanned '%s' (%s) -- already listed as '%s' (%s)\n",
                appsList[i].title, appsList[i].startup, appsList[dup].title, appsList[dup].startup);
            if (appsList[dup].argv1[0] == '\0' && appsList[i].argv1[0] != '\0') {
                strncpy(appsList[dup].argv1, appsList[i].argv1, APP_ARGV1_MAX + 1);
                appsList[dup].argv1[APP_ARGV1_MAX] = '\0';
            }
            continue;
        }
        if (kept != i)
            memcpy(&appsList[kept], &appsList[i], sizeof(app_info_t));
        kept++;
    }
    appItemCount = kept;
}

// #253 diagnostics: write every entry's resolved identity to <config home>/apps-dump.txt so a
// reporter's file answers "which two prefixes did this app come in through" without a serial
// cable. DIAGNOSTIC BUILDS ONLY (OPLDIAG) -- it writes a file into the config home, which is a
// device root, and no display setting should be able to cause that.
#ifdef __OPLDIAG
void AppSource::appDumpDiscovery(void)
{
    char path[300];
    FILE *f;

    snprintf(path, sizeof(path), "%sapps-dump.txt", configGetDir());
    f = fopen(path, "w");
    if (f == NULL) {
        LOG("APPSUPPORT unable to write %s\n", path);
        return;
    }
    fprintf(f, "# RiptOPL app discovery dump: %d apps, %d duplicate(s) dropped by dedup\n", appItemCount, appDroppedCount);
    fprintf(f, "# [index] [source] title | path | boot | resolved startup\n");
    for (int i = 0; appsList != NULL && i < appItemCount; i++) {
        fprintf(f, "%3d [%s] %s | %s | %s | %s\n",
                i, appsList[i].legacy ? "legacy" : "scan", appsList[i].title,
                appsList[i].path, appsList[i].boot, appsList[i].startup);
    }
    // Claim success only when the whole file is confirmed on disk -- the same
    // evidence-over-status-codes rule as the config save path (#245).
    if (fclose(f) == 0)
        LOG("APPSUPPORT discovery dump written to %s\n", path);
    else
        LOG("APPSUPPORT discovery dump write FAILED on close: %s\n", path);
}
#endif


const char *AppSource::appBuildStartupPath(const char *path, const char *boot)
{
    if (path[0] != '\0') {
        const char *leaf = appGetELFName((char *)path);
        if (strcmp(path, boot) == 0 || (leaf != path && strcmp(leaf, boot) == 0))
            return path;

        snprintf(appStartupPath, sizeof(appStartupPath), "%s/%s", path, boot);
        return appStartupPath;
    }

    return boot;
}

const char *AppSource::appResolveLegacyMassStartup(const char *startup)
{
    int fd;
    const char *suffix;

    if (startup == NULL)
        return NULL;

    if (strncmp(startup, "mass?:", 6) == 0)
        suffix = startup + 6;
    else if (strncmp(startup, "mass:", 5) == 0)
        suffix = startup + 5;
    else
        return startup;

    for (int i = 0; i < MAX_BDM_DEVICES; i++) {
        snprintf(appResolvedStartupPath, sizeof(appResolvedStartupPath), "mass%d:%s", i, suffix);

        fd = open(appResolvedStartupPath, O_RDONLY);
        if (fd >= 0) {
            close(fd);
            return appResolvedStartupPath;
        }
    }

    return startup;
}

static void appSetArtSource(app_info_t *app)
{
    char *artLookup;

    if (app == NULL)
        return;

    app->artDevice[0] = '\0';
    app->artLookup[0] = '\0';
    app->artMode = -1;

    if (app->startup[0] == '\0')
        return;

    artLookup = appGetBoot(app->artDevice, sizeof(app->artDevice), app->startup);
    if (artLookup != NULL) {
        strncpy(app->artLookup, artLookup, APP_BOOT_MAX + 1);
        app->artLookup[APP_BOOT_MAX] = '\0';
    }

    if (app->artDevice[0] != '\0')
        app->artMode = host::app().pathToMode(app->artDevice);
}

void AppSource::appSetResolvedStartup(app_info_t *app)
{
    const char *startup;

    if (app == NULL) {
        return;
    }

    startup = appResolveLegacyMassStartup(appBuildStartupPath(app->path, app->boot));
    if (startup == NULL) {
        app->startup[0] = '\0';
        appSetArtSource(app);
        return;
    }

    strncpy(app->startup, startup, APP_STARTUP_MAX);
    app->startup[APP_STARTUP_MAX] = '\0';
    appSetArtSource(app);
}

void AppSource::appFreeArtLookup(void)
{
    if (appArtLookupTable != NULL) {
        free(appArtLookupTable);
        appArtLookupTable = NULL;
    }

    appArtLookupTableSize = 0;
}

int AppSource::appBuildArtLookup(void)
{
    int size;

    appFreeArtLookup();

    if (appsList == NULL || appItemCount <= 0)
        return 0;

    size = 1;
    while (size < appItemCount * 2)
        size <<= 1;

    if (size < 2)
        size = 2;

    appArtLookupTable = static_cast<int*>(malloc(size * sizeof(int)));
    if (appArtLookupTable == NULL)
        return -1;

    for (int i = 0; i < size; i++)
        appArtLookupTable[i] = -1;

    for (int i = 0; i < appItemCount; i++) {
        unsigned int slot;

        if (appsList[i].startup[0] == '\0')
            continue;

        slot = appHashStartup(appsList[i].startup) & (size - 1);
        while (appArtLookupTable[slot] != -1)
            slot = (slot + 1) & (size - 1);

        appArtLookupTable[slot] = i;
    }

    appArtLookupTableSize = size;
    return 0;
}

app_info_t *AppSource::appLookupByStartup(const char *startup)
{
    if (startup == NULL || appsList == NULL)
        return NULL;

    if (appArtLookupTable != NULL && appArtLookupTableSize > 0) {
        unsigned int slot = appHashStartup(startup) & (appArtLookupTableSize - 1);

        while (appArtLookupTable[slot] != -1) {
            int index = appArtLookupTable[slot];

            if (!strcmp(appsList[index].startup, startup))
                return &appsList[index];

            slot = (slot + 1) & (appArtLookupTableSize - 1);
        }
    }

    for (int i = 0; i < appItemCount; i++) {
        if (!strcmp(appsList[i].startup, startup))
            return &appsList[i];
    }

    return NULL;
}

static AppSource *appInstance()
{
    static AppSource *instance = NULL;
    alignas(AppSource) static unsigned char storage[sizeof(AppSource)];

    if (instance == NULL)
        instance = new (storage) AppSource();
    return instance;
}


AppSource::AppSource()
    : GameSource(APP_MODE, -1, MODE_FLAG_NO_COMPAT | MODE_FLAG_NO_UPDATE, MENU_MIN_INACTIVE_FRAMES, APP_MODE_UPDATE_DELAY, GameSource::OMIT_PREFIX | GameSource::OMIT_GAME | GameSource::OMIT_CHECK_VMC | GameSource::CAP_ROW_VIEW | GameSource::CAP_SOURCE_ID)
{
}

void AppSource::init(item_list_t *itemList)
{
    LOG("APPSUPPORT Init\n");
    appForceUpdate = 1;
    delay = gArtDelay;
    if (configApps != NULL)
        configFree(configApps);
    configApps = host::app().legacyAppsConfig();
    appsList = NULL;
    appVisibleIds = NULL;
    appVisibleCount = 0;
    appViewOnlyUpdate = 0;
    enabled = 1;
}

item_list_t *appGetObject(int initOnly)
{
    if (initOnly && !(*appInstance()).enabled)
        return NULL;
    return &(*appInstance());
}

// The device an app's picture is read from (texcache's SIO2 test): the Apps Art Source device when one is
// chosen (its first page while it is not up yet), else the app's own device. Never starts anything.
#define APP_ART_SOURCE_PENDING -2 // appArtSourceMode: the chosen device is not up yet
static int appArtSourceMode(int startIfNeeded);
static int appArtSourceModes(int pick, int *modes);

int appGetArtMode(const char *startup, int *chosen)
{
    app_info_t *app = (*appInstance()).appLookupByStartup(startup);

    if (chosen != NULL)
        *chosen = 0;
    if (app == NULL)
        return -1;

    int mode = appArtSourceMode(0);
    if (chosen != NULL)
        *chosen = mode != -1;
    if (mode == APP_ART_SOURCE_PENDING) {
        int modes[BDM_MODE_COUNT];
        if (appArtSourceModes(gAppsArtSource, modes) > 0)
            return modes[0];
    }
    if (mode >= 0)
        return mode;
    return app->artMode;
}

int AppSource::needsUpdate(item_list_t *itemList)
{
    int update, viewChanged;

    update = 0;
    if (appForceUpdate) {
        appForceUpdate = 0;
        update = 1;
    }
    if (host::app().shouldAppsUpdate())
        update = 1;

    viewChanged = host::library().consumeDirty(APP_MODE);
    if (viewChanged && !update) {
        appViewOnlyUpdate = 1;
        return 1;
    }
    appViewOnlyUpdate = 0;

    if (update) {
        if (configApps != NULL)
            configFree(configApps);
        configApps = host::app().legacyAppsConfig();
    }

    return update;
}

int AppSource::addAppsLegacyList(struct app_info_linked **appsLinkedList)
{
    config_value_t *cur;
    struct app_info_linked *app;
    int count;

    if (configApps == NULL)
        return 0;

    configClear(configApps);
    configRead(configApps);

    count = 0;
    cur = configApps->entries();
    while (cur != NULL) {
        if (*appsLinkedList == NULL) {
            app = static_cast<app_info_linked*>(malloc(sizeof(struct app_info_linked)));
            if (app != NULL) {
                app->next = NULL;
                *appsLinkedList = app;
            }
        } else {
            app = static_cast<app_info_linked*>(malloc(sizeof(struct app_info_linked)));
            if (app != NULL) {
                app->next = *appsLinkedList;
                *appsLinkedList = app;
            }
        }

        if (app == NULL) {
            LOG("APPSUPPORT unable to allocate memory.\n");
            break;
        }

        strncpy(app->app.title, cur->key, APP_TITLE_MAX + 1);
        app->app.title[APP_TITLE_MAX] = '\0';

        // Split the boot filename from the path.
        const char *elfname = appGetELFName(cur->val);
        if (elfname != cur->val) {
            strncpy(app->app.boot, elfname, APP_BOOT_MAX + 1);
            app->app.boot[APP_BOOT_MAX] = '\0';

            int pathlen = (int)(elfname - cur->val) - 1;
            if (cur->val[pathlen] == ':') // Discard only '/'.
                pathlen++;
            if (pathlen > APP_PATH_MAX)
                pathlen = APP_PATH_MAX;
            strncpy(app->app.path, cur->val, pathlen);
            app->app.path[pathlen] = '\0';
        } else {
            // Cannot split boot filename from the path, somehow.
            strncpy(app->app.boot, cur->val, APP_BOOT_MAX + 1);
            app->app.boot[APP_BOOT_MAX] = '\0';
            strncpy(app->app.path, cur->val, APP_PATH_MAX + 1);
            app->app.path[APP_PATH_MAX] = '\0';
        }

        app->app.legacy = 1;
        appSetResolvedStartup(&app->app);
        count++;
        cur = cur->next;
    }

    return count;
}

static int appScanCallback(const char *path, config_set_t *appConfig, void *arg)
{
    struct app_info_linked **appsLinkedList = (struct app_info_linked **)arg;
    struct app_info_linked *app;
    const char *title, *boot, *argv1;

    if (configGetStr(appConfig, APP_CONFIG_TITLE, &title) != 0 && configGetStr(appConfig, APP_CONFIG_BOOT, &boot) != 0) {
        if (*appsLinkedList == NULL) {
            app = static_cast<app_info_linked*>(malloc(sizeof(struct app_info_linked)));
            if (app != NULL) {
                app->next = NULL;
                *appsLinkedList = app;
            }
        } else {
            app = static_cast<app_info_linked*>(malloc(sizeof(struct app_info_linked)));
            if (app != NULL) {
                app->next = *appsLinkedList;
                *appsLinkedList = app;
            }
        }

        if (app == NULL) {
            LOG("APPSUPPORT unable to allocate memory.\n");
            return -1;
        }

        strncpy(app->app.title, title, APP_TITLE_MAX + 1);
        app->app.title[APP_TITLE_MAX] = '\0';
        strncpy(app->app.boot, boot, APP_BOOT_MAX + 1);
        app->app.boot[APP_BOOT_MAX] = '\0';
        strncpy(app->app.path, path, APP_PATH_MAX + 1);
        app->app.path[APP_PATH_MAX] = '\0';
        if (configGetStr(appConfig, APP_CONFIG_ARGV1, &argv1) != 0) {
            strncpy(app->app.argv1, argv1, APP_ARGV1_MAX + 1);
            app->app.argv1[APP_ARGV1_MAX] = '\0';
        } else
            app->app.argv1[0] = '\0';
        app->app.legacy = 0;
        (*appInstance()).appSetResolvedStartup(&app->app);
        return 0;
    } else {
        LOG("APPSUPPORT item has no boot/title.\n");
        return 1;
    }
}

int AppSource::update(item_list_t *itemList)
{
    struct app_info_linked *appsLinkedList;
    struct app_info_linked *appsLinkedListHead;

    if (appViewOnlyUpdate) {
        appViewOnlyUpdate = 0;
        return appRebuildVisibleList();
    }

    /* Drain any in-flight art worker requests that reference appsList /
     * appArtLookupTable before freeing them; without this the art worker
     * thread (gArtThreadId) can race against the free/realloc below via
     * appGetImage -> appLookupByStartup (use-after-free / data race). */
    cacheAbortMmceImageLoadsTimed(500);
    (void)cacheCancelPendingImageLoadsTimed(500);

    appFreeList();

    appsLinkedList = NULL;

    // Get legacy apps list first, so it is possible to use appGetConfigValue(id).
    appItemCount += addAppsLegacyList(&appsLinkedList);

    // Scan devices for apps.
    appItemCount += host::app().scanApps(&appScanCallback, &appsLinkedList);
    appsLinkedListHead = appsLinkedList;

    // Generate apps list
    if (appItemCount > 0) {
        appsList = static_cast<app_info_t*>(malloc(appItemCount * sizeof(app_info_t)));

        if (appsList != NULL) {
            int i;
            struct app_info_linked *app = appsLinkedList;

            for (i = 0; app != NULL; i++, app = app->next) // appsLinkedList contains items in reverse order.
                memcpy(&appsList[appItemCount - i - 1], &app->app, sizeof(app_info_t));

            // One APP discoverable through both channels (conf_apps.cfg + device-scanned title.cfg)
            // must appear ONCE (#253). Runs before the art table is built so its startup hashes map
            // to the deduped rows.
            appDedupList();
        } else {
            LOG("APPSUPPORT unable to allocate memory.\n");
            appItemCount = 0;
        }
    }

    // #253 diagnostics: with debug enabled, dump every entry's resolved identity so a
    // reporter's file answers "which two prefixes did this app come in through" without a
    // serial cable. Tiny text file at the config home, rewritten each rebuild -- including
    // the zero-app rebuild, or a stale dump would outlive the truth (CodeRabbit #262).
    // Diagnostic builds ONLY. This used to key off gEnableDebug, which is the user-facing debug
    // COLOURS toggle -- so turning that on silently started writing apps-dump.txt into the config
    // home (a device root) on every list rebuild. A display setting must not create files on the
    // user's card; OPLDIAG is the axis that exists for diagnostics now.
#ifdef __OPLDIAG
    appDumpDiscovery();
#endif

    if (appBuildArtLookup() < 0)
        LOG("APPSUPPORT unable to allocate art lookup table.\n");

    appFreeLinkedList(appsLinkedListHead);

    appRebuildVisibleList();

    LOG("APPSUPPORT %d apps loaded\n", appItemCount);

    return appVisibleCount;
}

static void appFreeLinkedList(struct app_info_linked *appsLinkedList)
{
    while (appsLinkedList != NULL) {
        struct app_info_linked *appNext = appsLinkedList->next;
        free(appsLinkedList);
        appsLinkedList = appNext;
    }
}

void AppSource::appFreeList(void)
{
    appFreeArtLookup();

    if (appsList != NULL) {
        free(appsList);
        appsList = NULL;
    }

    free(appVisibleIds);
    appVisibleIds = NULL;
    appVisibleCount = 0;

    appItemCount = 0;
}

int AppSource::count(item_list_t *itemList)
{
    return itemList != NULL && itemList->viewOverride != ITEM_VIEW_NATIVE ? appItemCount : appVisibleCount;
}

char *AppSource::name(item_list_t *itemList, int id)
{
    id = appVisibleToMaster(itemList, id);
    return id >= 0 ? appsList[id].title : const_cast<char *>("");
}

int AppSource::nameLength(item_list_t *itemList, int id)
{
    return CONFIG_KEY_NAME_LEN;
}

/* appGetItemStartup() is called to get the startup path for display & for the art assets.
   The path is used immediately, before a subsequent call to appGetItemStartup(). */
char *AppSource::startup(item_list_t *itemList, int id)
{
    id = appVisibleToMaster(itemList, id);
    return id >= 0 ? appsList[id].startup : const_cast<char *>("");
}

// Whether the app is on a device that does not keep what is written, so it cannot be renamed or deleted
// (belomaxorka / YAOPL 760d7e3c).
int AppSource::isReadOnly(item_list_t *itemList, int id)
{
    id = appVisibleToMaster(itemList, id);
    if (id < 0)
        return 0;
    if (appsList[id].legacy) {
        config_value_t *cur = appGetConfigValue(id);
        return cur != NULL && bdmIsReadOnlyPath(cur->val);
    }
    return bdmIsReadOnlyPath(appsList[id].path);
}

int appIsReadOnly(item_list_t *itemList, int id)
{
    return (*appInstance()).isReadOnly(itemList, id);
}

void AppSource::deleteGame(item_list_t *itemList, int id)
{
    id = appVisibleToMaster(itemList, id);
    if (id < 0)
        return;
    if (appsList[id].legacy) {
        config_value_t *cur = appGetConfigValue(id);
        if (cur == NULL)
            return;
        unlink(cur->val);
        cur->key[0] = '\0';
        configApps->markModified();
        configWrite(configApps);
    } else {
        sysDeleteFolder(appsList[id].path);
    }

    appForceUpdate = 1;
}

int AppSource::rename(item_list_t *itemList, int id, char *newName)
{
    char value[256];
    int saved = 0;

    id = appVisibleToMaster(itemList, id);
    if (id < 0)
        return _STR_FM_ERR_READ;

    if (appsList[id].legacy) {
        const char *other;
        if (newName[0] == '#' || strchr(newName, '=') != NULL)
            return _STR_FM_ERR_NAME;
        config_value_t *cur = appGetConfigValue(id);
        if (cur == NULL)
            return _STR_FM_ERR_READ;
        if (configGetStr(configApps, newName, &other)) // its name is its key: the other app's entry would be gone
            return _STR_FM_ERR_EXISTS;

        char oldKey[64];
        snprintf(oldKey, sizeof(oldKey), "%s", cur->key);
        strncpy(value, cur->val, sizeof(value) - 1);
        value[sizeof(value) - 1] = '\0';
        if (!configSetStr(configApps, newName, value))
            return _STR_FM_ERR_NAME;
        configRemoveKey(configApps, oldKey);
        saved = configWrite(configApps);
    } else {
        config_set_t *appConfig;

        snprintf(value, sizeof(value), "%s/%s", appsList[id].path, APP_TITLE_CONFIG_FILE);

        appConfig = configAlloc(0, NULL, value);
        if (appConfig != NULL) {
            configRead(appConfig);
            configSetStr(appConfig, APP_CONFIG_TITLE, newName);
            saved = configWrite(appConfig);

            configFree(appConfig);
        }
    }

    appForceUpdate = 1;
    return saved ? 0 : _STR_FM_ERR_WRITE;
}

static const char *appNormalizeLaunchPath(char *out, size_t outSize, const char *path)
{
    const char *colon;
    int ret;

    if (path == NULL || out == NULL || outSize == 0)
        return NULL;

    colon = strchr(path, ':');
    if (colon == NULL) {
        ret = snprintf(out, outSize, "%s", path);
        if (ret < 0 || (size_t)ret >= outSize)
            return NULL;
        return out;
    }

    // Ensure leading slash after device colon (e.g. mass0:path -> mass0:/path)
    if (*(colon + 1) != '/' && *(colon + 1) != '\\') {
        int devLen = (int)(colon - path) + 1; // includes ':'
        ret = snprintf(out, outSize, "%.*s/%s", devLen, path, colon + 1);
    } else {
        ret = snprintf(out, outSize, "%s", path);
    }
    if (ret < 0 || (size_t)ret >= outSize)
        return NULL;

    // Convert any backslashes after colon to forward slashes for canonical PS2 paths
    colon = strchr(out, ':');
    if (colon != NULL) {
        char *p = (char *)(colon + 1);
        while (*p != '\0') {
            if (*p == '\\')
                *p = '/';
            p++;
        }
    }

    return out;
}

static const char *appBuildHddHandoffPath(char *out, size_t outSize, const char *partition, const char *path)
{
    const char *colon;
    const char *p;
    int ret;

    if (out == NULL || outSize == 0 || partition == NULL || partition[0] == '\0' || path == NULL)
        return NULL;

    // The numbered pfsN: name is OPL's live mountpoint. It is not portable across an IOP
    // handoff. wLaunchELF/OSDMenu use the canonical APA form hddN:<partition>:pfs:/path.
    colon = strchr(path, ':');
    if (colon == NULL || strncasecmp(path, "pfs", 3) != 0)
        return NULL;
    for (p = path + 3; p < colon; p++) {
        if (*p < '0' || *p > '9')
            return NULL;
    }

    ret = snprintf(out, outSize, "%spfs:%s", partition, colon + 1);
    if (ret < 0 || (size_t)ret >= outSize)
        return NULL;

    return out;
}

// The File Manager's Run: the ELF at path starts the way an ordinary app does (the Reboot IOP question, the same
// handoff), with no arguments. An ELF on the internal HDD is left to the Apps page, which knows its partition.
// Returns only when nothing was started; the reason has been shown.
void appLaunchElfPath(const char *path)
{
    char normFilename[256];
    char typedArgv0[256];
    char *target_argv[1];
    size_t argBytes;
    int rebootIop;

    if (!strncasecmp(path, "pfs", 3) || !strncasecmp(path, "hdd", 3)) {
        host::ui().msgBox(_l(_STR_FM_RUN_HDD), 0, NULL);
        return;
    }
    if (appNormalizeLaunchPath(normFilename, sizeof(normFilename), path) == NULL) {
        host::ui().msgBox(_l(_STR_ERR_FILE_INVALID), 0, NULL);
        return;
    }
    rebootIop = host::ui().promptRebootIop();
    if (rebootIop < 0)
        return; // the user backed out
    // No per-app cfg here: the global App Handoff Path decides.
    target_argv[0] = (char *)appChooseHandoffArgv0(gAppHandoffPath, normFilename, typedArgv0, sizeof(typedArgv0));
    const int resetMode = rebootIop ? SYS_LOAD_ELF_RESET_ROM0_MC : 0;

    // The child-loader ExecPS2 handoff has one 256-byte kernel argument pool: the load path, the argv[0]
    // actually chosen (a typed spelling is a few bytes longer than mass<N>:), the loader flag and the
    // loader's own marker. Count them exactly here, before the GUI is torn down, so an over-long path is
    // refused with a dialog instead of by the loader after deinit.
    argBytes = strlen(normFilename) + 1 + strlen(target_argv[0]) + 1 + sizeof(ELFLDR_OPTION_MARKER);
    if (rebootIop)
        argBytes += sizeof("-la=RM");
    if (argBytes > 256) {
        host::ui().msgBox(_l(_STR_ERR_FILE_INVALID), 0, NULL);
        return;
    }
    int exception = UNMOUNT_EXCEPTION;
    if (!rebootIop)
        exception |= KEEPIOP_EXCEPTION | APP_PAD_END_EXCEPTION;
    host::app().deinit(exception, IO_MODE_SELECTED_ALL_SPARE);
    if (sysLoadELFApp(normFilename, "", 1, target_argv, resetMode, 0) < 0)
        exit(0); // menu is already torn down; never return into destroyed File Manager UI
}

void AppSource::launch(item_list_t *itemList, int id, config_set_t *configSet)
{
    int fd;
    char filename[256];
    const char *argv1;

    id = appVisibleToMaster(itemList, id);
    if (id < 0)
        return;

    // Retrieve configuration set by config()
    configGetStrCopy(configSet, CONFIG_ITEM_STARTUP, filename, sizeof(filename));

    // If no device number is specified use mass? to auto find device number
    const char *oldPrefix = "mass:";
    const char *newPrefix = "mass?:";

    if (strncmp(filename, oldPrefix, strlen(oldPrefix)) == 0) {
        size_t oldPrefixLen = strlen(oldPrefix);
        size_t newPrefixLen = strlen(newPrefix);
        // The expansion grows the string by (newPrefixLen - oldPrefixLen) bytes; only
        // shift if the result plus its NUL still fits, to avoid a stack overflow when
        // filename is already at its maximum length.
        if (strlen(filename) + (newPrefixLen - oldPrefixLen) < sizeof(filename)) {
            memmove(filename + newPrefixLen, filename + oldPrefixLen, strlen(filename) - oldPrefixLen + 1);
            memcpy(filename, newPrefix, newPrefixLen);
        }
    }

    // If legacy apps state mass? find the first connected mass device with the corresponding filename and set the unit number for launch.
    if (!strncmp("mass?", filename, 5)) {
        for (int i = 0; i < MAX_BDM_DEVICES; i++) {
            filename[4] = i + '0';
            fd = open(filename, O_RDONLY);
            if (fd >= 0) {
                close(fd);
                break;
            }
        }
    }

    fd = open(filename, O_RDONLY);
    if (fd >= 0) {
        int mode;
        char partition[sizeof(gOPLPart) + 1];
        char altStartup[256];
        char normFilename[256];
        char appArgv0[sizeof(partition) + sizeof(normFilename)];
        char *target_argv[2];
        int target_argc = 0;
        int isPops, rebootIop = 0;
        close(fd);

        strcpy(partition, "");

        // To keep the necessary device accessible, we will assume the mode that owns the device which contains the file to boot.
        mode = host::app().pathToMode(filename);
        if (mode < 0)
            mode = APP_MODE; // Legacy apps mode on memory card (mc?:/*)

        if (mode == HDD_MODE)
            snprintf(partition, sizeof(partition), "%s:", gOPLPart);

        // POPSTARTER SMB via APPS: only an ETH/SMB SB.<game>.ELF receives the same preparation
        // as an ETH VCD. A local SB.* tool is an ordinary app, never an SMB launch by filename alone.
        // Uses shared helper vcdPreparePopstarterSmbLaunch(ethPrefix).
        if (mode == ETH_MODE && appIsPopstarterSmb(filename) && ethIsNfs()) { // POPSTARTER reaches SMB only
            host::ui().msgBox(_l(_STR_NFS_NO_PS1), 0, NULL);
            return;
        }
        if (mode == ETH_MODE && appIsPopstarterSmb(filename)) {
            vcd_popsnet_ensure_t ens = vcdPreparePopstarterSmbLaunch(ethGetSMBPrefix());
            if (ens == VCD_POPSNET_CANCELLED)
                return;
            if (ens == VCD_POPSNET_SMB_MISSING) {
                host::ui().msgBox(_l(_STR_POPSTARTER_SMB_MISSING), 0, NULL);
                return;
            }
            if (ens == VCD_POPSNET_NEED_STATIC) {
                host::ui().msgBox(_l(_STR_POPSTARTER_SMB_NEEDS_STATIC), 0, NULL);
                return;
            }
            if (ens == VCD_POPSNET_IO_ERROR) {
                host::ui().msgBox(_l(_STR_POPSTARTER_NET_ERR), 0, NULL);
                return;
            }
            if (ens == VCD_POPSNET_INVALID) {
                host::ui().msgBox(_l(_STR_POPSTARTER_NET_INVALID), 0, NULL);
                return;
            }
        }

        isPops = appIsPopstarterElf(filename, appsList[id].title);

        // This is the ONLY launch class that may ask the user about resetting the IOP:
        // an ordinary ELF launched through APPS (including an Apps-owned Favourite). POPSTARTER
        // is excluded above and every game/PS1-core/device launcher owns its handoff policy already.
        if (!isPops) {
            rebootIop = appGetRebootIopConfig(configSet);
            if (rebootIop < 0) {
                rebootIop = host::ui().promptRebootIop();
                if (rebootIop < 0)
                    return; // User cancelled launch
            }
        }

        if (appNormalizeLaunchPath(normFilename, sizeof(normFilename), filename) == NULL) {
            host::ui().msgBox(_l(_STR_ERR_FILE_INVALID), 0, NULL);
            return;
        }
        target_argv[0] = isPops ? filename : normFilename;
        target_argc = 1;

        // Ordinary apps on a BDM device: the per-app HANDOFFPATH key, else the global App Handoff Path,
        // decides whether argv[0] is spelled mass<N>: (legacy) or usb0:/ata0:/... (typed). POPSTARTER keeps
        // its bare selector; HDD apps are re-spelled below; every other mode has no typed name.
        if (!isPops && mode >= BDM_MODE && mode <= BDM_MODE_LAST) {
            int handoff = appGetHandoffPathConfig(configSet);
            if (handoff < 0)
                handoff = gAppHandoffPath;
            target_argv[0] = (char *)appChooseHandoffArgv0(handoff, normFilename, appArgv0, sizeof(appArgv0));
        }

        // Folder Apps synthesize an empty AltStartup when argv1 is absent. Ordinary Apps
        // must receive no extra argument in that case; retain the POPSTARTER contract.
        if (configGetStr(configSet, CONFIG_ITEM_ALTSTARTUP, &argv1) != 0 && (isPops || argv1[0] != '\0')) {
            // Copy before deinit(): argv1 points into the config heap which
            // deinit() -> configEnd() frees just below; passing it to the loader
            // afterward would be a use-after-free (A6).
            snprintf(altStartup, sizeof(altStartup), "%s", argv1);
            target_argv[1] = altStartup;
            target_argc = 2;
        }

#ifdef __OPLDIAG
        // ---- Ember Phase 0 probe (docs/EMBER-INTEGRATION-PLAN.md Part 8) --------------------
        // An APPS entry whose boot path names an ember.elf is handed over with the KEEP-IOP loader
        // instead of the resetting one below, passing argv1 through as the bare game-folder
        // name. Ember performs no IOP reset of its own, so it needs the launcher's live driver
        // stack; the ordinary Apps handoff a few lines down (Reboot IOP on) resets it and is therefore
        // the CONTROL CASE -- the identical entry on a release build is expected to fail, and that
        // contrast is the measurement this probe exists to make.
        //
        // Diagnostic builds only, deliberately: an APPS row that silently launches through a
        // different loader than every other APPS row would be a lying control in a shipping build.
        // The real, user-visible launch path arrives with the CUE view and is not this.
        if (appIsEmberElf(filename)) {
            // Validate BEFORE deinit, while the GUI can still draw a dialog. An untranslated
            // English string is correct here: this is OPLDIAG-only text, matching the existing
            // convention for diagnostic detail (see setErrorMessageWithCodeAndDetail in opl.c).
            const char *emberGame = (target_argc > 1) ? target_argv[1] : NULL;

            if (emberGame != NULL && !cueNameLaunchable(emberGame)) {
                host::ui().msgBox("Ember probe: argv1 must be a bare folder name under games/\n"
                          "No '/', ':' or '\\', not starting with '..', max 180 chars.",
                          0, NULL);
                return;
            }

            host::app().deinit(UNMOUNT_EXCEPTION | KEEPIOP_EXCEPTION, mode); // keep THIS device mounted and pad RPC live: Ember cannot remount it
            sysLaunchEmber(filename, emberGame);
            return;
        }
#endif

        if (isPops) {
            // POPSTARTER rows keep the contract of the SDK elf-loader they used to go through, now on our
            // own child loader: load the ELF by its raw path through the live mount, then reset the IOP and
            // load rom0:SIO2MAN/MCMAN/MCSERV (SYS_LOAD_ELF_RESET_ROM0_MC). argv[0] is the partition
            // prefix glued to that path ("hdd0:+OPL:pfs0:/..." on HDD, the bare path elsewhere) because
            // POPSTARTER string-parses it to pick its route; argv[1] is AltStartup when set. No HDD cleanup:
            // the SDK loader did none.
            snprintf(appArgv0, sizeof(appArgv0), "%s%s", partition, filename);
            target_argv[0] = appArgv0;
            if (strlen(filename) + 1 + strlen(appArgv0) + 1 + (target_argc > 1 ? strlen(altStartup) + 1 : 0) + sizeof("-la=RM") + sizeof(ELFLDR_OPTION_MARKER) > 256) {
                host::ui().msgBox(_l(_STR_ERR_FILE_INVALID), 0, NULL);
                return;
            }
            host::app().deinit(UNMOUNT_EXCEPTION, mode); // CAREFUL: deinit will call appCleanUp, which frees appsList, appArtLookupTable, and configApps
            if (sysLoadELFApp(filename, partition, target_argc, target_argv, SYS_LOAD_ELF_RESET_ROM0_MC, 0) < 0)
                exit(0);
        } else {
            // HDD Apps have two different paths at handoff:
            //   load path:   pfsN:/... (the live OPL mount used to read the ELF)
            //   target argv: hddN:<partition>:pfs:/... (portable APA path used by the child)
            // This is the wLaunchELF/OSDMenu contract. Passing pfs0: in the second form makes
            // launcHER treats the numbered mount token as part of the partition name and quickboot fails.
            if (mode == HDD_MODE) {
                if (gOPLPart[0] == '\0') {
                    host::ui().msgBox(_l(_STR_ERR_FILE_INVALID), 0, NULL);
                    return;
                }

                if (appBuildHddHandoffPath(appArgv0, sizeof(appArgv0), partition, normFilename) == NULL) {
                    host::ui().msgBox(_l(_STR_ERR_FILE_INVALID), 0, NULL);
                    return;
                }
                target_argv[0] = appArgv0;
            }

            // Issue #691: restore the original SDK loader's ROM SIO2MAN/MCMAN/MCSERV
            // bootstrap for all ordinary Apps that explicitly request an IOP reset,
            // matching the pre-7c0494087 LoadELFFromFileWithPartition contract across
            // every storage transport.
            const int resetMode = rebootIop ? SYS_LOAD_ELF_RESET_ROM0_MC : 0;

            // The child-loader ExecPS2 handoff has one 256-byte kernel argument pool. Count the
            // load path, target argv, the private loader flag and the loader's own marker before
            // tearing down the GUI. An HDD App's load path travels as "pfsN:" alone: its file is
            // already spelled out in target argv[0], and the loader joins the two (elfldr_noreset.cpp).
            size_t argBytes = strlen(target_argv[0]) + 1 + sizeof(ELFLDR_OPTION_MARKER);
            if (mode == HDD_MODE)
                argBytes += strchr(normFilename, ':') - normFilename + 2;
            else
                argBytes += strlen(normFilename) + 1;
            if (target_argc > 1)
                argBytes += strlen(altStartup) + 1;
            if (mode == HDD_MODE)
                argBytes += rebootIop ? sizeof("-la=RHM") : sizeof("-la=H");
            else if (rebootIop)
                argBytes += sizeof("-la=RM");
            if (argBytes > 256) {
                host::ui().msgBox(_l(_STR_ERR_FILE_INVALID), 0, NULL);
                return;
            }

            // Keep the source device alive until the child has loaded the ELF. For HDD Apps the
            // child then performs wLaunchELF_R3Z's post-load PFS/HDD/DEV9 cleanup (H) before
            // entering the app, regardless of the Reboot IOP choice. This is intentionally NOT
            // used by the dedicated Ember PS1-page path, which requires its inherited live PFS.
            // #691: keeping the IOP does not require keeping the old EE controller session.
            // Pinned SDK freepad's padEnd() stops padman's VBlank/DMA threads and clears
            // pad_ee_addr and padman_init, while leaving the RPC servers registered. Legacy
            // padPortOpen() lazily initializes with NULL (64-byte DMA); modern clients
            // initialize with their own status buffer. Never leave OPL's status-buffer address
            // active across an ordinary ELF launch from any device.
            int exception = UNMOUNT_EXCEPTION;
            if (!rebootIop)
                exception |= KEEPIOP_EXCEPTION | APP_PAD_END_EXCEPTION;
            host::app().deinit(exception, IO_MODE_SELECTED_ALL_SPARE);
            if (sysLoadELFApp(normFilename, partition, target_argc, target_argv, resetMode, mode == HDD_MODE) < 0)
                exit(0);
        }
    } else {
#ifdef __OPLDIAG
        char diagnostic[768];

        // OPLDIAG does not imply DEBUG, so LOG() is compiled out in the field-diagnostic build.
        // Put the failure details in the dialog itself so a tester can capture them without a TTY.
        snprintf(diagnostic, sizeof(diagnostic),
                 "%s\n\nAPPS diagnostic:\n%s\nfd %d, errno %d",
                 _l(_STR_ERR_FILE_INVALID), filename, fd, errno);
        host::ui().msgBox(diagnostic, 0, NULL);
#else
        host::ui().msgBox(_l(_STR_ERR_FILE_INVALID), 0, NULL);
#endif
    }
}

config_set_t *AppSource::config(item_list_t *itemList, int id)
{
    config_set_t *config;
    char tmp[8];

    id = appVisibleToMaster(itemList, id);
    if (id < 0)
        return NULL;

    if (appsList[id].legacy) {
        config_value_t *cur = appGetConfigValue(id);
        if (cur == NULL)
            return NULL;
        config = host::app().legacyAppsInfo(appGetELFName(cur->val));
        if (config == NULL)
            return NULL;
        configRead(config);

        configSetStr(config, CONFIG_ITEM_NAME, appGetELFName(cur->val));
        configSetStr(config, CONFIG_ITEM_LONGNAME, cur->key);
        configSetStr(config, CONFIG_ITEM_STARTUP, cur->val);
        configSetStr(config, CONFIG_ITEM_MEDIA, "APP");
        configSetStr(config, CONFIG_ITEM_FORMAT, "ELF");

        if (sbConfigStatSizeEnabled())
            snprintf(tmp, sizeof(tmp), "%.2f", appGetELFSize(cur->val));
        else
            snprintf(tmp, sizeof(tmp), "0.00");
        configSetStr(config, CONFIG_ITEM_SIZE, tmp);
    } else {
        char path[256];
        snprintf(path, sizeof(path), "%s/%s", appsList[id].path, APP_TITLE_CONFIG_FILE);

        config = configAlloc(0, NULL, path);
        if (config == NULL)
            return NULL;
        configRead(config); // Does not matter if the config file could be loaded or not.

        configSetStr(config, CONFIG_ITEM_NAME, appsList[id].boot);
        configSetStr(config, CONFIG_ITEM_LONGNAME, appsList[id].title);
        configSetStr(config, CONFIG_ITEM_ALTSTARTUP, appsList[id].argv1); // reuse AltStartup for argument 1
        snprintf(path, sizeof(path), "%s/%s", appsList[id].path, appsList[id].boot);
        configSetStr(config, CONFIG_ITEM_STARTUP, path);
        configSetStr(config, CONFIG_ITEM_MEDIA, "APP");
        configSetStr(config, CONFIG_ITEM_FORMAT, "ELF");

        if (sbConfigStatSizeEnabled())
            snprintf(tmp, sizeof(tmp), "%.2f", appGetELFSize(path));
        else
            snprintf(tmp, sizeof(tmp), "0.00");
        configSetStr(config, CONFIG_ITEM_SIZE, tmp);
    }
    return config;
}

// Apps Art Source (#585): the device pages a choice reads from, in order. MMCE's two slots are listed
// one by one: they are not next to each other in the mode numbers.
static int appArtSourceModes(int pick, int *modes)
{
    int n = 0;

    switch (pick) {
        case APPS_ART_SRC_USB:
            for (int mode = BDM_MODE; mode <= BDM_MODE_LAST; mode++)
                modes[n++] = mode;
            break;
        case APPS_ART_SRC_HDD:
            modes[n++] = HDD_MODE;
            break;
        case APPS_ART_SRC_SMB:
            modes[n++] = ETH_MODE;
            break;
        case APPS_ART_SRC_UDPFS:
            modes[n++] = UDPFS_MODE;
            break;
        case APPS_ART_SRC_MMCE:
            modes[n++] = MMCE_MODE;
            modes[n++] = MMCE_MODE1;
            break;
        default:
            break;
    }
    return n;
}

// The choice's start mode, as initSupport reads it. Off means the device is neither read nor started.
static int appArtSourceStartMode(int pick)
{
    switch (pick) {
        case APPS_ART_SRC_USB:
            // USB's own switches, not the shared BDM pages UDPBD or PCCF keep up.
            return gEnableUSB ? gBDMStartMode : START_MODE_DISABLED;
        case APPS_ART_SRC_HDD:
            return gHDDStartMode;
        case APPS_ART_SRC_SMB:
            return gETHStartMode;
        case APPS_ART_SRC_UDPFS:
            return gNetworkProtocol == NET_PROTO_UDPFS ? gNetStartMode : START_MODE_DISABLED;
        case APPS_ART_SRC_MMCE:
            return gMMCEStartMode;
        default:
            return START_MODE_DISABLED;
    }
}

// Starts the chosen device the way pressing X on its Manual page does, on the IO thread, where the
// pages are started. Only a page that exists and is not started: an Off device has no page and is
// left alone, and a started one is not touched. Its list update rebuilds the lists, which asks again
// for the pictures that were not there. One try per choice: a device that does not come up is not
// asked again on every picture.
static volatile int appArtStartQueued;
static int appArtStartTried = APPS_ART_SRC_APP;

static void appArtSourceStart(void)
{
    int modes[BDM_MODE_COUNT], count;

    appArtStartQueued = 0;
    if (appArtSourceStartMode(gAppsArtSource) == START_MODE_DISABLED)
        return;
    count = appArtSourceModes(gAppsArtSource, modes);

    for (int i = 0; i < count; i++) {
        int mode = modes[i];
        item_list_t *page = host::app().page(mode);
        if (page == NULL || page->enabled)
            continue;
        LOG("APPSUPPORT Apps Art Source: starting mode %d\n", mode);
        gsOf(page)->init(page);
        host::app().moduleUpdateMenu(mode, 0, 0);
        ioPutRequest(IO_MENU_UPDATE_DEFFERED, &page->mode);
    }
}

// The started page the chosen device's pictures are read through; -1 for the app's own device (App
// Device, or the chosen device is Off); -2 while the chosen device is not up yet. A page that exists
// but is not started is started now. Not up yet is not "no picture": the request is asked again on
// the row's next draw instead of being parked as missing, so the pictures appear once the device has
// mounted, whatever device it is.

static int appArtSourceMode(int startIfNeeded)
{
    int modes[BDM_MODE_COUNT], count, found = 0, waiting = 0;

    if (appArtSourceStartMode(gAppsArtSource) == START_MODE_DISABLED)
        return -1;
    count = appArtSourceModes(gAppsArtSource, modes);

    for (int i = 0; i < count; i++) {
        int mode = modes[i];
        item_list_t *page = host::app().page(mode);
        if (page == NULL)
            continue;
        found = 1;
        if (!page->enabled) {
            waiting = 1;
            continue;
        }
        if (gAppsArtSource == APPS_ART_SRC_USB && !bdmModeIsUSB(mode))
            continue;
        if (gsOf(page)->hasPrefix()) {
            const char *prefix = gsOf(page)->prefix(page);
            if (prefix == NULL || prefix[0] == '\0')
                continue; // not mounted yet, or no share chosen
        }
        // Up and ready: a later teardown (an IOP reset stops every device) may start it once more.
        appArtStartTried = APPS_ART_SRC_APP;
        return mode;
    }

    if (startIfNeeded && waiting && !appArtStartQueued && appArtStartTried != gAppsArtSource) {
        appArtStartQueued = 1;
        if (ioPutRequest(IO_CUSTOM_SIMPLEACTION, reinterpret_cast<void *>(&appArtSourceStart)) == IO_OK)
            appArtStartTried = gAppsArtSource; // a refused request is tried again on the next picture
        else
            appArtStartQueued = 0;
    }
    return found ? APP_ART_SOURCE_PENDING : -1;
}

int AppSource::image(item_list_t *itemList, char *folder, int isRelative, char *value, char *suffix, GSTEXTURE *resultTex, short psm)
{
    app_info_t *app;
    int artMode;

    // Absolute (theme-folder) requests (#298): info-page attribute caches (Rating/Players/Vmode/Scan)
    // are created with an absolute prefix and key their request on the attribute VALUE ("4", "ntsc",
    // ...) -- never an app startup -- so the appLookupByStartup gate below must not run for them, or
    // texcache would memoize a bogus miss and the placeholder renders forever. `folder` is the theme
    // path; build it directly like hddGetImage does.
    if (!isRelative) {
        char path[256];
        snprintf(path, sizeof(path), "%s%s_%s", folder, value, suffix);
        return texDiscoverArt(resultTex, path);
    }

    app = appLookupByStartup(value);
    if (app == NULL)
        return -1;

    // Apps Art Source (#585): the chosen device, or the app's own device.
    artMode = appArtSourceMode(1);
    if (artMode == APP_ART_SOURCE_PENDING)
        return ERR_FILE_IO; // not up yet: ask again on the next draw
    if (artMode < 0)
        artMode = app->artMode;
    if (artMode < 0)
        return -1;

    if (!strcmp(folder, "ART"))
        return oplGetAppImageByMode(artMode, folder, isRelative, app->artLookup[0] != '\0' ? app->artLookup : app->boot, suffix, resultTex, psm);

    return oplGetAppImageByMode(artMode, folder, isRelative, value, suffix, resultTex, psm);
}

int AppSource::textId(item_list_t *itemList)
{
    return _STR_APPS;
}

int AppSource::iconId(item_list_t *itemList)
{
    return APP_ICON;
}

int AppSource::rowView(item_list_t *itemList, int id)
{
    id = appVisibleToMaster(itemList, id);
    if (id < 0)
        return LIB_VIEW_ELF;
    return appTitleIsPs1Elf(appsList[id].title) ? LIB_VIEW_PS1_ELF : LIB_VIEW_ELF;
}

int AppSource::sourceId(item_list_t *itemList, int id)
{
    return appVisibleToMaster(itemList, id);
}

// This may be called, even if appInit() was not.
void AppSource::cleanUp(item_list_t *itemList, int exception)
{
    if (enabled) {
        LOG("APPSUPPORT CleanUp\n");

        appFreeList();
        if (configApps != NULL) {
            configFree(configApps);
            configApps = NULL;
        }
    }
}

// This may be called, even if appInit() was not.
void AppSource::shutdown(item_list_t *itemList)
{
    if (enabled) {
        LOG("APPSUPPORT Shutdown\n");

        appFreeList();
        if (configApps != NULL) {
            configFree(configApps);
            configApps = NULL;
        }
    }
}

