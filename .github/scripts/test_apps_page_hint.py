#!/usr/bin/env python3
"""An Apps page that the favourites start says Run for Cross, like one started by hand.

With the Apps page on Manual, a favourite app makes RiptOPL start the page by itself. The page went on
saying Start Device, although Cross starts the app at once. Runs both real functions: the start in
favsupport.cpp and the rebuild of the page's button hints in opl.cpp.
"""
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def function(path, signature):
    text = (ROOT / path).read_text(encoding='utf-8')
    start = text.index(signature)
    return text[start:text.index('\n}\n', start) + 3]


HARNESS = r'''
#include <stdio.h>
#include <string.h>
enum { APP_MODE = 3, FAV_MODE, MODE_COUNT };
enum { _STR_MENU = 1, _STR_START_DEVICE, _STR_RUN, _STR_INFO, _STR_OPTIONS, _STR_REFRESH, _STR_FAV_HINT, _STR_L3_VIEW_FILTER };
enum { START_ICON = 1, CIRCLE_ICON, CROSS_ICON, SQUARE_ICON, TRIANGLE_ICON, SELECT_ICON, R3_ICON, L3_ICON };
enum { KEY_CIRCLE = 1, KEY_CROSS, MODE_FLAG_NO_COMPAT = 1, IO_MENU_UPDATE_DEFFERED = 1 };
struct item_list_t { short mode; char enabled; unsigned char flags; };
struct menu_item_t { int icon_id, text_id; const char *text; };
struct opl_io_module_t { item_list_t *support; menu_item_t menuItem; };
struct Theme { struct { void *first; } infoElems; };
static Theme theme, *gTheme = &theme;
static int gSelectButton = KEY_CROSS, gEnableWrite, gFAVStartMode = 1, gAllGames;

static int inits, queued, crossHint; /* the text of the page's Cross hint */
struct Source {
    int iconId(item_list_t *) { return 1; }
    int textId(item_list_t *) { return 1; }
    void init(item_list_t *l) { l->enabled = 1, inits++; }
};
static Source source;
static Source *gsOf(item_list_t *) { return &source; }
static void ioPutRequest(int, void *) { queued++; }
static void menuHintsLock() {}
static void menuHintsUnlock() {}
static void menuRemoveHints(menu_item_t *) { crossHint = 0; }
static void menuAddHint(menu_item_t *, int text, int icon) { if (icon == CROSS_ICON) crossHint = text; }
static void guiUpdateScreenScale() {}
static void guiCheckNotifications(int, int) {}
static unsigned char favGetFlags(item_list_t *) { return 0; }
static int libViewRingUsable(int) { return 0; }
static int thmCanCycleView() { return 0; }

static opl_io_module_t list_support[MODE_COUNT];
static opl_io_module_t *oplGetModule(int mode) { return &list_support[mode]; }
void moduleUpdateMenuInternal(opl_io_module_t *mod, int themeChanged, int langChanged);
%s
%s
namespace host {
struct App { void moduleUpdateMenu(int mode, int theme, int lang) { ::moduleUpdateMenu(mode, theme, lang); } };
App &app() { static App a; return a; }
}
class FavSupport
{
public:
    void armAppsScan();
    int appsArmed_ = 0;
};
%s
int main(void)
{
    static item_list_t apps = {APP_MODE, 0, 0};
    static FavSupport favs;

    list_support[APP_MODE].support = &apps;
    moduleUpdateMenu(APP_MODE, 0, 0);
    if (crossHint != _STR_START_DEVICE)
        return printf("a page that is not started does not offer Start Device\n"), 1;
    favs.armAppsScan();
    if (!apps.enabled || inits != 1 || queued != 1)
        return printf("the favourites do not start the Apps page and its list once\n"), 1;
    if (crossHint != _STR_RUN)
        return printf("the started Apps page still offers Start Device\n"), 1;
    favs.armAppsScan();
    if (inits != 1 || queued != 1)
        return printf("a started Apps page is started again\n"), 1;
    return 0;
}
'''


def main():
    program = HARNESS % (function('src/app/opl.cpp', 'void moduleUpdateMenu(int mode, int themeChanged, int langChanged)\n{'),
                         function('src/app/opl.cpp', 'void moduleUpdateMenuInternal(opl_io_module_t *mod, int themeChanged, int langChanged)\n{'),
                         function('src/sources/favsupport.cpp', 'void FavSupport::armAppsScan()\n{'))
    with tempfile.TemporaryDirectory() as tmp:
        source, binary = Path(tmp) / 'hint.cpp', Path(tmp) / 'hint'
        source.write_text(program, encoding='utf-8')
        subprocess.run(['g++', '-std=c++17', '-Wall', '-Werror', str(source), '-o', str(binary)], check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == '__main__':
    main()
