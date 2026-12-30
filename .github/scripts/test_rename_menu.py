"""Rename does what the list shows, and says so when it cannot (#937).

With Show CFG Titles in Game Lists on, a row shows the Title from its game's CFG. Rename changed the file name
behind it, so the list looked as if nothing had happened. A name the drive refuses, or one that is taken, was
dropped without a word, and so was every rename on a server that knows no such request.

The real menuRenameGame of src/ui/menusys.cpp runs here over a list of one game:

- a row that shows its CFG title opens with that title and gets a new one; its file keeps its name;
- a row that shows its file name still has the file renamed, by a source that can do that;
- a game whose file cannot get another name gets a title with the setting on, and an explanation without it;
- whatever refuses the new name is shown, with the name; Cancel and an unchanged name do nothing.
"""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
menu = (root / 'src/ui/menusys.cpp').read_text(encoding='utf-8')
start = menu.index('typedef struct\n{\n    item_list_t *support;\n    int id;\n    int favourited;')
end = menu.index('\n}\n', menu.index('static void menuRenameGame(')) + 3

HARNESS = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#define CFG_TITLE_MAX 128
#define ISO_GAME_NAME_MAX 160
enum { FAV_MODE = 1, BDM_MODE, IO_MENU_UPDATE_DEFFERED, SFX_MESSAGE, GUI_SCREEN_MAIN };
enum { _STR_NONE, _STR_FAV_MSG, _STR_FAV_PERSISTENCE_MSG, _STR_RENAME, _STR_MENU_ROW_CHANGED, _STR_FM_FAILED,
       _STR_FM_ERR_EXISTS, _STR_FM_ERR_NAME, _STR_RENAME_UNSUPPORTED };
static const char *const texts[] = {"", "%s not in Favorites", "%s not for a favorite", "Rename", "changed", "%s: %s",
                                    "taken", "bad name", "not here"};
static const char *_l(int id) { return texts[id]; }
struct item_list_t { int mode; };
struct config_set_t {};
struct submenu_item_t { int id, favourited, isFolder; char *text; };
struct submenu_list_t { submenu_item_t item; };
struct menu_item_t { void *userdata; submenu_list_t *current; };
struct menu_list_t { menu_item_t *item; };
static menu_list_t *selected_item;
static submenu_list_t *gameMenu;
static config_set_t *itemConfig;
static int gEnableWrite = 1, gCfgTitlesInLists;
static std::string said, typed, opened, file, title;
static int keyboards, refusal, updates, dirty, paused, stale;
static bool cancel, canRename = true;
static void guiLock() {}
static void guiUnlock() {}
static void guiExecDeferredOps() {}
static void ioBlockOps(int on) { paused = on; }
static void ioBlockOpsTimed(int on, int) { paused = on; }
static int ioHasPendingRequests() { return 0; }
static int guiRenderProbeFrame() { return 0; }
static int guiMsgBox(const char *text, int, void *) { said = text; return 1; }
static void menuReleaseConfig(config_set_t *) {}
static void menuInvalidateConfig() { stale = 0; }
static void guiSwitchScreen(int) {}
static void submenuDestroy(submenu_list_t **) {}
static int menuCheckParentalLock() { return 0; }
static void sfxPlay(int) {}
static void libViewMarkDirty(int) { dirty++; }
static void ioPutRequest(int, void *) { updates += !paused; }
static const char *cfgTitleForRow(item_list_t *, int) { return gCfgTitlesInLists && !title.empty() ? "RA shown" : NULL; }
static const char *cfgTitleSortName(item_list_t *, int, const char *text) { return title.empty() ? text : title.c_str(); }
static int cfgTitleRename(item_list_t *, int, const char *name)
{
    if (!paused)
        exit(2); // the menu thread may use the device only while the I/O worker is paused
    if (refusal == 0) {
        title = name;
        stale = 1; // the CFG the menu read for this row before still has the old title
    }
    return refusal;
}
struct Source
{
    bool renames(item_list_t *, int) { return canRename; }
    int nameLength(item_list_t *, int) { return 161; }
    int rename(item_list_t *, int, char *name)
    {
        if (!paused)
            exit(2);
        if (refusal == 0 && canRename)
            file = name;
        return refusal;
    }
};
static Source source;
static Source *gsOf(item_list_t *) { return &source; }
static int guiShowKeyboard(char *text, int size)
{
    keyboards++;
    opened = text;
    if (cancel)
        return 0;
    snprintf(text, size, "%s", typed.c_str());
    return 1;
}
@SPAN@
static int failures;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL: %s (file \"%s\", title \"%s\", said \"%s\", opened \"%s\")\n", m, file.c_str(), title.c_str(), said.c_str(), opened.c_str()); failures++; } } while (0)
static item_list_t page = {BDM_MODE};
static submenu_list_t row;
static menu_item_t item = {&page, &row};
static menu_list_t selection = {&item};
static void run(const char *fileName, const char *cfgTitle, bool titlesOn, bool able, const char *input, int why = 0)
{
    static char name[64];
    snprintf(name, sizeof(name), "%s", fileName);
    file = fileName;
    title = cfgTitle;
    row.item = {0, 0, 0, name};
    selected_item = &selection;
    gCfgTitlesInLists = titlesOn;
    canRename = able;
    refusal = why;
    cancel = input == NULL;
    typed = input != NULL ? input : "";
    said = opened = "";
    keyboards = updates = dirty = paused = stale = 0;
    menuRenameGame(&gameMenu);
    if (paused) {
        printf("FAIL: the I/O worker is still paused\n");
        failures++;
    }
}
int main()
{
    run("INinja", "I-Ninja", true, true, "I-Ninja (USA)");
    CHECK(opened == "I-Ninja", "a row that shows its title opens with the title, without the RA mark");
    CHECK(title == "I-Ninja (USA)" && file == "INinja", "the title changes, not the file");
    CHECK(dirty == 1 && updates == 1 && stale == 0, "the list is built again, and the CFG read before the change is dropped");

    run("INinja", "", true, true, "Ninja: I");
    CHECK(opened == "INinja" && file == "Ninja: I" && title.empty() && updates == 1, "a row that shows its file name has the file renamed");
    run("INinja", "I-Ninja", false, true, "Ninja");
    CHECK(opened == "INinja" && file == "Ninja" && title == "I-Ninja", "with the setting off, the file is renamed whatever the CFG says");

    run("INinja", "", false, false, "Ninja");
    CHECK(keyboards == 0 && said == "not here" && file == "INinja", "a page that cannot rename says so before the keyboard");
    run("INinja", "", true, false, "Ninja");
    CHECK(opened == "INinja" && title == "Ninja" && file == "INinja" && said.empty(), "with titles on, such a page gives the game a title");

    run("INinja", "", true, true, "Taken", _STR_FM_ERR_EXISTS);
    CHECK(said == "Taken: taken" && file == "INinja", "a refused file name is shown with the reason");
    run("INinja", "I-Ninja", true, true, " ", _STR_FM_ERR_NAME);
    CHECK(said == " : bad name" && title == "I-Ninja", "a refused title is shown with the reason");

    run("INinja", "I-Ninja", true, true, "I-Ninja");
    CHECK(updates == 0 && dirty == 0 && said.empty(), "an unchanged name does nothing");
    run("INinja", "I-Ninja", true, true, NULL);
    CHECK(keyboards == 1 && updates == 0 && title == "I-Ninja" && file == "INinja", "Cancel does nothing");
    return failures != 0;
}
'''

with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    (work / 'menu.cpp').write_text(HARNESS.replace('@SPAN@', menu[start:end]), encoding='utf-8')
    subprocess.run(['g++', '-std=c++17', '-Wall', '-Werror', '-Wno-unused-function', '-Wno-unused-variable', '-Wno-format-nonliteral',
                    str(work / 'menu.cpp'), '-o', str(work / 'menu')], check=True)
    subprocess.run([str(work / 'menu')], check=True)

# Offered where it can do something: every page but a read-only one, and only with Write Operations on.
game = menu[menu.index('void menuInitGameMenu('):menu.index('void menuInitAppMenu(')]
assert 'if (fav || (support != NULL && !readOnly))\n            submenuAppendItem(&gameMenu, -1, NULL, GAME_RENAME_GAME' in game
ps1 = menu[menu.index('void menuInitVcdMenu('):]
ps1 = ps1[:ps1.index('\n}\n')]
assert 'if (gEnableWrite && !readOnly)\n        submenuAppendItem(&appMenu, -1, NULL, APP_RENAME' in ps1, 'menuRenameGame does nothing with Write Operations off'

# The driver of the UDPFS page answers every rename with an error, a catalogue over HTTP belongs to its server, and an
# HDLoader game's name is part of its partition, which RiptOPL never writes to (docs/APA-SAFETY.md).
for name in ('udpfssupport', 'httpsupport'):
    source = (root / f'src/sources/{name}.cpp').read_text(encoding='utf-8')
    assert 'bool renames(item_list_t *, int) override { return false; }' in source and '::rename(' not in source, name
hdd = (root / 'src/sources/hddsupport.cpp').read_text(encoding='utf-8')
renames = hdd[hdd.index('bool HddSource::renames('):]
assert 'rowView(itemList, id) == LIB_VIEW_PS1 && gHddSupport.vcdRenames(sourceId(itemList, id))' in renames[:renames.index('\n}\n')]
apps = (root / 'src/sources/appsupport.cpp').read_text(encoding='utf-8')
app_rename = apps[apps.index('int AppSource::rename('):]
app_rename = app_rename[:app_rename.index('\n}\n')]
assert "newName[0] == '#' || strchr(newName, '=') != NULL" in app_rename
assert "if (!configSetStr(configApps, newName, value))" in app_rename
print('PASS: Rename changes the name the list shows, and says why when it cannot')
