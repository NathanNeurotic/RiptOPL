"""Optional CFG Titles in game lists (#918): display only, off by default, read on the I/O thread.

With "Show CFG Titles in Game Lists" on, the list keeps each available UTF-8 Title. Rows show and
sort by that title; identity (item.text, startup, file name, Favorites, art, launch) is never touched.
Rename gives the game a new Title there (#937). Off (the default) reads nothing. src/ui/cfgtitle.cpp is
compiled against stubs.
"""
import re
import os
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / "src/ui/cfgtitle.cpp").read_text(encoding="utf-8")
source = re.sub(r"^#include.*\n", "", source, flags=re.M)

harness = r'''
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <errno.h>
#include <new>
enum { BDM_MODE, BDM_MODE_LAST, ETH_MODE, HDD_MODE, APP_MODE, FAV_MODE, UDPFS_MODE, MMCE_MODE, MMCE_MODE1, HTTP_MODE, MODE_COUNT };
#define GAME_FORMAT_FOLDER 9

struct config_set_t { const char *title; int present; bool missing; bool readMissing() const { return missing; } };
typedef struct { int format; char name[32]; int vcdFolder; } base_game_info_t;
enum { LIB_VIEW_ISO, LIB_VIEW_PS1 };
enum { PS1_ROW_VCD, PS1_ROW_CUE };
typedef struct item_list item_list_t;
struct item_list {
    int mode;
    char *(*itemGetName)(item_list_t *, int);
    void *(*itemGet)(item_list_t *, int);
    config_set_t *(*itemGetConfig)(item_list_t *, int);
    int flags = 0;
    bool enabled = true;
};
struct DIR { int next; };
struct dirent { const char *d_name; };
static DIR directory;
static const char *files[8];
static int opens, closes, openError, readError, closeError, rowCount;
static DIR *opendir(const char *path) {
    assert(!strcmp(path,"udpfs:/CFG") || !strcmp(path, "mass0:CFG"));
    ++opens;
    if (openError) { errno = openError; return NULL; }
    directory.next = 0;
    return &directory;
}
static int bulkFiles;
static dirent *readdir(DIR *dir) {
    static dirent e;
    static char bulk[32];
    if (dir->next < bulkFiles) {
        snprintf(bulk, sizeof(bulk), "Other Game %d.cfg", dir->next++);
        e.d_name = bulk;
        return &e;
    }
    e.d_name = files[dir->next++ - bulkFiles];
    if (!e.d_name) { errno = readError; return NULL; }
    return &e;
}
static int closedir(DIR *) { ++closes; return closeError ? closeError : 2; } // the console's success is a descriptor, not 0
#define MODE_FLAG_READ_ONLY 8
#define VCD_ID_MAX 16
static int gCfgTitlesInLists, guiFrameId, configReads, configFrees, locks, unlocks, mallocFailAt = -1, mallocs;
static const char *titles[8];
static const char *startups[8];
static base_game_info_t games[8];
static const char *names[8] = {"Dragon Quest VIII", "SLPM_655.55", "Game C", "Folder", "Game E", "Game F", "Game G", "Game H"};
static config_set_t configs[8];
static char *getName(item_list_t *l, int i) { (void)l; return const_cast<char *>(names[i]); }
static void *getGame(item_list_t *l, int i) { (void)l; return &games[i]; }
static int ps1Row[8], ps1Ember[8], resolves, resolvesBeforeRefresh = -1;
static config_set_t *getConfig(item_list_t *l, int i)
{
    (void)l;
    /* While armed, a PS1 row's CFG may be read only AFTER its id was resolved in this refresh. */
    if (resolvesBeforeRefresh >= 0 && ps1Row[i])
        assert(resolves > resolvesBeforeRefresh);
    configReads++;
    configs[i].title = titles[i];
    return &configs[i];
}
#define CONFIG_ITEM_PS1_CFG_ID "#Ps1CfgId"
static bool splitRoot, unreliableFullRead;
static int configGetStr(config_set_t *c, const char *key, const char **out) {
    if (!strcmp(key, CONFIG_ITEM_PS1_CFG_ID)) { *out = ""; return !unreliableFullRead; }
    assert(!strcmp(key, "Title")); *out = c->title; return c->title != NULL;
}
static void configFree(config_set_t *c) { (void)c; configFrees++; }
enum { _STR_FM_ERR_NAME = 1, _STR_FM_ERR_READ, _STR_FM_ERR_WRITE };
static int configWrites;
static bool configFull; // the device takes no write
static std::string onDisk;
static bool setFails; // no memory
static int configSetStr(config_set_t *c, const char *key, const char *value)
{
    assert(!strcmp(key, "Title"));
    if (!setFails)
        c->title = value;
    return !setFails;
}
static int configWrite(config_set_t *c)
{
    ++configWrites;
    if (configFull)
        return 0;
    onDisk = c->title;
    titles[c - configs] = onDisk.c_str();
    return 1;
}
static config_set_t titleConfigs[2];
static const char *nameTitle, *serialTitle;
static const char *idValue = "SLUS_012.34";
static const char *partitionRoots[8];
static bool failNameRead;
static int titleReads, nameReads, serialReads;
static config_set_t *configAlloc(int, void *, const char *path) {
    const bool serial = strstr(path, idValue) != NULL;
    config_set_t *c = &titleConfigs[serial];
    c->title = NULL;
    c->present = serial;
    return c;
}
static int cfgOnDevice = 1; // for Rename's own look at a game's CFG: 1 = read, 0 = there is none, -1 = the read failed
static int configRead(config_set_t *c) {
    if (c >= configs && c < configs + 8) {
        c->missing = cfgOnDevice == 0;
        return cfgOnDevice > 0;
    }
    ++titleReads;
    c->title = c->present ? serialTitle : nameTitle;
    if (c->present) ++serialReads; else ++nameReads;
    c->missing = c->title == NULL && (c->present || !failNameRead);
    return c->title != NULL && (c->present || !failNameRead);
}
static void guiLock(void) { locks++; }
static void guiUnlock(void) { unlocks++; }
static int folderModeSupported(int mode) { return mode == BDM_MODE; }
static bool isMmceMode(int mode) { return mode == MMCE_MODE || mode == MMCE_MODE1; }
static bool bgmBusy; // music is below its reserve and needs the I/O
static bool bgmDiscretionaryIoAllowed() { return !bgmBusy; }
static int sio2Mode = -1; // the BDM slot that holds an MX4SIO card
static int bdmModeIsSIO2(int mode) { return mode == sio2Mode; }
static int hideVcdPrefix;
static const char *vcdDisplayNameForRow(item_list_t *l, int id, const char *text)
{
    (void)l, (void)id;
    return hideVcdPrefix && !strncmp(text, "SLUS_012.15.", 12) ? text + 12 : text;
}
static char resolvedName[32];
static int resolvedKind = -1;
static int libListRowView(item_list_t *l, int id) { (void)l; return ps1Row[id] ? LIB_VIEW_PS1 : LIB_VIEW_ISO; }
static bool idKnown, resolvesToId, idCanRetry;
int vcdExtractGameId(const char *name, char *out, int size);
static int ps1RowIdCached(const char *name, int, char *out, int size, const char *) {
    if (!idKnown) return vcdExtractGameId(name, out, size) != 0;
    snprintf(out, size, "%s", idValue);
    return 1;
}
static int vcdBuildPopsDir(const char *root, int folder, char *out, int size) {
    assert((!strcmp(root, "udpfs:/") || !strcmp(root, "mass0:")) && folder == 0);
    return snprintf(out, size, "%sPOPS", root) < size;
}
static bool ps1RowIdResolve(const char *name, int kind, const char *root, const char *scanDir = NULL) {
    assert(root && (!strcmp(root, "mass0:") || !strcmp(root, "udpfs:/") || !strcmp(root, "smb1:") || !strncmp(root, "hdd0:", 5)));
    if (!strcmp(root, "udpfs:/"))
        assert(scanDir && !strcmp(scanDir, kind == PS1_ROW_CUE ? "udpfs:/" : "udpfs:/POPS"));
    resolves++;
    snprintf(resolvedName, sizeof(resolvedName), "%s", name);
    resolvedKind = kind;
    idKnown = resolvesToId;
    return !idKnown && idCanRetry;
}
static int favSource[8];
static int favGetItemSourceMode(int id) { return favSource[id]; }
#ifdef RETROACHIEVEMENTS
static const char *badges[8];
static const char *raBadgeText(item_list_t *l, int id) { (void)l; return badges[id]; }
#endif
static void *testMalloc(size_t n) { if (mallocs++ == mallocFailAt) return NULL; return malloc(n); }
#define malloc testMalloc
'''

header = re.sub(r'^#include.*\n', '', (ROOT / 'include/cfgtitle.h').read_text(encoding='utf-8'), flags=re.M)
harness += r'''
struct FakeSource {
    bool hasGame() const { return true; }
    void *game(item_list_t *l, int i) { return l->itemGet(l, i); }
    char *name(item_list_t *l, int i) { return l->itemGetName(l, i); }
    char *startup(item_list_t *l, int i) { return startups[i] ? const_cast<char *>(startups[i]) : l->itemGetName(l, i); }
    config_set_t *config(item_list_t *l, int i) { return l->itemGetConfig(l, i); }
    int count(item_list_t *) { return rowCount; }
    char *prefix(item_list_t *l) { return const_cast<char *>(l->mode == UDPFS_MODE ? "udpfs:/" : "mass0:"); }
    char *rowPrefix(item_list_t *l, int) { return splitRoot ? const_cast<char *>("smb1:") : prefix(l); }
    const char *ps1IdRoot(item_list_t *l, int i, char *, int) { return partitionRoots[i] ? partitionRoots[i] : rowPrefix(l, i); }
    int ps1RowKind(item_list_t *l, int i, int *ember) { (void)l; *ember = ps1Ember[i]; return ps1Row[i]; }
};
static FakeSource sourceObject;
static FakeSource *gsOf(item_list_t *) { return &sourceObject; }
'''
harness += header
vcd = (ROOT / 'src/sources/vcdsupport.cpp').read_text()
for signature in ('static int vcdSkipPopstarterPrefix(', 'int vcdExtractGameId('):
    start = vcd.index(signature)
    harness += vcd[start:vcd.index('\n}', start) + 2] + '\n'
menusys = (ROOT / "src/ui/menusys.cpp").read_text(encoding="utf-8")
libview = (ROOT / "src/ui/libview.cpp").read_text(encoding="utf-8")
compare_at = menusys.index("static const char *submenuSortText(")
compare = menusys[compare_at:menusys.index("\n}", menusys.index("static int submenuSortCompare(")) + 2]
source += r'''
struct submenu_list_t { struct {int isFolder, id; char *text; int text_id, lastPlayed;} item; };
enum { AUTOSORT_OFF, AUTOSORT_AZ, AUTOSORT_LAST_PLAYED };
static int gAutosort = AUTOSORT_AZ;
static char *_l(int id) { (void)id; return NULL; }
''' + compare
source += r'''
struct opl_io_module_t { item_list_t *support; int menuItem, subMenu; };
struct gui_update_t { struct { int *menu, *subMenu; bool preserveSelection; } menu; };
static opl_io_module_t udpModule;
static gui_update_t sort;
static int guiInactiveFrames, sorts, titleActions;
static bool artBusy, viewPending, ioBusy, sortAllocateFails, sortEnqueueFails;
struct MenuItem { void *userdata; };
struct MenuSelection { MenuItem *item; };
static MenuSelection *selected_item;
static unsigned generation;
static constexpr int GUI_OP_SORT = 1;
static constexpr int IO_IDLE_TITLE = 3;
static bool mounted = true;
static constexpr int LIB_VIEW_RECENT = 42;
static int libViewActive(int mode) { assert(mode == FAV_MODE); return LIB_VIEW_RECENT; }
''' + libview[libview.index("bool libViewSorted("):libview.index("int libListViewActive(")] + r'''
static const char *bdmModeMountedRoot(int mode) { assert(mode == BDM_MODE); return mounted ? "mass0:" : NULL; }
static bool cacheHasPendingArt() { return artBusy; }
static bool libViewPending(int mode) { assert(mode >= 0 && mode < MODE_COUNT); return viewPending; }
static bool ioHasPendingRequests() { return ioBusy; }
static int ioPutRequest(int type, void *action) { assert(type == IO_IDLE_TITLE && action); return ++titleActions; }
static opl_io_module_t *oplGetModule(int mode) { assert(mode >= 0 && mode < MODE_COUNT); return &udpModule; }
static gui_update_t *guiOpCreate(int op) { assert(op == GUI_OP_SORT); return sortAllocateFails ? NULL : &sort; }
static int guiDeferUpdate(gui_update_t *op) {
    assert(op->menu.preserveSelection && op->menu.menu == &udpModule.menuItem);
    return sortEnqueueFails ? -1 : sorts++;
}
''' + menusys[menusys.index('static volatile int titleMode'):menusys.index('// ---- The letter menu')]
tests = r'''
static void drain(CfgTitles &cache, item_list_t *list, int count) {
    rowCount = count;
    int remaining = count + 2;
    while (cache.pending(list->mode)) {
        assert(--remaining > 0);
        if (cache.resolveNext(list)) cache.finishPass(list->mode);
    }
}
static void runTitles(CfgTitles &cache, item_list_t *list, int count, bool reuse = false) {
    const int reads = configReads + titleReads + resolves + opens;
    cache.forget(list);
    cache.prefill(list, count, reuse);
    assert(reads == configReads + titleReads + resolves + opens);
    drain(cache, list, count);
}
int main(void)
{
    item_list_t bdm = {BDM_MODE, getName, getGame, getConfig};
    item_list_t app = {APP_MODE, getName, getGame, getConfig};
    char clean[CFG_TITLE_MAX];
    openError = EIO; // Direct probes on an unavailable BDM directory.

    /* off_reads_nothing: the default costs no CFG reads and shows names unchanged. */
    titles[0] = "ãƒ‰ãƒ©ã‚´ãƒ³ã‚¯ã‚¨ã‚¹ãƒˆVIII";
    runTitles(gCfgTitles, &bdm, 3);
    assert(configReads == 0 && cfgTitleForRow(&bdm, 0) == NULL);
    assert(!strcmp(cfgTitleDisplayName(&bdm, 0, names[0]), "Dragon Quest VIII"));

    /* on_shows_title: one read per game, freed, title shown; identity untouched. */
    gCfgTitlesInLists = 1;
    titles[1] = "  Kingdom Hearts  ";
    titles[2] = "";
    games[3].format = GAME_FORMAT_FOLDER;
    titles[3] = "Never read";
    runTitles(gCfgTitles, &bdm, 4);
    assert(configReads == 3 && configFrees == 3); /* the folder row is skipped */
    assert(!strcmp(cfgTitleDisplayName(&bdm, 0, names[0]), "ãƒ‰ãƒ©ã‚´ãƒ³ã‚¯ã‚¨ã‚¹ãƒˆVIII"));
    assert(!strcmp(cfgTitleDisplayName(&bdm, 1, names[1]), "Kingdom Hearts")); /* trimmed */
    assert(!strcmp(cfgTitleDisplayName(&bdm, 2, names[2]), "Game C"));        /* empty: name */
    assert(!strcmp(cfgTitleDisplayName(&bdm, 3, names[3]), "Folder"));
    assert(!strcmp(names[0], "Dragon Quest VIII"));
    assert(locks == unlocks && locks >= 1); /* swapped under the GUI lock */
    assert(cfgTitleForRow(&bdm, 99) == NULL && cfgTitleForRow(&bdm, -1) == NULL);

    /* apps_skipped: Apps are executables, not library games. */
    configReads = 0;
    runTitles(gCfgTitles, &app, 3);
    assert(configReads == 0 && cfgTitleForRow(&app, 0) == NULL);

    /* clean: invalid UTF-8 and control characters fall back; long titles cut on a character. */
    assert(!cfgTitleClean("\xff\xfe broken", clean, sizeof(clean)));
    assert(!cfgTitleClean("bad\x01ctrl", clean, sizeof(clean)));
    assert(!cfgTitleClean("\xe3\x83", clean, sizeof(clean))); /* truncated sequence */
    assert(!cfgTitleClean("   ", clean, sizeof(clean)));
    assert(cfgTitleClean("ãƒ•ã‚¡ã‚¤ãƒŠãƒ«ãƒ•ã‚¡ãƒ³ã‚¿ã‚¸ãƒ¼ãƒ•ã‚¡ã‚¤ãƒŠãƒ«ãƒ•ã‚¡ãƒ³ã‚¿ã‚¸ãƒ¼ãƒ•ã‚¡ã‚¤ãƒŠãƒ«ãƒ•ã‚¡ãƒ³ã‚¿ã‚¸ãƒ¼", clean, sizeof(clean)));
    assert(strlen(clean) < CFG_TITLE_MAX && (strlen(clean) % 3) == 0); /* whole 3-byte characters */
    assert(cfgTitleClean("Ok", clean, sizeof(clean)) && !strcmp(clean, "Ok"));
    /* strict UTF-8: overlong, surrogate, beyond U+10FFFF and C1 controls fall back. */
    assert(!cfgTitleClean("\xe0\x80\x80", clean, sizeof(clean)));
    assert(!cfgTitleClean("\xed\xa0\x80", clean, sizeof(clean)));
    assert(!cfgTitleClean("\xf4\x90\x80\x80", clean, sizeof(clean)));
    assert(!cfgTitleClean("\xf0\x80\x80\x80", clean, sizeof(clean)));
    assert(!cfgTitleClean("a\xc2\x85" "b", clean, sizeof(clean)));
    assert(cfgTitleClean("Caf\xc3\xa9", clean, sizeof(clean)));

    /* rename: the Title in the game's CFG changes, trimmed. The list built again after it has the new one before any
       CFG is read. A refused name or write changes nothing. */
    assert(cfgTitleRename(&bdm, 1, "  Kingdom Hearts II ") == 0 && onDisk == "Kingdom Hearts II");
    configReads = 0;
    cfgTitleForget(&bdm);
    cfgTitlePrefill(&bdm, 4, false);
    assert(configReads == 0 && !strcmp(cfgTitleDisplayName(&bdm, 1, names[1]), "Kingdom Hearts II"));
    drain(gCfgTitles, &bdm, 4);
    assert(!strcmp(cfgTitleDisplayName(&bdm, 1, names[1]), "Kingdom Hearts II"));
    configWrites = 0;
    assert(cfgTitleRename(&bdm, 1, "") == _STR_FM_ERR_NAME && cfgTitleRename(&bdm, 1, "  ") == _STR_FM_ERR_NAME && configWrites == 0);
    cfgOnDevice = -1; /* the write would drop the settings that could not be read */
    assert(cfgTitleRename(&bdm, 1, "Lost") == _STR_FM_ERR_READ && configWrites == 0);
    cfgOnDevice = 1;
    setFails = true;
    assert(cfgTitleRename(&bdm, 1, "Lost") == _STR_FM_ERR_WRITE && configWrites == 0);
    setFails = false;
    configFull = true;
    assert(cfgTitleRename(&bdm, 1, "Lost") == _STR_FM_ERR_WRITE && configWrites == 1 && onDisk == "Kingdom Hearts II");
    configFull = false;
    runTitles(gCfgTitles, &bdm, 4);
    assert(!strcmp(cfgTitleDisplayName(&bdm, 1, names[1]), "Kingdom Hearts II"));
    cfgOnDevice = 0;
    ps1Row[2] = 1; unreliableFullRead = true;
    configWrites = 0;
    assert(cfgTitleRename(&bdm, 2, "Lost") == _STR_FM_ERR_READ && !configWrites);
    unreliableFullRead = false;
    assert(cfgTitleRename(&bdm, 2, "PS1 title") == 0 && configWrites == 1);
    ps1Row[2] = 0;
    assert(cfgTitleRename(&bdm, 2, "Third") == 0); /* no CFG before */
    cfgOnDevice = 1;
    cfgTitleForget(&bdm);
    cfgTitlePrefill(&bdm, 4, false);
    assert(!strcmp(cfgTitleDisplayName(&bdm, 2, names[2]), "Third"));
    titles[1] = "  Kingdom Hearts  ";
    titles[2] = "";
    runTitles(gCfgTitles, &bdm, 4);

    /* off_is_immediate: switching off shows file names at once, before any rebuild. */
    gCfgTitlesInLists = 0;
    assert(cfgTitleForRow(&bdm, 0) == NULL);
    assert(!strcmp(cfgTitleDisplayName(&bdm, 0, names[0]), "Dragon Quest VIII"));
    gCfgTitlesInLists = 1;
    assert(cfgTitleForRow(&bdm, 0) != NULL);

    /* forget: a rebuild drops the old table before new rows appear (no stale-index titles). */
    cfgTitleForget(&bdm);
    assert(cfgTitleForRow(&bdm, 0) == NULL);
    assert(cfgTitleForRow(NULL, 0) == NULL);

    /* turned_off_clears: switching off drops the titles on the next rebuild. */
    gCfgTitlesInLists = 0;
    runTitles(gCfgTitles, &bdm, 4);
    assert(cfgTitleForRow(&bdm, 0) == NULL);

    /* fav_apps_skipped: a Favorite whose source is the Apps tab is an app, never titled. */
    {
        item_list_t fav = {FAV_MODE, getName, getGame, getConfig};
        gCfgTitlesInLists = 1;
        favSource[0] = APP_MODE;
        favSource[1] = BDM_MODE;
        configReads = 0;
        runTitles(gCfgTitles, &fav, 2);
        assert(configReads == 1 && cfgTitleForRow(&fav, 0) == NULL && cfgTitleForRow(&fav, 1) != NULL);
        gCfgTitlesInLists = 0;
        runTitles(gCfgTitles, &fav, 2);
    }

#ifdef RETROACHIEVEMENTS
    /* ra_badge_prefix: a tracked game keeps its badge in front of the title. */
    gCfgTitlesInLists = 1;
    badges[0] = "RA Dragon Quest VIII";
    badges[1] = "RA something else";
    titles[1] = "Kingdom Hearts";
    runTitles(gCfgTitles, &bdm, 2);
    assert(!strcmp(cfgTitleForRow(&bdm, 0), "RA ãƒ‰ãƒ©ã‚´ãƒ³ã‚¯ã‚¨ã‚¹ãƒˆVIII"));
    assert(!strcmp(cfgTitleForRow(&bdm, 1), "Kingdom Hearts")); /* badge does not end with the name */
    assert(!strcmp(cfgTitleSortName(&bdm, 0, names[0]), titles[0])); /* sorts without the mark */
    badges[0] = "Dragon Quest VIII [RA]";
    int beforeReuse = configReads;
    runTitles(gCfgTitles, &bdm, 2, true);
    assert(configReads == beforeReuse && !strcmp(cfgTitleSortName(&bdm, 0, names[0]), titles[0]));
    assert(strstr(cfgTitleForRow(&bdm, 0), " [RA]") != NULL);
    /* ra_badge_suffix: the mark stays after the title, and sorting stays clean. */
    badges[0] = "Dragon Quest VIII [RA]";
    badges[1] = "SLPM_655.55 [RA]";
    runTitles(gCfgTitles, &bdm, 2);
    assert(!strcmp(cfgTitleForRow(&bdm, 0), (std::string(titles[0]) + " [RA]").c_str()));
    assert(!strcmp(cfgTitleForRow(&bdm, 1), "Kingdom Hearts [RA]"));
    assert(!strcmp(cfgTitleSortName(&bdm, 1, names[1]), "Kingdom Hearts"));
    /* A file literally named "[RA]" is not mistaken for the mark. */
    const char *savedName = names[0];
    names[0] = "[RA]";
    badges[0] = "[RA] [RA]";
    runTitles(gCfgTitles, &bdm, 1);
    assert(!strcmp(cfgTitleForRow(&bdm, 0), (std::string(titles[0]) + " [RA]").c_str()));
    /* PS1 rows match the badge against the display name (game id hidden). */
    names[0] = "SLUS_012.15.Dragon Quest VIII";
    hideVcdPrefix = 1;
    badges[0] = "RA Dragon Quest VIII";
    runTitles(gCfgTitles, &bdm, 1);
    assert(!strncmp(cfgTitleForRow(&bdm, 0), "RA ", 3));
    badges[0] = "Dragon Quest VIII [RA]";
    runTitles(gCfgTitles, &bdm, 1);
    assert(strstr(cfgTitleForRow(&bdm, 0), " [RA]") != NULL);
    hideVcdPrefix = 0;
    names[0] = savedName;
    badges[0] = badges[1] = NULL;
    gCfgTitlesInLists = 0;
    runTitles(gCfgTitles, &bdm, 2);
#endif

    /* ps1_id_first_build: a PS1 row's disc id is resolved before its CFG is read, so CFG/<id>.cfg
       supplies the title on the first build, not only after a refresh (CosmicScale). PS2 rows never
       ask; the row view gates the call, as a PS2 HDD row is not a base_game_info_t. */
    gCfgTitlesInLists = 1;
    snprintf(games[0].name, sizeof(games[0].name), "Metal Gear Solid Integral");
    ps1Row[0] = 1;
    ps1Ember[0] = 1;
    resolves = 0;
    nameTitle = "Name wins"; serialTitle = "Disc title";
    titleReads = nameReads = serialReads = 0;
    runTitles(gCfgTitles, &bdm, 1);
    assert(resolves == 0 && nameReads == 1 && serialReads == 0);
    assert(!strcmp(cfgTitleForRow(&bdm, 0), "Name wins"));

    nameTitle = NULL;
    failNameRead = idKnown = true;
    serialReads = 0;
    runTitles(gCfgTitles, &bdm, 1);
    assert(serialReads == 0 && cfgTitleForRow(&bdm, 0) == NULL);
    failNameRead = idKnown = false;

    nameTitle = NULL; resolvesToId = true;
    titleReads = nameReads = serialReads = 0;
    runTitles(gCfgTitles, &bdm, 1);
    assert(resolves == 1 && !strcmp(resolvedName, "Metal Gear Solid Integral") && resolvedKind == PS1_ROW_CUE);
    assert(nameReads == 1 && serialReads == 1 && !strcmp(cfgTitleForRow(&bdm, 0), "Disc title"));

    titleReads = nameReads = serialReads = 0;
    runTitles(gCfgTitles, &bdm, 1);
    assert(resolves == 1 && nameReads == 1 && serialReads == 1); /* cached ID, no disc read */
    idValue = "SCES_987.65";
    serialTitle = "Verified disc title";
    assert(cfgTitlePrefill(&bdm, 1) == 1);
    runTitles(gCfgTitles, &bdm, 1, true);
    assert(!strcmp(cfgTitleForRow(&bdm, 0), "Verified disc title"));
    idValue = "SLUS_012.34";
    serialTitle = "Disc title";

    ps1Ember[0] = 0; idKnown = false;
    runTitles(gCfgTitles, &bdm, 1);
    assert(resolves == 2 && resolvedKind == PS1_ROW_VCD);
    idKnown = false; resolvesToId = false;
    titleReads = nameReads = serialReads = 0;
    runTitles(gCfgTitles, &bdm, 1);
    assert(resolves == 3 && nameReads == 1 && serialReads == 0 && cfgTitleForRow(&bdm, 0) == NULL);

    bdm.flags = MODE_FLAG_READ_ONLY;
    resolvesBeforeRefresh = resolves;
    titleReads = 0;
    runTitles(gCfgTitles, &bdm, 1);
    assert(resolves == 4 && titleReads == 0); /* retain the full source-specific read-only path */
    resolvesBeforeRefresh = -1;
    bdm.flags = 0;
    ps1Row[0] = 0;
    gCfgTitlesInLists = 0;
    runTitles(gCfgTitles, &bdm, 3);
    assert(resolves == 4); /* off: no disc reads either */

    // An uncertain full-loader result from a split Ember share can be shown
    // for this pass only. A reliable title becomes reusable on the next pass.
    {
        const char *saved = titles[0];
        item_list_t smb = {ETH_MODE, getName, getGame, getConfig};
        gCfgTitlesInLists = ps1Row[0] = ps1Ember[0] = 1;
        splitRoot = unreliableFullRead = true;
        titles[0] = "Serial fallback";
        runTitles(gCfgTitles, &smb, 1);
        assert(!strcmp(cfgTitleForRow(&smb, 0), "Serial fallback"));
        assert(cfgTitlePrefill(&smb, 1) == 1);
        unreliableFullRead = false;
        titles[0] = "Preferred name";
        runTitles(gCfgTitles, &smb, 1, true);
        assert(!strcmp(cfgTitleForRow(&smb, 0), "Preferred name"));
        assert(cfgTitlePrefill(&smb, 1) == 0);
        splitRoot = false; ps1Row[0] = ps1Ember[0] = 0; titles[0] = saved;
        gCfgTitlesInLists = 0; runTitles(gCfgTitles, &smb, 1);
    }

    /* alloc_failure: no table means names, never a crash. */
    gCfgTitlesInLists = 1;
    mallocs = 0;
    mallocFailAt = 0;
    runTitles(gCfgTitles, &bdm, 4);
    assert(cfgTitleForRow(&bdm, 0) == NULL);
    assert(!strcmp(cfgTitleDisplayName(&bdm, 0, names[0]), "Dragon Quest VIII"));
    mallocFailAt = -1;

    // Each C++ cache owns its own table; displayName must not reach the global cache.
    gCfgTitlesInLists = 1;
    CfgTitles isolated;
    runTitles(isolated, &bdm, 1);
    assert(isolated.forRow(&bdm, 0) != NULL && cfgTitleForRow(&bdm, 0) == NULL);
    assert(!strcmp(isolated.displayName(&bdm, 0, names[0]), isolated.forRow(&bdm, 0)));
    isolated.forget(&bdm);
    assert(isolated.forRow(&bdm, 0) == NULL);
    mallocs = 0; mallocFailAt = 2; // first title after the display table and pending rows
    runTitles(gCfgTitles, &bdm, 2);
    assert(cfgTitleForRow(&bdm, 0) == NULL && cfgTitleForRow(&bdm, 1) != NULL);
    mallocFailAt = -1;
    cfgTitleForget(&bdm);
    // Execute the actual menu comparator against the real cache, not a copied sort key.
    char rawA[] = "A filename", rawZ[] = "Z filename";
    submenu_list_t a{{0,0,rawA,-1}}, b{{0,1,rawZ,-1}};
    titles[0] = "Zulu Override"; titles[1] = "Alpha Override";
    runTitles(gCfgTitles, &bdm, 2);
    assert(submenuSortCompare(&a, &b, &bdm) > 0);
    assert(!strcmp(rawA,"A filename") && !strcmp(rawZ,"Z filename"));
    a.item.isFolder = 1;
    assert(submenuSortCompare(&a, &b, &bdm) < 0);
    a.item.isFolder = 0; gCfgTitlesInLists = 0;
    assert(submenuSortCompare(&a, &b, &bdm) < 0);
    cfgTitleForget(&bdm);

    /* memo: a list read before shows its titles at once on the next rebuild, with no CFG read. */
    {
        CfgTitles memo;
        item_list_t hdd = {HDD_MODE, getName, getGame, getConfig};
        int i;
        for (i = 0; i < 8; i++) { titles[i] = NULL; ps1Row[i] = 0; games[i].format = 0; }
        gCfgTitlesInLists = 1;
        titles[0] = "Title Zero"; /* rows 1 and 2 have no title, row 3 has no CFG at all */
        assert(memo.prefill(&hdd, 4) == 4); /* nothing known at publication */
        assert(memo.forRow(&hdd, 0) == NULL);
        configReads = 0;
        runTitles(memo, &hdd, 4);
        assert(configReads == 4 && !strcmp(memo.forRow(&hdd, 0), "Title Zero"));
        memo.forget(&hdd);
        configReads = 0;
        assert(memo.prefill(&hdd, 4) == 0 && configReads == 0); /* every row answered, untitled ones too */
        assert(!strcmp(memo.forRow(&hdd, 0), "Title Zero") && memo.forRow(&hdd, 1) == NULL);
        /* A pure L3 switch keeps positive titles even if their CFG is temporarily
           unreadable, but retries negative memos so newly available titles appear. */
        titles[0] = NULL;
        titles[1] = "Recovered Title";
        runTitles(memo, &hdd, 4, true);
        assert(configReads == 3);
        assert(!strcmp(memo.forRow(&hdd, 0), "Title Zero"));
        assert(!strcmp(memo.forRow(&hdd, 1), "Recovered Title"));
        /* A real refresh still reads all rows, including a formerly positive title. */
        configReads = 0;
        runTitles(memo, &hdd, 4);
        assert(configReads == 4 && memo.forRow(&hdd, 0) == NULL);
        /* a changed title arrives with the pass after the rows */
        titles[0] = "Title Changed";
        runTitles(memo, &hdd, 4);
        memo.forget(&hdd);
        assert(memo.prefill(&hdd, 4) == 0 && !strcmp(memo.forRow(&hdd, 0), "Title Changed"));
        /* the other view is keyed apart: a PS1 row of the same name is not answered by the PS2 one */
        ps1Row[0] = 1;
        assert(memo.prefill(&hdd, 1) == 1 && memo.forRow(&hdd, 0) == NULL);
        ps1Row[0] = 0;
        /* switched off: no table, no misses */
        gCfgTitlesInLists = 0;
        assert(memo.prefill(&hdd, 4) == 0);
        gCfgTitlesInLists = 1;
    } /* the destructor frees the table and the memo (ASan checks) */
    /* Two equal display names with different PS2 startup IDs have different CFG titles. */
    {
        CfgTitles memo;
        item_list_t hdd = {HDD_MODE, getName, getGame, getConfig};
        const char *oldName = names[1];
        names[1] = names[0];
        startups[0] = "SLUS_210.41"; startups[1] = "SLUS_210.44";
        titles[0] = "First Game"; titles[1] = "Second Game";
        gCfgTitlesInLists = 1;
        runTitles(memo, &hdd, 2);
        memo.forget(&hdd);
        configReads = 0;
        assert(memo.prefill(&hdd, 2) == 0);
        runTitles(memo, &hdd, 2, true);
        assert(configReads == 0);
        assert(!strcmp(memo.forRow(&hdd, 0), "First Game"));
        assert(!strcmp(memo.forRow(&hdd, 1), "Second Game"));
        startups[0] = startups[1] = NULL; names[1] = oldName;
    }
    // Retain distinct keys across collisions and repeated table growth.
    {
        CfgTitles memo;
        item_list_t hdd = {HDD_MODE, getName, getGame, getConfig};
        char key[32], title[32];
        const char *oldTitle = titles[0];
        startups[0] = key;
        titles[0] = title;
        for (int i = 0; i < 512; ++i) {
            snprintf(key, sizeof(key), "Key %d", i);
            snprintf(title, sizeof(title), "Title %d", i);
            runTitles(memo, &hdd, 1, true);
        }
        for (int i = 511; i >= 0; --i) {
            snprintf(key, sizeof(key), "Key %d", i);
            snprintf(title, sizeof(title), "Title %d", i);
            assert(memo.prefill(&hdd, 1, true) == 0);
            assert(!strcmp(memo.forRow(&hdd, 0), title));
        }
        startups[0] = NULL;
        titles[0] = oldTitle;
    }
    /* Same-name rows on different APA partitions keep distinct titles. */
    {
        CfgTitles memo;
        item_list_t hdd = {HDD_MODE, getName, getGame, getConfig};
        hdd.flags = MODE_FLAG_READ_ONLY;
        const char *oldName = names[1];
        names[1] = names[0];
        ps1Row[0] = ps1Row[1] = 1;
        ps1Ember[0] = ps1Ember[1] = 0;
        partitionRoots[0] = "hdd0:__.POPS1";
        partitionRoots[1] = "hdd0:__.POPS2";
        titles[0] = "First APA title"; titles[1] = "Second APA title";
        runTitles(memo, &hdd, 2);
        memo.forget(&hdd);
        assert(memo.prefill(&hdd, 2) == 0);
        runTitles(memo, &hdd, 2, true);
        assert(!strcmp(memo.forRow(&hdd, 0), "First APA title"));
        assert(!strcmp(memo.forRow(&hdd, 1), "Second APA title"));
        names[1] = oldName;
        ps1Row[0] = ps1Row[1] = 0;
        partitionRoots[0] = partitionRoots[1] = NULL;
    }
    /* Equal VCD and Ember names can fall back to different disc-ID CFGs. */
    {
        CfgTitles memo;
        item_list_t hdd = {HDD_MODE, getName, getGame, getConfig};
        hdd.flags = MODE_FLAG_READ_ONLY;
        const char *oldName = names[1];
        names[1] = names[0];
        ps1Row[0] = ps1Row[1] = 1;
        ps1Ember[0] = 0; ps1Ember[1] = 1;
        titles[0] = "VCD Title"; titles[1] = "Ember Title";
        runTitles(memo, &hdd, 2);
        memo.forget(&hdd);
        configReads = 0;
        assert(memo.prefill(&hdd, 2) == 0);
        runTitles(memo, &hdd, 2, true);
        assert(configReads == 0);
        assert(!strcmp(memo.forRow(&hdd, 0), "VCD Title"));
        assert(!strcmp(memo.forRow(&hdd, 1), "Ember Title"));
        names[1] = oldName;
        ps1Row[0] = ps1Row[1] = ps1Ember[0] = ps1Ember[1] = 0;
    }
    /* A real refresh retires the unseen view; a new device generation also
       retires the visible view before prefill, even if its names are identical. */
    {
        CfgTitles memo;
        item_list_t hdd = {HDD_MODE, getName, getGame, getConfig};
        hdd.flags = MODE_FLAG_READ_ONLY;
        ps1Row[0] = 1;
        titles[0] = "Old PS1";
        assert(memo.prefill(&hdd, 1, true, 7) == 1);
        drain(memo, &hdd, 1);
        memo.forget(&hdd);
        ps1Row[0] = 0;
        assert(memo.prefill(&hdd, 0, true, 7) == 0);
        drain(memo, &hdd, 0);
        ps1Row[0] = 1;
        configReads = 0;
        assert(memo.prefill(&hdd, 1, true, 7) == 0);
        drain(memo, &hdd, 1);
        assert(configReads == 0 && !strcmp(memo.forRow(&hdd, 0), "Old PS1"));
        memo.forget(&hdd);
        ps1Row[0] = 0;
        titles[0] = "PS2";
        assert(memo.prefill(&hdd, 1, true, 7) == 1);
        drain(memo, &hdd, 1);
        memo.forget(&hdd);
        ps1Row[0] = 1;
        assert(memo.prefill(&hdd, 1, true, 7) == 0);
        assert(!strcmp(memo.forRow(&hdd, 0), "Old PS1"));
        memo.forget(&hdd);
        ps1Row[0] = 0;
        assert(memo.prefill(&hdd, 1, false, 7) == 0);
        drain(memo, &hdd, 1);
        memo.forget(&hdd);
        ps1Row[0] = 1;
        titles[0] = "New PS1";
        assert(memo.prefill(&hdd, 1, true, 7) == 1 && memo.forRow(&hdd, 0) == NULL);
        drain(memo, &hdd, 1);
        assert(!strcmp(memo.forRow(&hdd, 0), "New PS1"));
        memo.forget(&hdd);
        titles[0] = "Replacement PS1";
        assert(memo.prefill(&hdd, 1, true, 8) == 1 && memo.forRow(&hdd, 0) == NULL);
        drain(memo, &hdd, 1);
        assert(!strcmp(memo.forRow(&hdd, 0), "Replacement PS1"));
        memo.forget(&hdd);
        ps1Row[0] = 0;
        // An empty view still invalidates other views on a generation change.
        assert(memo.prefill(&hdd, 0, true, 9) == 0);
        drain(memo, &hdd, 0);
        ps1Row[0] = 1;
        assert(memo.prefill(&hdd, 1, true, 9) == 1);
        drain(memo, &hdd, 1);
        memo.forget(&hdd);
        ps1Row[0] = 0;
        assert(memo.prefill(&hdd, 0, false, 9) == 0);
        drain(memo, &hdd, 0);
        ps1Row[0] = 1;
        assert(memo.prefill(&hdd, 1, true, 9) == 1);
        drain(memo, &hdd, 1);
        memo.forget(&hdd);
        ps1Row[0] = 0;
        // Reuse revoked after the early refresh: a full refresh must clear unseen memos.
        titles[0] = "Early PS2";
        assert(memo.prefill(&hdd, 1, true, 9) == 1);
        drain(memo, &hdd, 1);
        titles[0] = "Revalidated PS2";
        memo.prefill(&hdd, 1, false, 9);
        configReads = 0;
        drain(memo, &hdd, 1);
        assert(configReads == 1 && !strcmp(memo.forRow(&hdd, 0), "Revalidated PS2"));
        memo.forget(&hdd);
        ps1Row[0] = 1;
        assert(memo.prefill(&hdd, 1, true, 9) == 1);
        ps1Row[0] = 0;
    }
    opens = closes = openError = 0;
    // UDPFS title scans must leave the shared channel free for selected and visible artwork.
    {
        item_list_t udp = {UDPFS_MODE, getName, getGame, getConfig};
        udpModule.support = &udp;
        auto startPass = [&]() { cfgTitlePrefill(&udp, rowCount, false, generation); };
        auto step = [&]() {
            if (gCfgTitles.resolveNext(&udp)) gCfgTitles.finishPass(UDPFS_MODE);
        };
        auto runPass = [&]() {
            startPass();
            int left = 21000;
            while (gCfgTitles.pending(UDPFS_MODE)) { assert(--left > 0); step(); }
        };
        names[0] = "Croc"; names[1] = "Crypt Killer";
        strcpy(games[0].name, names[0]); strcpy(games[1].name, names[1]);
        ps1Row[0] = ps1Row[1] = ps1Ember[0] = 1; ps1Ember[1] = 0;
        rowCount = 2; titleReads = nameReads = serialReads = resolves = 0;
        idKnown = false; resolvesToId = true; nameTitle = NULL; serialTitle = "Disc title";
        gCfgTitlesInLists = 0;
        runPass();
        assert(!opens);
        gCfgTitlesInLists = 1; gAutosort = AUTOSORT_AZ;
        runPass();
        assert(opens == 1 && closes == 1 && !resolves && !titleReads && !gCfgTitles.pending(UDPFS_MODE));
        openError = ENOENT;
        runPass();
        assert(opens == 2 && closes == 1 && !resolves && !titleReads && !gCfgTitles.pending(UDPFS_MODE));
        openError = 0;
        files[0] = "cRoC.CFG"; files[1] = "SLUS_012.34.Title.cfg"; files[2] = "notes.txt";
        nameTitle = "Name wins";
        runPass();
        assert(opens == 3 && closes == 2 && nameReads == 1 && !resolves && !gCfgTitles.pending(UDPFS_MODE));
        assert(!strcmp(cfgTitleForRow(&udp, 0), nameTitle) && cfgTitleForRow(&udp, 1) == NULL);

        // A newly added serial file is discovered on refresh. One idle action handles one
        // unknown row, even when both cores need an ID. Busy frames consume no work.
        files[0] = "slus_012.34.CFG"; files[1] = NULL; nameTitle = NULL;
        startPass();
        assert(opens == 3 && !resolves && !serialReads && gCfgTitles.pending(UDPFS_MODE));
        guiInactiveFrames = 2; menuReadIdleTitle();
        guiInactiveFrames = 180; artBusy = true; menuReadIdleTitle();
        artBusy = false; viewPending = true; menuReadIdleTitle();
        viewPending = false; bgmBusy = true; menuReadIdleTitle();
        assert(!resolves && !serialReads && !sorts);
        MenuItem active{&udp};
        MenuSelection selection{&active};
        selected_item = &selection;
        bgmBusy = false; ioBusy = true; menuQueueIdleTitle();
        assert(!titleActions);
        ioBusy = false; menuQueueIdleTitle();
        assert(titleActions == 1);
        bgmBusy = false; menuReadIdleTitle();
        assert(opens == 4 && !resolves && directory.next == 1);
        artBusy = true; menuReadIdleTitle();
        assert(directory.next == 1 && !resolves);
        artBusy = false; menuReadIdleTitle();
        assert(resolves == 1 && resolvedKind == PS1_ROW_CUE && serialReads == 1 && !sorts);
        assert(!strcmp(cfgTitleForRow(&udp, 0), serialTitle) && gCfgTitles.pending(UDPFS_MODE));
        // USB hotplug clears the shared ID memo; the unchanged UDPFS list still owns its row IDs.
        ++generation;
        idKnown = false; sortAllocateFails = true; menuReadIdleTitle();
        assert(resolves == 2 && !sorts && gCfgTitles.pending(UDPFS_MODE));
        sortAllocateFails = false; sortEnqueueFails = true; menuReadIdleTitle();
        assert(resolves == 2 && !sorts && gCfgTitles.pending(UDPFS_MODE));
        sortEnqueueFails = false; menuReadIdleTitle();
        assert(resolves == 2 && resolvedKind == PS1_ROW_VCD && serialReads == 2 && sorts == 1);
        assert(!strcmp(cfgTitleForRow(&udp, 1), serialTitle) && !gCfgTitles.pending(UDPFS_MODE) && opens == 4);

        // Cached/filename IDs are immediate. A known mismatch never opens a missing serial CFG.
        files[0] = "Croc.cfg"; files[1] = "SLUS_012.34.cfg"; nameTitle = "Preferred";
        runPass();
        assert(!strcmp(cfgTitleForRow(&udp, 0), nameTitle) && !strcmp(cfgTitleForRow(&udp, 1), serialTitle));
        assert(!gCfgTitles.pending(UDPFS_MODE) && resolves == 2 && serialReads == 3);
        files[0] = "LSP99016.101.cfg"; files[1] = NULL;
        runPass();
        assert(serialReads == 3 && nameReads == 2);
        idValue = "LSP99016.101"; runPass();
        assert(serialReads == 5);
        files[0] = "LSP99016.10.cfg"; idValue = "LSP99016.10"; runPass();
        assert(serialReads == 7);
        idValue = "SLUS_012.34"; nameTitle = NULL;

        // An unreadable/partial directory is inconclusive. Keep real CFG reads available.
        for (int failure = 0; failure < 4; ++failure) {
            files[0] = failure == 3 ? "" : "other.cfg";
            openError = failure == 0 ? EIO : 0;
            readError = failure == 1 ? EIO : 0;
            closeError = failure == 2 ? -1 : 0;
            titleReads = 0;
            runPass();
            assert(titleReads == 4 && !strcmp(cfgTitleForRow(&udp, 1), serialTitle));
        }
        openError = readError = closeError = 0;

        // A large CFG folder must still answer exactly: no probe for a name it does not list.
        bulkFiles = 20000; files[0] = NULL; idKnown = true;
        nameReads = 0;
        runPass();
        assert(nameReads == 0);
        bulkFiles = 0;

        files[0] = "SLUS_012.34.cfg"; idKnown = false;
        startPass();
        int closed = closes;
        menuReadIdleTitle();
        cfgTitleForget(&udp);
        assert(closes == closed + 1);
        menuReadIdleTitle();
        assert(!gCfgTitles.pending(UDPFS_MODE) && resolves == 2);
        startPass();
        cfgTitlePrefill(&udp, 0, false, ++generation); // a real list replacement cancels the pass
        menuReadIdleTitle();
        assert(!gCfgTitles.pending(UDPFS_MODE) && resolves == 2);

        rowCount = 1;
        strcpy(games[0].name, "SLUS_012.34.Croc");
        names[0] = games[0].name;
        idKnown = false; runPass();
        assert(!strcmp(cfgTitleForRow(&udp, 0), serialTitle));
        assert(!gCfgTitles.pending(UDPFS_MODE) && resolves == 2);

        strcpy(games[0].name, "Croc");
        resolvesToId = false; idCanRetry = true; startPass(); step();
        menuReadIdleTitle();
        assert(resolves == 3 && gCfgTitles.pending(UDPFS_MODE) && !cfgTitleForRow(&udp, 0));
        idKnown = true; // artwork has found the ID in the meantime
        guiFrameId += 119; menuReadIdleTitle();
        assert(!cfgTitleForRow(&udp, 0) && resolves == 3);
        ++guiFrameId; menuReadIdleTitle();
        assert(!strcmp(cfgTitleForRow(&udp, 0), serialTitle) && !gCfgTitles.pending(UDPFS_MODE) && resolves == 3);

        idKnown = idCanRetry = false; startPass(); step();
        menuReadIdleTitle(); // a terminal miss is not queued forever
        assert(!gCfgTitles.pending(UDPFS_MODE) && resolves == 4);
        // An ISO-only page has known keys. Never list unrelated files.
        ps1Row[0] = 0;
        int previousOpens = opens, previousReads = configReads;
        startPass();
        assert(opens == previousOpens && configReads == previousReads);
        menuReadIdleTitle();
        assert(opens == previousOpens && configReads == previousReads + 1);
        // Ignore backup names. A listing yields even on discarded entries.
        ps1Row[0] = 1;
        files[0] = "Croc.cfg.bak"; files[1] = "SLUS_012.34.cfg.bak"; files[2] = NULL;
        int previousTitles = titleReads;
        startPass();
        menuReadIdleTitle();
        assert(directory.next == 1 && titleReads == previousTitles);
        menuReadIdleTitle();
        assert(directory.next == 2 && titleReads == previousTitles);
        menuReadIdleTitle();
        assert(!gCfgTitles.pending(UDPFS_MODE) && titleReads == previousTitles && resolves == 4);
        // A mixed BDM page shares the worker with later device probes. No
        // directory, disc or per-game CFG reads belong in the connect pass.
        active.userdata = &bdm;
        rowCount = 2;
        udpModule.support = &bdm;
        ps1Row[0] = 1; ps1Ember[0] = 1; ps1Row[1] = 0;
        titles[1] = "PS2 title";
        startups[1] = "MyISO";
        files[0] = "MyISO.cfg"; files[1] = NULL;
        idKnown = false; resolvesToId = true;
        opens = resolves = titleReads = configReads = 0;
        mallocs = 0;
        cfgTitlePrefill(&bdm, 2, false, generation);
        printf("Cold BDM title setup, two rows: %d allocations\n", mallocs);
        assert(mallocs == 2); // one display table and one pass, no per-row keys
        assert(!opens && !resolves && !titleReads && !configReads);
        active.userdata = &udp;
        menuQueueIdleTitle(); menuReadIdleTitle();
        assert(!opens && !configReads && gCfgTitles.pending(BDM_MODE));
        active.userdata = &bdm;
        artBusy = true; menuQueueIdleTitle(); menuReadIdleTitle();
        assert(!opens && !resolves && !configReads);
        mounted = false; artBusy = false; menuQueueIdleTitle(); menuReadIdleTitle();
        assert(!opens && !resolves && !configReads);
        // Music under its resume watermark cannot prevent all title work.
        // A long local directory yields, even when the pad stays idle.
        mounted = true; bulkFiles = 20; bgmBusy = true;
        guiInactiveFrames = 240; guiFrameId += 240;
        menuQueueIdleTitle(); menuReadIdleTitle();
        assert(opens == 1 && directory.next == 16 && !configReads);
        guiFrameId += 239; menuReadIdleTitle();
        assert(directory.next == 16 && !configReads);
        ++guiFrameId; artBusy = true; menuReadIdleTitle();
        assert(directory.next == 16 && !configReads);
        artBusy = false; menuReadIdleTitle();
        bgmBusy = false; bulkFiles = 0;
        assert(opens == 1 && !resolves && !titleReads);
        assert(configReads == 1 && !strcmp(cfgTitleForRow(&bdm, 1), "PS2 title"));
        // An empty directory must not turn into a full config read per ISO.
        files[0] = NULL;
        cfgTitlePrefill(&bdm, 2, false, generation);
        menuReadIdleTitle();
        assert(!gCfgTitles.pending(BDM_MODE) && configReads == 1 && !cfgTitleForRow(&bdm, 1));
        files[0] = "SLUS_012.34.cfg";
        cfgTitlePrefill(&bdm, 2, false, generation);
        menuReadIdleTitle();
        assert(resolves == 1 && !strcmp(cfgTitleForRow(&bdm, 0), serialTitle));
        cfgTitleForget(&bdm);
        menuReadIdleTitle();
        assert(configReads == 1 && !cfgTitleForRow(&bdm, 0));
        item_list_t fav = {FAV_MODE, getName, getGame, getConfig};
        favSource[0] = APP_MODE; favSource[1] = UDPFS_MODE;
        active.userdata = udpModule.support = &fav;
        int previousSorts = sorts;
        cfgTitlePrefill(&fav, 2, false, generation);
        assert(configReads == 1);
        menuQueueIdleTitle(); menuReadIdleTitle();
        assert(configReads == 2 && !gCfgTitles.pending(FAV_MODE) && sorts == previousSorts);
        assert(!strcmp(cfgTitleForRow(&fav, 1), "PS2 title"));
        cfgTitleForget(&fav);
        // A favourite is read from its own device. While music needs the bus, the paced step leaves the favourites
        // on MMCE and MX4SIO, as it leaves those devices' own pages, and reads the ones elsewhere.
        {
            item_list_t mixed = {FAV_MODE, getName, getGame, getConfig};
            favSource[0] = MMCE_MODE; favSource[1] = sio2Mode = BDM_MODE_LAST; favSource[2] = UDPFS_MODE;
            ps1Row[0] = ps1Row[1] = ps1Row[2] = 0;
            titles[0] = "On MMCE"; titles[1] = "On MX4SIO"; titles[2] = "On the network";
            rowCount = 3;
            active.userdata = udpModule.support = &mixed;
            cfgTitlePrefill(&mixed, 3, false, generation);
            const int reads = configReads;
            auto idleSteps = [](int steps) {
                for (int i = 0; i < steps; i++) {
                    guiInactiveFrames = 240; guiFrameId += 240;
                    menuQueueIdleTitle(); menuReadIdleTitle();
                }
            };
            bgmBusy = true;
            idleSteps(4);
            assert(configReads == reads + 1 && !strcmp(cfgTitleForRow(&mixed, 2), "On the network"));
            assert(!cfgTitleForRow(&mixed, 0) && !cfgTitleForRow(&mixed, 1) && gCfgTitles.pending(FAV_MODE));
            bgmBusy = false;
            idleSteps(2);
            assert(configReads == reads + 3 && !gCfgTitles.pending(FAV_MODE));
            assert(!strcmp(cfgTitleForRow(&mixed, 0), "On MMCE") && !strcmp(cfgTitleForRow(&mixed, 1), "On MX4SIO"));
            cfgTitleForget(&mixed);
            sio2Mode = -1; titles[1] = "PS2 title"; rowCount = 2;
        }
        // Other sources keep their own per-row config paths, never a BDM directory.
        ps1Row[0] = 0;
        titles[0] = "First";
        for (int mode : {HDD_MODE, ETH_MODE, HTTP_MODE}) {
            item_list_t page = {mode, getName, getGame, getConfig};
            active.userdata = udpModule.support = &page;
            int reads = configReads, dirs = opens;
            cfgTitlePrefill(&page, 2, false, generation);
            assert(configReads == reads && gCfgTitles.pending(mode));
            menuQueueIdleTitle(); menuReadIdleTitle();
            assert(configReads == reads + 1 && opens == dirs && gCfgTitles.pending(mode));
            active.userdata = &fav;
            menuQueueIdleTitle(); menuReadIdleTitle();
            assert(configReads == reads + 1);
            active.userdata = &page;
            menuQueueIdleTitle(); menuReadIdleTitle();
            assert(configReads == reads + 2 && !gCfgTitles.pending(mode));
            assert(!strcmp(cfgTitleForRow(&page, 1), "PS2 title"));
            cfgTitleForget(&page);
        }
        // SIO2 devices (MMCE) skip idle title CFG reads while BGM reserve is low, and run once BGM allows.
        for (int mode : {MMCE_MODE, MMCE_MODE1}) {
            item_list_t page = {mode, getName, getGame, getConfig};
            active.userdata = udpModule.support = &page;
            int reads = configReads, dirs = opens;
            cfgTitlePrefill(&page, 2, false, generation);
            assert(configReads == reads && gCfgTitles.pending(mode));
            bgmBusy = true;
            menuQueueIdleTitle(); menuReadIdleTitle();
            assert(configReads == reads && opens == dirs && gCfgTitles.pending(mode));
            bgmBusy = false;
            menuQueueIdleTitle(); menuReadIdleTitle();
            assert(configReads == reads + 1 && opens == dirs && gCfgTitles.pending(mode));
            cfgTitleForget(&page);
        }
        selected_item = NULL;
    }
    assert(locks == unlocks);
    puts("ok");
    return 0;
}
'''

with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / "titles.cpp"
    src.write_text(harness + source + tests, encoding="utf-8")
    for flags in ([], ["-DRETROACHIEVEMENTS"]):  # standard and RA builds (badge prefix)
        exe = Path(tmp) / ("titles%s.exe" % ("_ra" if flags else ""))
        subprocess.run(["c++", "-std=c++17", *(["-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-no-pie"] if os.name != "nt" else []), "-Wall", "-Werror", "-Wno-unused-function", *flags, str(src), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)

# Wiring: refresh after each scan; rows and sorting draw through the display name; off by default.
opl = (ROOT / "src/app/opl.cpp").read_text(encoding="utf-8")
update = opl[opl.index("static void updateMenuFromGameList("):]
update = update[:update.index("\n}\n")]
# Cached titles precede any row. Cold PS1 rows become visible before slow CFG
# reads, and only a clean same-generation view switch can reuse known titles.
prefill = update.index("cfgTitlePrefill(mdl->support, count, reuseCfgTitles, cfgGeneration)")
assert update.index("cfgTitleForget(mdl->support);") < update.index("gsOf(mdl->support)->update(mdl->support)") < prefill
late = update.index("cfgTitlePrefill(mdl->support, count, false, lateCfgGeneration)")
assert prefill < update.index("guiDeferUpdate(gup);") < update.index("libViewFinishPending(") < late < update.index("GUI_OP_SORT")
assert "cfgTitleRefresh(" not in update
# A new list opens at its top (or at the kept row): only the later title sort keeps the cursor where it is.
assert "preserveSelection" not in update
assert "cfgScanGeneration == cfgGeneration && viewTransition" in update
assert "reuseCfgTitles && !libViewCanReusePending" in update
assert "gup->submenu.text = mdl->support->mode == FAV_MODE ? const_cast<char *>(favGetItemDisplay(i)) : gsOf(mdl->support)->name(mdl->support, i);" in update  # identity unchanged
menusys = (ROOT / "src/ui/menusys.cpp").read_text(encoding="utf-8")
sort = menusys[menusys.index("static const char *submenuSortText("):menusys.index("\n}\n", menusys.index("static int submenuSortCompare("))]
assert "cfgTitleSortName(support, row->item.id, text)" in sort and "vcdDisplayNameForRow" not in sort
themes = (ROOT / "src/gfx/themeelems.cpp").read_text(encoding="utf-8")
assert "host::library().listDisplayName(list, ps->item.id, submenuItemGetText(&ps->item))" in themes
assert 'include/cfgtitle.h' not in themes
host = (ROOT / "src/app/host.cpp").read_text(encoding="utf-8")
assert "return cfgTitleDisplayName(itemList, id, text);" in host
assert menusys.count("cfgTitleDisplayName(") >= 2  # both game-menu headers
settings = (ROOT / "src/core/settings.cpp").read_text(encoding="utf-8")
assert "intSetting(CONFIG_OPL_CFG_TITLES, &gCfgTitlesInLists, 0)" in settings
dialogs = (ROOT / "src/ui/dialogs.cpp").read_text(encoding="utf-8")
assert "UICFG_CFG_TITLES, 1, 1, _STR_HINT_CFG_TITLES_RENAME," in dialogs
gui = (ROOT / "src/ui/guisettings.cpp").read_text(encoding="utf-8")
assert gui.count("diaGetInt(ui, UICFG_CFG_TITLES") == 1
# A flip must rebuild every game list: mark the pages dirty (each NeedsUpdate consumes it) and
# queue HTTP too, which oplQueueLibraryDeviceUpdates leaves out.
refresh = gui[gui.index("static void guiRefreshCfgTitles(void)\n{"):]
refresh = refresh[:refresh.index("\n}\n")]
assert "libViewMarkAllDirty();" in refresh and "oplQueueLibraryDeviceUpdates();" in refresh and "httpGetObject(0)" in refresh
assert gui.count("guiRefreshCfgTitles();") == 4  # the CFG-title and Show Hidden Games flip (Interface), the RA badge (#1039) flip, the All Games flip, the Show Hidden Games restore
base = (ROOT / "lng/tmpl/_base.yml").read_text(encoding="utf-8")
assert base.index("- label: CFG_TITLES") > base.index("- label: AUTO_VMC_TIMEOUT")
frame = (ROOT / "src/ui/gui.cpp").read_text(encoding="utf-8")
loop = frame[frame.index("void Gui::mainLoop()"):frame.index("/* Render ONE frame")]
assert loop.index("show();") < loop.index("frameHook_();") < loop.index("menuQueueIdleTitle();")
queue = menusys[menusys.index("void menuQueueIdleTitle()"):menusys.index("// ---- The letter menu")]
assert queue.index("ioHasPendingRequests()") < queue.index("&menuReadIdleTitle")
assert "titleMode = list ? list->mode : -1;" in queue
print("PASS: CFG titles preserve game identity and defer all sources behind artwork")

# Execute the settings refresh helper: dirty flags alone do not enqueue HDD or
# HTTP, and Favorites must resolve after every enabled source has been queued.
helper = gui[gui.index("static void guiRefreshCfgTitles(void)\n{"):]
helper = helper[:helper.index("\n}") + 2]
with tempfile.TemporaryDirectory() as tmp:
    cpp, exe = Path(tmp) / "refresh.cpp", Path(tmp) / "refresh"
    cpp.write_text(r'''
#include <cassert>
#include <vector>
#include <cstddef>
static std::vector<int> events;
static void libViewMarkAllDirty(){events.push_back(100);}
static void oplQueueLibraryDeviceUpdates(){events.push_back(101);}
#if LITE_HAS_TCPIP
struct item_list_t {int enabled,mode;};
static item_list_t http{1,14};
static bool present=true;
enum {IO_MENU_UPDATE_DEFFERED=1};
static item_list_t *httpGetObject(int){return present?&http:nullptr;}
static void ioPutRequest(int type,int *mode){assert(type==1);events.push_back(*mode);}
#endif
static void loadFavourites(){events.push_back(102);}
''' + helper + r'''
int main(){
#if LITE_HAS_TCPIP
 guiRefreshCfgTitles(); assert((events==std::vector<int>{100,101,14,102}));
 events.clear();http.enabled=0;
 guiRefreshCfgTitles(); assert((events==std::vector<int>{100,101,102}));
 events.clear();present=false;
#endif
 guiRefreshCfgTitles(); assert((events==std::vector<int>{100,101,102}));
}
''', encoding="utf-8")
    for network in (0, 1):
        subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", f"-DLITE_HAS_TCPIP={network}",
                        str(cpp), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)

# Source rebuilds precede Favorites resolution even for HTTP, and toggling does
# not depend on automatic refresh or the PS1-capable-only device queue.
assert refresh.index('libViewMarkAllDirty();') < refresh.index('oplQueueLibraryDeviceUpdates();')
assert refresh.index('ioPutRequest(IO_MENU_UPDATE_DEFFERED, &http->mode);') < refresh.index('loadFavourites();')
assert gui.count('diaSetInt(ui, UICFG_CFG_TITLES') == 1
