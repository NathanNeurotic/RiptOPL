"""Verify Settings discard/exit never leaves a disabled source page active.

Reproduces and guards against the bug where enabling a first source in Settings
queues GUI_OP_SELECT_MENU (switching gScreens to GUI_SCREEN_MAIN), and then
choosing Exit Without Saving (or toggling the source back off) hides the source
page while leaving GUI_SCREEN_MAIN pointing at that hidden tab.

Also verifies:
- A still-queued GUI_OP_SELECT_MENU is cancelled on discard while preserving
  other queued ops in order, and is ignored if requireShown is set and the
  target became hidden.
- Settings exit drains pending GUI_OP_ADD_MENU / GUI_OP_SELECT_MENU under
  guiLock() before checking menuHasVisibleItems(), so enabling a first source
  in Manual mode and saving still opens that tab (#254).
- Re-enabling a source after a prior discard (when menu != NULL but all tabs
  were hidden) still queues GUI_OP_SELECT_MENU (#254).
- Discarding when a prior visible tab existed restores that prior tab and
  returns to the Start menu.
- Boot GUI_OP_SELECT_MENU (requireShown == false) still selects an initially
  hidden BDM tab (preserves boot BDM and #806).
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
failures = []


def read(rel):
    return (root / rel).read_text(encoding='utf-8').replace('\r\n', '\n')


def function_text(source, where, signature):
    match = re.search(r'^' + re.escape(signature) + r'[^;{]*\)\s*\{', source, re.M)
    if match is None:
        failures.append(f'{where}: {signature}...) not found')
        return ''
    end = source.index('\n}', match.start())
    return source[match.start():end] + '\n}\n'


def compile_and_run(name, program):
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / (name + '.cpp')
        exe = Path(tmp) / (name + ('.exe' if sys.platform == 'win32' else ''))
        src.write_text(program, encoding='utf-8')
        build = subprocess.run(
            ['g++', '-std=c++17', '-Wall', '-Werror', '-Wno-unused-function', '-o', str(exe), str(src)],
            capture_output=True,
            text=True,
            check=False,
        )
        if build.returncode != 0:
            failures.append(f'{name} harness did not compile:\n{build.stderr}')
            return
        run = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
        sys.stdout.write(run.stdout)
        if run.returncode != 0:
            lines = [line for line in run.stdout.splitlines() if line.startswith('FAIL')]
            failures.extend(lines or [f'{name} harness exited {run.returncode}'])


gui_h = read('include/gui.h')
gui_c = read('src/ui/gui.cpp')
guiqueue_c = read('src/ui/guiqueue.cpp')
menusys_c = read('src/ui/menusys.cpp')
guisettings_c = read('src/ui/guisettings.cpp')
settingsnav_c = read('src/ui/settingsnav.cpp')
opl_c = read('src/app/opl.cpp')

# 1. Source wiring checks
if 'bool requireShown;' not in gui_h:
    failures.append('include/gui.h: gui_update_t::menu missing bool requireShown')

select_case = re.search(r'case GUI_OP_SELECT_MENU:\s*([\s\S]*?)\n\s*case GUI_OP_', gui_c)
if select_case is None or 'requireShown' not in select_case.group(1) or 'menuItemShown' not in select_case.group(1):
    failures.append('src/ui/gui.cpp: GUI_OP_SELECT_MENU must guard requireShown with menuItemShown')

init_support = function_text(opl_c, 'src/app/opl.cpp', 'void initSupport(')
if init_support:
    if 'menuHasVisibleItems()' not in init_support:
        failures.append('src/app/opl.cpp: initSupport must check menuHasVisibleItems() so re-enable after discard works (#254)')
    if 'requireShown = true' not in init_support:
        failures.append('src/app/opl.cpp: initSupport first-tab GUI_OP_SELECT_MENU must set requireShown = true')

restore_fn = function_text(guisettings_c, 'src/ui/guisettings.cpp', 'void SettingsShell::restoreSourceState(')
if restore_fn:
    if 'guiCancelDeferredSelectMenu()' not in restore_fn:
        failures.append('src/ui/guisettings.cpp: restoreSourceState must cancel pending GUI_OP_SELECT_MENU')
    if 'guiExecDeferredOps()' not in restore_fn or 'guiLock()' not in restore_fn:
        failures.append('src/ui/guisettings.cpp: restoreSourceState must drain deferred ops under guiLock() before reconciling')
    if 'menuReconcileSelectionAfterSourceRestore(' not in restore_fn:
        failures.append('src/ui/guisettings.cpp: restoreSourceState must reconcile selection/screen after restore')

capture_fn = function_text(guisettings_c, 'src/ui/guisettings.cpp', 'void SettingsShell::captureSourceState(')
if capture_fn and ('menuSelectedItem()' not in capture_fn or 'onStartMenu()' not in capture_fn):
    failures.append('src/ui/guisettings.cpp: captureSourceState must record prior selected item and start-menu state')

nav_exit = re.search(
    r'guiLock\(\);\s*guiExecDeferredOps\(\);\s*if \(!menuHasVisibleItems\(\)\)\s*\{\s*guiCancelDeferredSelectMenu\(\);\s*gScreens\.setCurrent\(GUI_SCREEN_MENU\);\s*\}\s*guiUnlock\(\);',
    settingsnav_c,
)
if nav_exit is None:
    failures.append('src/ui/settingsnav.cpp: exiting Settings must drain deferred ops under guiLock() before checking !menuHasVisibleItems()')

if 'sel->menu.requireShown = true;' not in guisettings_c:
    failures.append('src/ui/guisettings.cpp: guiApplyAllGamesChange must set requireShown = true')

# 2. Behavioral harness compiling the real queue cancel + menu reconcile + GUI_OP_SELECT_MENU logic
cancel_fn = function_text(guiqueue_c, 'src/ui/guiqueue.cpp', 'void DeferredOpQueue::cancel(')
enqueue_fn = function_text(guiqueue_c, 'src/ui/guiqueue.cpp', 'int DeferredOpQueue::enqueue(')
drain_fn = function_text(guiqueue_c, 'src/ui/guiqueue.cpp', 'void DeferredOpQueue::drain(')
has_vis_fn = function_text(menusys_c, 'src/ui/menusys.cpp', 'int menuHasVisibleItems(')
sel_item_fn = function_text(menusys_c, 'src/ui/menusys.cpp', 'menu_item_t *menuSelectedItem(')
set_sel_fn = function_text(menusys_c, 'src/ui/menusys.cpp', 'void menuSetSelectedItem(')
refresh_fn = function_text(menusys_c, 'src/ui/menusys.cpp', 'static void refreshMenuPosition(')
reconcile_fn = function_text(menusys_c, 'src/ui/menusys.cpp', 'void menuReconcileSelectionAfterSourceRestore(')

if all([cancel_fn, enqueue_fn, drain_fn, has_vis_fn, sel_item_fn, set_sel_fn, refresh_fn, reconcile_fn, select_case]):
    harness = r'''
#include <stdio.h>
#include <stdlib.h>

typedef int s32;
enum { GUI_SCREEN_MAIN = 0, GUI_SCREEN_MENU = 1, GUI_SCREEN_GAME_MENU = 3 };
enum { FAV_MODE = 10, APP_MODE = 11, UDPFS_MODE = 12, BDM_MODE = 13 };
typedef enum {
    GUI_INIT_DONE = 1,
    GUI_OP_ADD_MENU,
    GUI_OP_APPEND_MENU,
    GUI_OP_SELECT_MENU,
    GUI_OP_CLEAR_SUBMENU,
    GUI_OP_SORT,
    GUI_OP_ADD_HINT
} gui_op_type_t;

typedef struct _item_list_t {
    int mode;
} item_list_t;

typedef struct menu_item {
    int visible;
    void *userdata;
} menu_item_t;

typedef struct menu_list {
    menu_item_t *item;
    struct menu_list *next;
} menu_list_t;

struct gui_update_t {
    gui_op_type_t type;
    struct gui_update_t *next;
    struct {
        menu_item_t *menu;
        bool requireShown;
    } menu;
};

namespace raii {
struct SemaLock {
    explicit SemaLock(s32) {}
};
} // namespace raii

class DeferredOpQueue {
public:
    int enqueue(struct gui_update_t *op);
    void drain(void (*apply)(struct gui_update_t *));
    void cancel(gui_op_type_t type);
    struct gui_update_t *head_ = NULL;
    struct gui_update_t *tail_ = NULL;
    s32 sema_ = 1;
    int scheduled_ = 0;
};

@ENQUEUE@
@DRAIN@
@CANCEL@

static int gAllGames = 0;
static int gDefaultDevice = APP_MODE;
static menu_list_t *menu = NULL;
static menu_list_t *selected_item = NULL;

struct ScreenMgr {
    int screen = GUI_SCREEN_MENU;
    void setCurrent(int s) { screen = s; }
} gScreens;

static int menuItemShown(const menu_item_t *item) {
    if (item == NULL || !item->visible)
        return 0;
    const item_list_t *sup = static_cast<const item_list_t *>(item->userdata);
    if (gAllGames && sup != NULL && sup->mode != FAV_MODE && sup->mode != APP_MODE)
        return 0;
    return 1;
}

static int menuIsFavPage(const menu_list_t *page) {
    const item_list_t *sup = page != NULL && page->item != NULL ? static_cast<const item_list_t *>(page->item->userdata) : NULL;
    return sup != NULL && sup->mode == FAV_MODE;
}

@SET_SEL@
@REFRESH@
@HAS_VIS@
@SEL_ITEM@
@RECONCILE@

static menu_list_t dynamicNodes[8];
static int dynamicNodeCount = 0;
static void menuAppendItem(menu_item_t *item) {
    menu_list_t *node = &dynamicNodes[dynamicNodeCount++];
    node->item = item;
    node->next = NULL;
    if (menu == NULL) {
        menu = node;
    } else {
        menu_list_t *cur = menu;
        while (cur->next)
            cur = cur->next;
        cur->next = node;
    }
}

static gui_op_type_t appliedOps[16];
static int appliedCount = 0;
static bool applyAddMenuToList = false;

static void applyOp(struct gui_update_t *item) {
    if (appliedCount < 16)
        appliedOps[appliedCount++] = item->type;
    switch (item->type) {
        case GUI_OP_ADD_MENU:
            if (applyAddMenuToList)
                menuAppendItem(item->menu.menu);
            break;
        case GUI_OP_SELECT_MENU:
@SELECT_CASE@
            break;
        default:
            break;
    }
}

static struct gui_update_t *makeOp(gui_op_type_t type, menu_item_t *m, bool requireShown) {
    struct gui_update_t *op = static_cast<struct gui_update_t *>(calloc(1, sizeof(struct gui_update_t)));
    op->type = type;
    op->menu.menu = m;
    op->menu.requireShown = requireShown;
    return op;
}

static int fails = 0;
static void check(const char *label, bool cond) {
    if (!cond) {
        printf("FAIL: %s\n", label);
        fails++;
    }
}

int main() {
    item_list_t udpfsSup = {UDPFS_MODE};
    item_list_t appSup = {APP_MODE};
    item_list_t bdmSup = {BDM_MODE};
    menu_item_t udpfsItem = {0, &udpfsSup};
    menu_item_t appItem = {0, &appSup};
    menu_item_t bdmItem = {0, &bdmSup};
    menu_list_t nodeUdpfs = {&udpfsItem, NULL};
    menu_list_t nodeApp = {&appItem, &nodeUdpfs};
    menu_list_t nodeBdm = {&bdmItem, &nodeApp};

    DeferredOpQueue q;

    // Case 1: Start menu, all Off -> enable UDPFS -> GUI_OP_SELECT_MENU already ran -> discard
    menu = &nodeUdpfs;
    selected_item = NULL;
    gScreens.setCurrent(GUI_SCREEN_MENU);
    udpfsItem.visible = 1;
    q.enqueue(makeOp(GUI_OP_SELECT_MENU, &udpfsItem, true));
    q.drain(applyOp);
    check("enabling first source switches to GUI_SCREEN_MAIN", gScreens.screen == GUI_SCREEN_MAIN && menuSelectedItem() == &udpfsItem);
    udpfsItem.visible = 0;
    q.cancel(GUI_OP_SELECT_MENU);
    menuReconcileSelectionAfterSourceRestore(NULL, 1);
    check("discard with no visible tabs returns to Start menu", gScreens.screen == GUI_SCREEN_MENU);
    check("menuHasVisibleItems is 0 when all registered tabs are hidden", menuHasVisibleItems() == 0);

    // Case 2: Still-queued GUI_OP_SELECT_MENU is cancelled on discard while ADD_MENU and SORT run in order
    appliedCount = 0;
    udpfsItem.visible = 1;
    q.enqueue(makeOp(GUI_OP_ADD_MENU, &udpfsItem, false));
    q.enqueue(makeOp(GUI_OP_SELECT_MENU, &udpfsItem, true));
    q.enqueue(makeOp(GUI_OP_SORT, &udpfsItem, false));
    udpfsItem.visible = 0;
    q.cancel(GUI_OP_SELECT_MENU);
    q.drain(applyOp);
    check("cancelled GUI_OP_SELECT_MENU does not switch to GUI_SCREEN_MAIN", gScreens.screen == GUI_SCREEN_MENU);
    check("ADD_MENU and SORT both ran once in order and SELECT_MENU did not run",
          appliedCount == 2 && appliedOps[0] == GUI_OP_ADD_MENU && appliedOps[1] == GUI_OP_SORT);
    check("queue head and tail are NULL after drain", q.head_ == NULL && q.tail_ == NULL);

    // Case 3: Stale requireShown=true select is ignored if target became hidden even without cancel
    q.enqueue(makeOp(GUI_OP_SELECT_MENU, &udpfsItem, true));
    q.drain(applyOp);
    check("requireShown=true ignores hidden target", gScreens.screen == GUI_SCREEN_MENU);

    // Case 4: Boot select with requireShown=false still selects an initially hidden BDM tab
    menu = &nodeBdm;
    bdmItem.visible = 0;
    selected_item = NULL;
    gScreens.setCurrent(GUI_SCREEN_MENU);
    q.enqueue(makeOp(GUI_OP_SELECT_MENU, &bdmItem, false));
    q.drain(applyOp);
    check("boot requireShown=false still selects hidden BDM tab", gScreens.screen == GUI_SCREEN_MAIN && menuSelectedItem() == &bdmItem);

    // Case 5: Prior visible Apps tab, enable UDPFS, discard -> restores Apps and Start menu
    appItem.visible = 1;
    udpfsItem.visible = 1;
    menuSetSelectedItem(&appItem);
    menu_item_t *prior = menuSelectedItem();
    gScreens.setCurrent(GUI_SCREEN_MENU);
    q.enqueue(makeOp(GUI_OP_SELECT_MENU, &udpfsItem, true));
    q.drain(applyOp);
    check("transient select moved to UDPFS", menuSelectedItem() == &udpfsItem && gScreens.screen == GUI_SCREEN_MAIN);
    udpfsItem.visible = 0;
    q.cancel(GUI_OP_SELECT_MENU);
    menuReconcileSelectionAfterSourceRestore(prior, 1);
    check("discard restores prior visible Apps tab and Start menu", menuSelectedItem() == &appItem && gScreens.screen == GUI_SCREEN_MENU);

    // Case 6: Re-enabling UDPFS when menu != NULL (all hidden) -> requireShown=true switches to MAIN
    appItem.visible = 0;
    udpfsItem.visible = 1;
    check("menuHasVisibleItems is 1 after re-enable", menuHasVisibleItems() == 1);
    q.enqueue(makeOp(GUI_OP_SELECT_MENU, &udpfsItem, true));
    q.drain(applyOp);
    check("re-enable after prior discard switches to UDPFS on MAIN", gScreens.screen == GUI_SCREEN_MAIN && menuSelectedItem() == &udpfsItem);

    // Case 7: Manual-mode first source saved and exited (ADD_MENU + SELECT_MENU still queued on empty menu)
    menu = NULL;
    selected_item = NULL;
    dynamicNodeCount = 0;
    applyAddMenuToList = true;
    gScreens.setCurrent(GUI_SCREEN_MENU);
    appItem.visible = 1;
    q.enqueue(makeOp(GUI_OP_ADD_MENU, &appItem, false));
    q.enqueue(makeOp(GUI_OP_SELECT_MENU, &appItem, true));
    q.drain(applyOp);
    if (!menuHasVisibleItems()) {
        q.cancel(GUI_OP_SELECT_MENU);
        gScreens.setCurrent(GUI_SCREEN_MENU);
    }
    check("draining before exit visibility check opens newly saved Manual first source",
          menuHasVisibleItems() == 1 && gScreens.screen == GUI_SCREEN_MAIN && menuSelectedItem() == &appItem);

    if (!fails)
        printf("PASS: settings discard selection and deferred select guards verified\n");
    return fails ? 1 : 0;
}
'''
    program = (
        harness.replace('@ENQUEUE@', enqueue_fn)
        .replace('@DRAIN@', drain_fn)
        .replace('@CANCEL@', cancel_fn)
        .replace('@SET_SEL@', set_sel_fn)
        .replace('@REFRESH@', refresh_fn)
        .replace('@HAS_VIS@', has_vis_fn)
        .replace('@SEL_ITEM@', sel_item_fn)
        .replace('@RECONCILE@', reconcile_fn)
        .replace('@SELECT_CASE@', select_case.group(1))
    )
    compile_and_run('settings_discard_selection', program)

if failures:
    print('Settings discard selection checks FAILED:')
    for failure in failures:
        print(' - ' + failure)
    sys.exit(1)
