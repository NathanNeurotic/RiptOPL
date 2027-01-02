"""Back on a Settings page keeps what was changed (FifthFox, 09-27).

"If you leave a page without hitting OK, it gets reset, but if you go to another page it doesn't."
Circle on a page used to be Cancel -- that page's edits were dropped -- while L1/R1 applied them and
flipped. Now Circle behaves like L1/R1: the page's edits are kept and the user lands on the Settings
Index. Leaving Settings is where the decision is made (Save / Exit without saving / Continue).

The Settings layout (src/ui/settingsnav.cpp) keeps all of it: its Index is the category list beside
the rows, Back in the rows steps to that list without leaving the page, and every move from there
(another tab or category, Back, START) is a shell result that keeps the page's edits the same way.

Checked here, from the production source:
- dia.c: on a Settings PAGE (the shell UI), Circle returns DIA_RESULT_INDEX, before the generic
  Cancel; sub-dialogs opened from a page are not the shell UI and keep Circle = Cancel.
- gui.c: Back/L1/R1 off a page arm the save prompt only when the page was changed (V3ditata,
  Beta-4356: merely opening a page and backing out asked to save). SettingsShell::endDialog arms it
  for a changed row or for anything beyond the page's one pass (compiled and run); pageResult no
  longer arms it for every Back.
- every page applies its rows for any result other than Cancel, so DIA_RESULT_INDEX applies them --
  except that Back/L1/R1 off a page whose rows were NOT changed applies nothing. The pages whose
  apply is a full device re-apply (General, Game Sources, Network, Launch, PS1) gate on
  SettingsShell::leftUntouched; diaHasChanges (compiled + run) compares every value row with the def
  the page set. Merely entering Game Sources and backing out re-applied every source and blanked
  the USB page (#806, zackcage6, Beta-3338).
- the Network page no longer reconnects SMB on an exit that changed nothing: it snapshots what a
  live SMB session depends on and reconnects only on OK/Reconnect or a real change (compiled + run).
- Exit without saving restores the source activation/routing snapshot captured when Settings opened,
  so an applied-but-unsaved source change cannot leave the game page empty/off (#806, zackcage6).
- both obsolete compatibility download paths are absent: the Start-menu bulk Network Update and the
  per-game Compatibility Settings -> Download Defaults action/backend.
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
        failures.append('%s: %s...) not found' % (where, signature))
        return ''
    end = source.index('\n}', match.start())
    return source[match.start():end] + '\n}\n'


def compile_and_run(name, program, cpp=False):
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / (name + ('.cpp' if cpp else '.c'))
        exe = Path(tmp) / (name + ('.exe' if sys.platform == 'win32' else ''))
        src.write_text(program, encoding='utf-8')
        compiler = ['g++', '-std=c++17'] if cpp else ['gcc', '-std=gnu99']
        build = subprocess.run(compiler + ['-Wall', '-Werror', '-Wno-unused-function', '-o', str(exe), str(src)],
                               capture_output=True, text=True, check=False)
        if build.returncode != 0:
            failures.append('%s harness did not compile:\n%s' % (name, build.stderr))
            return
        run = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
        sys.stdout.write(run.stdout)
        if run.returncode != 0:
            lines = [line for line in run.stdout.splitlines() if line.startswith('FAIL')]
            failures.extend(lines or ['%s harness exited %d' % (name, run.returncode)])


dia_c = read('src/ui/dia.cpp')
nav_c = read('src/ui/settingsnav.cpp')
gui_c = read('src/ui/gui.cpp') + read('src/ui/guisettings.cpp') + read('src/ui/guimodal.cpp') + read('src/ui/guiwait.cpp') + read('src/ui/guigameid.cpp')
menusys_c = read('src/ui/menusys.cpp')
dialogs_c = read('src/ui/dialogs.cpp')
dialogs_h = read('include/dialogs.h')
gui_h = read('include/gui.h')
guigame_c = read('src/ui/guigame.cpp')
opl_c = read('src/app/opl.cpp')
opl_h = read('include/opl.h')
config_h = read('include/config.h')
iosupport_h = read('include/iosupport.h')

# --- dia.c: Circle on a Settings page -> Index, ahead of the generic Cancel ----------------------

execute = function_text(dia_c, 'src/ui/dia.cpp', 'int diaExecuteDialog(')
# "Back" is the user's cancel button -- Circle by default, Cross when Circle is chosen as confirm.
back = re.search(r'if \(settingsShell && getKeyOn\(guiCancelKey\(\)\)\) \{[^}]*return DIA_RESULT_INDEX;', execute)
cancel = execute.find('return UIID_BTN_CANCEL;')
if back is None:
    failures.append('diaExecuteDialog: the cancel button on a Settings page must return DIA_RESULT_INDEX (keep the edits)')
elif cancel < 0 or back.start() > cancel:
    failures.append('diaExecuteDialog: the Settings-page Circle branch must come before the generic Cancel')

# --- gui.c: the Index result arms the save prompt (compiled and run) --------------------------

# The page-result family lives on class SettingsShell since the shell conversion; the harness
# mirrors the class (the one piece of state pageResult arms is the shell's save-pending flag).
PAGE_HARNESS = r'''
#include <stdio.h>
#define DIA_RESULT_PREV (-2)
#define DIA_RESULT_NEXT (-3)
#define DIA_RESULT_INDEX (-4)
#define DIA_RESULT_CAT_PREV (-5)
#define DIA_RESULT_CAT_NEXT (-6)
#define DIA_RESULT_EXIT (-7)
#define DIA_RESULT_SAVE (-8)
#define UIID_BTN_CANCEL 0
#define UIID_BTN_OK 1

struct SettingsShell {
    int savePending_;
    int isPeerResult(int result);
    int isShellResult(int result);
    int pageResult(int result);
};

@FUNCTIONS@

static int fails;
static SettingsShell shell;
static void expect(const char *what, int result, int wantReturn, int wantPending)
{
    int got;
    shell.savePending_ = 0;
    got = shell.pageResult(result);
    if (got != wantReturn || shell.savePending_ != wantPending) {
        printf("FAIL %s: returned %d, pending %d (want %d, %d)\n", what, got, shell.savePending_, wantReturn, wantPending);
        fails++;
    }
}

int main(void)
{
    expect("Back from a page (Index)", DIA_RESULT_INDEX, DIA_RESULT_INDEX, 0);
    expect("L1 from a page", DIA_RESULT_PREV, DIA_RESULT_PREV, 0);
    expect("R1 from a page", DIA_RESULT_NEXT, DIA_RESULT_NEXT, 0);
    expect("another category", DIA_RESULT_CAT_NEXT, DIA_RESULT_CAT_NEXT, 0);
    expect("another category, upwards", DIA_RESULT_CAT_PREV, DIA_RESULT_CAT_PREV, 0);
    expect("Back on the category list", DIA_RESULT_EXIT, DIA_RESULT_EXIT, 0);
    expect("START", DIA_RESULT_SAVE, DIA_RESULT_SAVE, 0);
    expect("OK from a page", UIID_BTN_OK, DIA_RESULT_INDEX, 1);
    expect("a Cancel that still reaches here", UIID_BTN_CANCEL, DIA_RESULT_INDEX, 0);
    if (!fails)
        printf("settings back: OK arms the save prompt; Back and L1/R1 leave that to what the page changed\n")
            ;
    return fails ? 1 : 0;
}
'''

page_functions = ''.join(function_text(source, where, sig) for source, where, sig in (
    (nav_c, 'src/ui/settingsnav.cpp', 'int SettingsShell::isPeerResult('),
    (nav_c, 'src/ui/settingsnav.cpp', 'int SettingsShell::isShellResult('),
    (gui_c, 'src/ui/guisettings.cpp', 'int SettingsShell::pageResult('),
))
if page_functions.count('{') >= 3:
    compile_and_run('settings_page_result', PAGE_HARNESS.replace('@FUNCTIONS@', page_functions), cpp=True)

# --- a page left alone arms nothing; a changed row or a second dialog run does (compiled, run) --

END_HARNESS = r'''
#include <stdio.h>
#include <stddef.h>
enum { UI_TERMINATOR, UI_BREAK, UI_SPLITTER, UI_SPACER, UI_LABEL, UI_HEADER, UI_OK, UI_BOOL };
struct UIItem { int type, id, changed, tabHidden; };
static unsigned int runs;
static unsigned int diaExecuteCount(void) { return runs; }
static int diaHasChanges(struct UIItem *ui) { return ui->changed; }
static void diaSetSettingsShell(struct UIItem *ui, const char *text) { (void)ui; (void)text; }
static void diaSetSettingsContext(int on) { (void)on; }
/* The layout around the rows has no say in what is pending: stand-ins. A tab that shows its whole page. */
struct NavTab { const short *ids; };
static const NavTab wholePage = {NULL};
static const NavTab *navCurrentTab(void) { return &wholePage; }
static void diaSetPane(int x, int y, int w, int h, int (*chrome)(int, int, int)) { (void)x; (void)y; (void)w; (void)h; (void)chrome; }
static void navSetPane(void) {}
static int navBegan, navMore, noted;
static struct UIItem *navShown;
static void navNoteChanges(struct UIItem *ui) { (void)ui; noted++; }

struct SettingsShell {
    bool shellActive_;
    int currentPage_;
    int savePending_;
    struct UIItem *shownDialog_;
    unsigned int shownAtRun_;
    void beginDialog(struct UIItem *ui);
    void endDialog();
};

@FUNCTIONS@

static int fails;
static void expect(const char *what, bool active, int pageRuns, int changed, int wantPending)
{
    SettingsShell shell = {};
    struct UIItem page[] = {{UI_HEADER}, {UI_SPLITTER}, {UI_BOOL, 7}, {UI_BREAK}, {UI_OK}, {UI_TERMINATOR}};
    shell.shellActive_ = active;
    noted = 0;
    shell.beginDialog(page);
    /* The page's own title and OK are not drawn in the layout; its rows are. */
    if (active && (!page[0].tabHidden || !page[1].tabHidden || page[2].tabHidden || !page[4].tabHidden)) {
        printf("FAIL %s: the layout must hide the page's title and OK and show its rows\n", what);
        fails++;
    }
    runs += pageRuns;
    page[0].changed = changed;
    shell.endDialog();
    if (page[0].tabHidden || page[4].tabHidden || noted != (active && changed)) {
        printf("FAIL %s: leaving must unhide every row and note the changed ones\n", what);
        fails++;
    }
    if (shell.savePending_ != wantPending || shell.shownDialog_ != NULL) {
        printf("FAIL %s: pending %d, want %d\n", what, shell.savePending_, wantPending);
        fails++;
    }
}

int main(void)
{
    runs = 0xFFFFFFFEu; // the count wraps: only the difference matters
    expect("a page opened and left alone", true, 1, 0, 0);
    expect("a changed row", true, 1, 1, 1);
    expect("a child screen or a page shown again", true, 2, 0, 1);
    expect("a page that never ran", true, 0, 0, 1);
    expect("a page outside the Settings shell", false, 1, 1, 0);
    if (!fails)
        printf("settings back: only a changed page arms the save prompt\n");
    return fails ? 1 : 0;
}
'''

end_functions = ''.join(function_text(nav_c, 'src/ui/settingsnav.cpp', sig) for sig in (
    'void SettingsShell::beginDialog(',
    'void SettingsShell::endDialog(',
))
if end_functions.count('{') >= 2:
    compile_and_run('settings_end_dialog', END_HARNESS.replace('@FUNCTIONS@', end_functions), cpp=True)
if 'diaExecuteRuns++;' not in execute:
    failures.append('diaExecuteDialog: must count each run, so the shell can tell a child screen was opened')
page_result = function_text(gui_c, 'src/ui/guisettings.cpp', 'int SettingsShell::pageResult(')
if re.search(r'if \(isShellResult\(result\)\)\s*\{[^}]*savePending_ = 1;', page_result):
    failures.append('SettingsShell::pageResult: Back/L1/R1 off an untouched page must not arm the save prompt')
# A long path edited past its 31-character preview changes no row: those pages mark the save themselves.
for sig, guard in (('static int guiSettingsShowGeneral(', 'exitPathEdit, gExitPath)) {'),
                   ('static int guiSettingsShowLaunch(', 'neutrinoPathEdit, gNeutrinoPath)) {'),
                   ('static int guiSettingsShowPopstarter(', 'strcmp(emberExitPathEdit, gEmberExitPath) != 0)) {')):
    body = function_text(gui_c, 'src/ui/guisettings.cpp', sig)
    if body and not re.search(re.escape(guard) + r'\s*gSettingsShell\.markSavePending\(\);', body):
        failures.append('%s...): its apply block must mark the save pending (long path edits)' % sig)
net_page = function_text(gui_c, 'src/ui/guisettings.cpp', 'int guiShowNetConfig(')
if net_page and not re.search(r'if \(gSettingsShell\.isShellResult\(result\)\)\s*gSettingsShell\.markSavePending\(\);', net_page):
    failures.append('guiShowNetConfig: a Back/L1/R1 that applies a change must mark the save pending')

ps1_page = function_text(gui_c, 'src/ui/guisettings.cpp', 'static int guiSettingsShowPopstarter(')
bdma_rows = function_text(gui_c, 'src/ui/guisettings.cpp', 'static void guiSetBdmaSettings(')
if 'gSettingsShell.beginDialog(ui);\n    guiSetBdmaSettings(ui);' not in ps1_page or not re.search(
        r'if \(modeRow != NULL && !modeRow->tabHidden\)\s*gBdmaMode = vcdReadBdmaMode\(\);', bdma_rows):
    failures.append('PS1 settings must filter the tab before probing the equipped BDMA mode')

# --- every page applies its rows for DIA_RESULT_INDEX ------------------------------------------

PAGES = ('static int guiSettingsShowGeneral(', 'static int guiSettingsShowSources(', 'int guiShowNetConfig(',
         'static int guiSettingsShowLanguage(',
         'static int guiSettingsShowInterface(', 'static int guiSettingsShowTheme(', 'static int guiSettingsShowLaunch(',
         'static int guiSettingsShowPopstarter(', 'static int guiShowControllerConfig(')
# Pages whose apply block is a full device re-apply: an untouched Back/L1/R1 must skip it (#806).
DEVICE_PAGES = {
    'static int guiSettingsShowGeneral(': 'if (result != UIID_BTN_CANCEL && result != -1 && !gSettingsShell.leftUntouched(ui, result, exitPathEdit, gExitPath))',
    'static int guiSettingsShowSources(': 'if (result != UIID_BTN_CANCEL && result != -1 && !gSettingsShell.leftUntouched(ui, result, NULL, NULL))',
    'int guiShowNetConfig(': 'if (result && (!gSettingsShell.leftUntouched(diaNetConfig, result, nfsExportEdit, gNfsExport) ||',
    'static int guiSettingsShowLaunch(': 'if (result != UIID_BTN_CANCEL && result != -1 && !gSettingsShell.leftUntouched(ui, result, neutrinoPathEdit, gNeutrinoPath))',
    # Two long paths: POPSTARTER's and Ember's.
    'static int guiSettingsShowPopstarter(': '(!gSettingsShell.leftUntouched(ui, result, popstarterPathEdit, gPopstarterPath) || strcmp(emberExitPathEdit, gEmberExitPath) != 0)) {',
    # Interface and Theme re-apply the theme and restart the sounds: a tab only looked at must not (the layout
    # leaves a page for every tab and category the cursor passes).
    'static int guiSettingsShowInterface(': 'if (result != UIID_BTN_CANCEL && result != -1 && !gSettingsShell.looked(ui, result))',
    'static int guiSettingsShowTheme(': 'if (result != UIID_BTN_CANCEL && result != -1 && !gSettingsShell.looked(ui, result))',
}
for sig in PAGES:
    body = function_text(gui_c, 'src/ui/gui.cpp', sig)
    if not body:
        continue
    if sig in DEVICE_PAGES:
        if DEVICE_PAGES[sig] not in body:
            failures.append('%s...): its full re-apply must be skipped when Back/L1/R1 left it untouched (#806)' % sig)
    elif 'if (result != UIID_BTN_CANCEL && result != -1)' not in body and 'if (result) {' not in body:
        failures.append('%s...): its rows must apply for every result except Cancel' % sig)
    if 'gSettingsShell.pageResult(result)' not in body:
        failures.append('%s...): must return through gSettingsShell.pageResult(result)' % sig)
# The Network updater snaps the Access row (def too) on a protocol switch, so a
# pending UDPFS Access choice leaves no changed row: the apply guard must check it itself.
net = function_text(gui_c, 'src/ui/gui.cpp', 'int guiShowNetConfig(')
if net:
    for pending in ('netConfigUdpfsAccess != gUdpfsAccessMode',):
        if pending not in net:
            failures.append('guiShowNetConfig: the apply guard must also check %s' % pending)
    # The HTTP base row shows only 31 characters of a 64-byte path: an unchanged preview keeps it whole.
    if net.count('netConfigHttpBase(') != 2:
        failures.append('guiShowNetConfig: apply and HTTP Test must both read the HTTP base through netConfigHttpBase')

# Run netConfigHttpBase: an unchanged preview of a long saved path keeps it whole (Test and apply), an
# edited row or a short path takes the row.
HTTP_BASE_HARNESS = r'''
#include <stdio.h>
#include <string.h>
#define UI_STRING_SIZE 32
#define HTTP_BASE_PATH_MAX 64
#define NETCFG_HTTP_BASE 1
static int *diaNetConfig;
static char gHttpBasePath[HTTP_BASE_PATH_MAX], rowText[UI_STRING_SIZE];
static int diaGetString(int *ui, int id, char *value, int length)
{
    (void)ui; (void)id;
    snprintf(value, length, "%s", rowText);
    return 1;
}
@NORMALIZE@
@HELPER@
static int fails;
static void check(const char *saved, const char *row, const char *want)
{
    char test[HTTP_BASE_PATH_MAX];
    snprintf(gHttpBasePath, sizeof(gHttpBasePath), "%s", saved);
    snprintf(rowText, sizeof(rowText), "%s", row);
    netConfigHttpBase(test);
    netConfigHttpBase(gHttpBasePath);
    if (strcmp(test, want) || strcmp(gHttpBasePath, want)) {
        printf("FAIL netConfigHttpBase saved=%s row=%s: test=%s apply=%s want=%s\n", saved, row, test, gHttpBasePath, want);
        fails++;
    }
}
int main(void)
{
    const char *longPath = "/games/ps2/collection/disc-images/usa";
    char preview[UI_STRING_SIZE];
    memcpy(preview, longPath, UI_STRING_SIZE - 1); // what the row keeps of it
    preview[UI_STRING_SIZE - 1] = '\0';
    check(longPath, preview, longPath);           // untouched long path stays whole
    check(longPath, "/other", "/other");          // an edit applies
    check("/short", "/short", "/short");          // a short path round-trips
    check("/short", "edited/", "/edited");        // and an edit is normalised
    if (!fails)
        printf("settings back: an unchanged long HTTP base path stays whole for Test and apply\n");
    return fails != 0;
}
'''
normalize = function_text(read('src/sources/httpsupport.cpp'), 'src/sources/httpsupport.cpp', 'void httpNormalizeBasePath(')
helper = function_text(gui_c, 'src/ui/guisettings.cpp', 'static void netConfigHttpBase(')
if normalize and helper:
    compile_and_run('http_base', HTTP_BASE_HARNESS.replace('@NORMALIZE@', normalize).replace('@HELPER@', helper))
audio = function_text(gui_c, 'src/ui/gui.cpp', 'static int guiShowAudioConfig(')
if audio and 'gSettingsShell.pageResult(result)' not in audio:
    failures.append('guiShowAudioConfig: must return through gSettingsShell.pageResult(result)')

# --- an untouched page: which exits count, and the long-path edit buffers -----------------------

untouched = function_text(gui_c, 'src/ui/guisettings.cpp', 'int SettingsShell::leftUntouched(')
if untouched:
    if 'if (!isShellResult(result) || diaHasChanges(ui))' not in untouched:
        failures.append('SettingsShell::leftUntouched: only an unchanged Back/L1/R1 counts as untouched')
    # Each page passes ITS OWN long-path buffer (CodeRabbit #807): another page's buffer is still
    # empty until that page opens, so comparing it would make every page look edited.
    if 'return pathEdit == NULL || strcmp(pathEdit, pathValue) == 0;' not in untouched:
        failures.append('SettingsShell::leftUntouched: must compare only the page\'s own long-path buffer')
    for buffer in ('exitPathEdit', 'neutrinoPathEdit', 'popstarterPathEdit'):
        if buffer in untouched:
            failures.append('SettingsShell::leftUntouched: must not read %s itself; the page passes its own' % buffer)

CHANGES_HARNESS = r'''
#include <stdio.h>
#include <string.h>

@TYPES@
@FUNCTIONS@

static int fails;
static struct UIItem ui[5];
static struct UIString store;
static void reset(void)
{
    memset(ui, 0, sizeof(ui));
    ui[0].type = UI_LABEL;
    ui[1].type = UI_BOOL;
    ui[1].intvalue.def = ui[1].intvalue.current = 1;
    ui[2].type = UI_ENUM;
    ui[2].intvalue.def = ui[2].intvalue.current = 3;
    ui[3].type = UI_STRING;
    ui[3].stringvalue.def = store.def;
    ui[3].stringvalue.text = store.text;
    strcpy(ui[3].stringvalue.def, "mass:/");
    strcpy(ui[3].stringvalue.text, "mass:/");
    ui[4].type = UI_TERMINATOR;
}
static void expect(const char *what, int want)
{
    if (diaHasChanges(ui) != want) {
        printf("FAIL %s: diaHasChanges=%d, want %d\n", what, !want, want);
        fails++;
    }
}

int main(void)
{
    reset();
    expect("a page opened and left alone", 0);
    reset();
    ui[1].intvalue.current = 0;
    expect("a toggled row", 1);
    reset();
    ui[2].intvalue.current = 1;
    expect("a changed choice", 1);
    reset();
    strcpy(ui[3].stringvalue.text, "mmce:/");
    expect("an edited string", 1);
    reset();
    ui[2].intvalue.current = 1;
    ui[2].intvalue.current = 3;
    expect("a row changed and changed back", 0);
    reset();
    ui[0].label.stringId = 99;
    expect("a label row", 0);
    if (!fails)
        printf("settings back: an untouched page is recognised, any edited value row is not\n");
    return fails ? 1 : 0;
}
'''

# The list of unsaved changes: rows of two pages can have the same id, and are two changes all the same.
NOTE_HARNESS = r'''
#include <stdio.h>
#include <string.h>
@TYPES@
struct NavTab { unsigned char page; };
static NavTab tab;
static const NavTab *navCurrentTab(void) { return &tab; }
static struct { int savePending(void) { return 0; } } gSettingsShell;
static struct UIItem *navShown;
@FUNCTIONS@
static int fails;
static void change(int page, int from, int to, int want)
{
    struct UIItem ui[3] = {};
    int shown;
    ui[0].type = UI_INT;
    ui[0].id = 155;
    ui[0].intvalue.def = from;
    ui[0].intvalue.current = to;
    ui[1].type = UI_BREAK;
    ui[2].type = UI_TERMINATOR;
    tab.page = page;
    navShown = ui;
    navCountUnsaved(&shown);
    navNoteChanges(ui);
    if (navChangeCount != want || shown != want) {
        printf("FAIL page %d, %d to %d: %d changes noted, %d shown, want %d\n", page, from, to, navChangeCount, shown, want);
        fails++;
    }
}

int main(void)
{
    change(1, 445, 139, 1);
    change(2, 0, 1, 2);
    change(1, 139, 445, 1); // back to what it was
    change(2, 1, 0, 0);
    if (!fails)
        printf("settings back: rows of two pages that share an id are two changes\n");
    return fails ? 1 : 0;
}
'''

dia_h = read('include/dia.h')
item_enum = re.search(r'^typedef enum \{.*?\} UIItemType;', dia_h, re.M | re.S)
item_struct = re.search(r'^struct UIItem\s*\{.*?^\};', dia_h, re.M | re.S)
has_changes = function_text(read('src/ui/diaitems.cpp'), 'src/ui/diaitems.cpp', 'int diaHasChanges(')
if item_enum is None or item_struct is None:
    failures.append('include/dia.h: UIItemType / struct UIItem not found')
elif has_changes:
    string_store = re.search(r'^#define UI_STRING_SIZE \d+\nstruct UIString\s*\{.*?^\};', dia_h, re.M | re.S)
    types = ('typedef unsigned long long u64;\n' + item_enum.group(0) + '\n' +
             (string_store.group(0) if string_store else '') + '\n' + item_struct.group(0))
    compile_and_run('dia_has_changes', CHANGES_HARNESS.replace('@TYPES@', types).replace('@FUNCTIONS@', has_changes))
    noted = nav_c[nav_c.index('constexpr int NAV_CHANGES'):nav_c.index('static const char *navChangeLabel(')]
    noted += function_text(nav_c, 'src/ui/settingsnav.cpp', 'static int navCountUnsaved(')
    compile_and_run('nav_note_changes', NOTE_HARNESS.replace('@TYPES@', types).replace('@FUNCTIONS@', noted), cpp=True)

# --- Exit without saving: restore the source state captured at Settings entry --------------------

read_source = function_text(gui_c, 'src/ui/guisettings.cpp', 'void SettingsShell::readSourceState(')
capture = function_text(gui_c, 'src/ui/guisettings.cpp', 'void SettingsShell::captureSourceState(')
changed = function_text(gui_c, 'src/ui/guisettings.cpp', 'bool SettingsShell::sourceStateChanged(')
restore = function_text(gui_c, 'src/ui/guisettings.cpp', 'void SettingsShell::restoreSourceState(')
shell = function_text(nav_c, 'src/ui/settingsnav.cpp', 'void SettingsShell::showFromPage(')
looked = function_text(nav_c, 'src/ui/settingsnav.cpp', 'int SettingsShell::looked(')
if looked and 'return isShellResult(result) && diaExecuteCount() == shownAtRun_ + 1 && !diaHasChanges(ui);' not in looked:
    failures.append('SettingsShell::looked: only a single pass with no row changed, left by a shell move, counts')

SOURCE_FIELDS = (
    'gDefaultDevice', 'gBDMStartMode', 'gHDDStartMode', 'gAPPStartMode', 'gMMCEStartMode',
    'gLiteStartMode', 'gFAVStartMode', 'gEnableUSB', 'gEnableILK', 'gEnableMX4SIO', 'gEnableBdmHDD',
    'gNetworkProtocol', 'gNetStartMode', 'gNetProtocolPick', 'gETHStartMode',
    'gEnableUDPBD', 'gNetBootProtocol', 'gMMCESlot', 'gMMCEIGRSlot',
    'gMMCEEnableGameID', 'gMMCEAckWaitCycles', 'gMMCEUseAlarms', 'gMMCEPrefix',
    'gEnablePCCF', 'gEnableDVR', 'gUdpfsAccessMode', 'gAllGames', 'gShowHidden',
)

# Every global the Game Sources page (and the MMCE child and network-row helpers it calls) writes
# must be in the snapshot. A hand list alone let PC CARD CF and DESR DVR slip through: their rows
# applied live, and Exit without saving left them flipped. Derive the set from the page source.
SOURCES_WRITERS = (
    'static int guiSettingsShowSources(',
    'static int guiShowMmceConfig(',
    'static void guiSourcesNetRowsRead(',
    'static void guiNetProtocolStore(',
    'static void guiNetProtocolApplied(',
)
NOT_SOURCE_STATE = {'gSettingsShell'}
written = set()
for signature in SOURCES_WRITERS:
    body = function_text(gui_c, 'src/ui/guisettings.cpp', signature)
    written.update(re.findall(r'diaGet(?:Int|String)\(\s*ui\s*,\s*\w+\s*,\s*&?(g[A-Z]\w*)', body))
    written.update(re.findall(r'(?<![\w.>])(g[A-Z]\w*)\s*=(?!=)', body))
for field in sorted(written - NOT_SOURCE_STATE):
    if field not in SOURCE_FIELDS:
        failures.append('Game Sources writes %s but the Exit-without-saving snapshot does not cover it' % field)
if written and not {'gEnablePCCF', 'gEnableDVR', 'gUdpfsAccessMode'} <= written:
    failures.append('Game Sources writer scan no longer sees PC CARD CF / DESR DVR / UDPFS Access; fix the scan')

for field in SOURCE_FIELDS:
    if read_source and field not in read_source:
        failures.append('guiSettingsReadSourceState: missing %s' % field)
    if restore and field not in restore:
        failures.append('guiSettingsRestoreSourceState: missing %s' % field)

if capture and 'readSourceState(&sourceState_);' not in capture:
    failures.append('SettingsShell::captureSourceState: must snapshot through the complete source-state reader')
if changed and 'memcmp(&current, &sourceState_, sizeof(current)) != 0' not in changed:
    failures.append('SettingsShell::sourceStateChanged: must compare the complete captured source state')
if shell and 'captureSourceState();' not in shell:
    failures.append('SettingsShell::showFromPage: must capture source state before any Settings page can apply edits')
if restore:
    if 'if (!sourceStateChanged())' not in restore:
        failures.append('SettingsShell::restoreSourceState: must avoid a device refresh when no source state changed')
    for needle in ('bdmForceDeviceRefresh();', 'applyConfig(-1, -1, 0);', 'menuReinitMainMenu();'):
        if needle not in restore:
            failures.append('SettingsShell::restoreSourceState: missing %s' % needle)
    if not re.search(r'if \(previousEnablePCCF != gEnablePCCF\)\s*bdmRequestPccfProbe\(\);', restore):
        failures.append('SettingsShell::restoreSourceState: restoring PC CARD CF must re-request its probe')
if shell:
    exit_pos = shell.find('answer == SETTINGS_PROMPT_EXIT')
    restore_pos = shell.find('restoreSourceState();', exit_pos)
    return_pos = shell.find('return;', exit_pos)
    if exit_pos < 0 or restore_pos < 0 or return_pos < 0 or restore_pos > return_pos:
        failures.append('Exit without saving must restore source state before leaving Settings')
    if 'int leave = !savePending_;' not in shell or 'int answer = promptSave();' not in shell:
        failures.append('leaving Settings with something unsaved must ask first')

    save_pos = shell.find('if (menuSaveSettings() > 0)')
    recapture_pos = shell.find('captureSourceState();', save_pos)
    pending_clear = shell.find('savePending_ = 0;', save_pos)
    if save_pos < 0 or recapture_pos < 0 or pending_clear < 0 or not (save_pos < recapture_pos < pending_clear):
        failures.append('a successful in-shell Save Changes must become the new discard baseline')

# --- Obsolete compatibility download feature is gone end-to-end -------------------------------

for where, source, needle in (
    ('src/ui/menusys.cpp', menusys_c, 'MENU_NETWORK_UPDATE'),
    ('src/ui/menusys.cpp', menusys_c, 'guiShowNetCompatUpdate'),
    ('src/ui/dialogs.cpp', dialogs_c, 'diaNetCompatUpdate'),
    ('src/ui/dialogs.cpp', dialogs_c, 'COMPAT_DL_DEFAULTS'),
    ('include/dialogs.h', dialogs_h, 'NETUPD_OPT_UPD_ALL'),
    ('include/dialogs.h', dialogs_h, 'diaNetCompatUpdate'),
    ('include/dialogs.h', dialogs_h, 'COMPAT_DL_DEFAULTS'),
    ('src/ui/gui.cpp', gui_c, 'guiShowNetCompatUpdate'),
    ('include/gui.h', gui_h, 'guiShowNetCompatUpdate'),
    ('src/ui/guigame.cpp', guigame_c, 'COMPAT_DL_DEFAULTS'),
    ('src/app/opl.cpp', opl_c, 'oplUpdateGameCompat'),
    ('src/app/opl.cpp', opl_c, 'CompatUpdateStatus'),
    ('src/app/opl.cpp', opl_c, 'IO_COMPAT_UPDATE_DEFFERED'),
    ('include/opl.h', opl_h, 'IO_COMPAT_UPDATE_DEFFERED'),
    ('include/opl.h', opl_h, 'OPL_COMPAT_UPDATE_STAT_'),
):
    if needle in source:
        failures.append('%s: obsolete compatibility downloader still contains %s' % (where, needle))

if (root / 'include/compatupd.h').exists():
    failures.append('include/compatupd.h: obsolete compatibility updater API should be removed')

# Preserve numeric/UI identity around removed rows so deleting the feature cannot silently retag
# surviving menu/dialog controls. The retired constants must never be rendered or handled.
if 'MENU_RETIRED_NETWORK_UPDATE' not in menusys_c:
    failures.append('src/ui/menusys.c: retired Network Update slot must remain reserved')
if 'COMPAT_RETIRED_DOWNLOAD_DEFAULTS' not in dialogs_h:
    failures.append('include/dialogs.h: retired Download Defaults slot must remain reserved')
if "group[count] = count > 0 && (prev == MENU_SETTINGS || id == MENU_NBD || prev == MENU_FILE_MANAGER || id == MENU_EXIT);" not in menusys_c:
    failures.append('src/ui/menusys.c: Start menu groups must key off the live row IDs, not enum arithmetic')

# Removal of the fetcher must not rewrite the per-game compatibility/config ABI. Old downloaded
# configs still need to load as such, and the actual compatibility mode/core keys remain untouched.
for where, source, needle in (
    ('include/config.h', config_h, '#define CONFIG_SOURCE_DLOAD   2'),
    ('include/config.h', config_h, 'CONFIG_ITEM_COMPAT'),
    ('include/config.h', config_h, 'CONFIG_ITEM_DMA'),
    ('include/config.h', config_h, 'CONFIG_ITEM_CORE_LOADER'),
    ('include/config.h', config_h, 'CONFIG_ITEM_NEUTRINO_ARGS'),
    ('include/iosupport.h', iosupport_h, '#define COMPAT_MODE_1 0x01'),
    ('include/iosupport.h', iosupport_h, '#define COMPAT_MODE_6 0x20'),
    ('include/dialogs.h', dialogs_h, 'COMPAT_MODE_BASE = 250'),
    ('include/dialogs.h', dialogs_h, 'COMPAT_MODE_BASE = 200'),
):
    if needle not in source:
        failures.append('%s: updater removal must preserve %s' % (where, needle))

# --- Network page: reconnect only on OK/Reconnect or a real change (compiled and run) -----------

net = function_text(gui_c, 'src/ui/gui.cpp', 'int guiShowNetConfig(')
if net:
    if not re.search(r'gui_smb_link_t smbBefore;\s*\n\s*guiSmbLinkCapture\(&smbBefore\);', net):
        failures.append('guiShowNetConfig: must snapshot the SMB link (guiSmbLinkCapture) before the dialog')
    if not re.search(r'\(result == NETCFG_OK \|\| result == NETCFG_RECONNECT \|\| guiSmbLinkChanged\(&smbBefore\)\)\)\s*\n\s*ethRequestReconnect\(\);', net):
        failures.append('guiShowNetConfig: ethRequestReconnect must be gated on OK/Reconnect or guiSmbLinkChanged')

LINK_HARNESS = r'''
#include <stdio.h>
#include <string.h>

int ps2_ip_use_dhcp, ps2_ip[4], ps2_netmask[4], ps2_gateway[4], ps2_dns[4], pc_ip[4];
int gPCPort, gPCShareAddressIsNetBIOS, gETHOpMode, gNetAdapter, gNetworkProtocol, gSMBDialect;
char gPCShareNBAddress[17], gPCShareName[32], gPCEmberShareName[32], gPCUserName[32], gPCPassword[32];
#define NFS_EXPORT_MAX 128
int gNfsWrites;
char gNfsExport[NFS_EXPORT_MAX];
char gNfsEmberExport[NFS_EXPORT_MAX];

@TYPES@
@FUNCTIONS@

static int fails;
static void seed(void)
{
    int i;
    ps2_ip_use_dhcp = 0;
    for (i = 0; i < 4; i++) {
        ps2_ip[i] = 192 - i;
        ps2_netmask[i] = 255;
        ps2_gateway[i] = 1 + i;
        ps2_dns[i] = 8;
        pc_ip[i] = 10 + i;
    }
    gPCPort = 445;
    gPCShareAddressIsNetBIOS = 0;
    gETHOpMode = 0;
    gNetAdapter = 0;
    gNetworkProtocol = 0;
    gSMBDialect = 0;
    strcpy(gPCShareNBAddress, "PC");
    strcpy(gPCShareName, "PS2SMB");
    strcpy(gPCEmberShareName, "");
    strcpy(gPCUserName, "GUEST");
    strcpy(gPCPassword, "");
    gNfsWrites = 0;
    strcpy(gNfsExport, "/");
    strcpy(gNfsEmberExport, "");
}
static void expect(const char *what, void (*change)(void), int want)
{
    gui_smb_link_t before;
    seed();
    guiSmbLinkCapture(&before);
    if (change)
        change();
    if (guiSmbLinkChanged(&before) != want) {
        printf("FAIL %s: changed=%d, want %d\n", what, !want, want);
        fails++;
    }
}
static void ip(void) { pc_ip[3] = 99; }
static void port(void) { gPCPort = 1111; }
static void share(void) { strcpy(gPCShareName, "GAMES"); }
static void emberShare(void) { strcpy(gPCEmberShareName, "EMBER"); }
static void password(void) { strcpy(gPCPassword, "x"); }
static void dhcp(void) { ps2_ip_use_dhcp = 1; }
static void protocol(void) { gNetworkProtocol = 1; }
static void adapter(void) { gNetAdapter = 1; }
static void dialect(void) { gSMBDialect = 1; }
static void sameString(void) { strcpy(gPCUserName, "GUEST"); }
static void nfsExport(void) { strcpy(gNfsExport, "/srv/ps2"); }
static void nfsWrites(void) { gNfsWrites = 1; }
static void nfsEmberExport(void) { strcpy(gNfsEmberExport, "/srv/ember"); }

int main(void)
{
    expect("nothing changed", NULL, 0);
    expect("the same string written back", sameString, 0);
    expect("server IP", ip, 1);
    expect("SMB port", port, 1);
    expect("share name", share, 1);
    expect("password", password, 1);
    expect("DHCP", dhcp, 1);
    expect("protocol", protocol, 1);
    expect("adapter", adapter, 1);
    expect("SMB dialect", dialect, 1);
    expect("NFS export", nfsExport, 1);
    expect("NFS Writes", nfsWrites, 1);
    expect("NFS Ember Export", nfsEmberExport, 1);
    expect("SMB Ember Share", emberShare, 1);
    if (!fails)
        printf("settings back: the Network page reconnects only when the SMB link changed\n");
    return fails ? 1 : 0;
}
'''

link_type = re.search(r'^typedef struct\s*\{[^}]*\} gui_smb_link_t;', gui_c, re.M)
if link_type is None:
    failures.append('src/ui/gui.c: typedef gui_smb_link_t not found')
link_functions = ''.join(function_text(gui_c, 'src/ui/gui.cpp', sig) for sig in (
    'static void guiSmbLinkCapture(',
    'static int guiSmbLinkChanged(',
))
if link_type is not None and link_functions.count('{') >= 2:
    compile_and_run('smb_link', LINK_HARNESS.replace('@TYPES@', link_type.group(0)).replace('@FUNCTIONS@', link_functions))

# Theme > Layout Settings and Colors (the two Modify screens): Back keeps what was changed, as OK does
# (FifthFox, Beta-4409). Colors applies the theme again only for a change, a Reset or OK.
coverflow = function_text(gui_c, 'src/ui/guisettings.cpp', 'static void guiShowCoverflowConfig(')
if 'if (result != -1) {' not in coverflow or 'if (result) {' in coverflow:
    failures.append('guiShowCoverflowConfig: Back must keep the rows (read them for every result but -1)')

COLORS_HARNESS = r"""
#include <stdio.h>
#include <string.h>
typedef unsigned long long u64;
struct UIItem { int id; unsigned char rgb[3]; int value, defaultValue; const char **names; };
enum { UIID_BTN_CANCEL = 0, UIID_BTN_OK, UICFG_BGCOL, UICFG_UICOL, UICFG_TITLECOL, UICFG_TXTCOL, UICFG_SELCOL, UICFG_PLASCOL, UICFG_RESETCOL, UICFG_COLOR_SCHEME, UICFG_PANELCOL, UICFG_PANEL_OPACITY };
enum { _STR_COLOR_CUSTOM, _STR_COLOR_RED, _STR_COLOR_GREEN, _STR_COLOR_PURPLE, _STR_COLOR_ORANGE, _STR_COLOR_TEAL, _STR_COLOR_PINK, _STR_COLOR_GRAY };
static const char *_l(int id) { static const char *n[] = {"Custom", "Red", "Green", "Purple", "Orange", "Teal", "Pink", "Gray"}; return n[id]; }
static struct UIItem diaColorsConfig[UICFG_PANEL_OPACITY + 1];
static unsigned char gDefaultBgColor[3], gDefaultUITextColor[3], gDefaultTitleColor[3], gDefaultTextColor[3],
    gDefaultSelTextColor[3], gDefaultPlasBlendColor[3], gDefaultPanelColor[3];
static int gPanelColorSet, gPanelOpacity = 100;
static struct { unsigned char bgColor[3], plasBlendColor[3], panelColor[3]; int panelColorSet; u64 uiTextColor, titleColor, textColor, selTextColor; } theme, *gTheme = &theme;
#define GS_SETREG_RGBA(r, g, b, a) ((u64)(r) | ((u64)(g) << 8) | ((u64)(b) << 16) | ((u64)(a) << 24))
@PANEL_FUNCTIONS@
static int diskTheme, pressed, edit, applied, resets;
static int thmGetGuiValue(void) { return 0; }
static const char *thmGetFilePath(int id) { (void)id; return diskTheme ? "mass0:THM" : NULL; }
static void diaSetEnabled(struct UIItem *ui, int id, int on) { (void)ui; (void)id; (void)on; }
static int diaSetColor(struct UIItem *ui, int id, const unsigned char *c) { memcpy(ui[id].rgb, c, 3); return 1; }
static int diaSetU64Color(struct UIItem *ui, int id, u64 c) { (void)ui; (void)id; (void)c; return 1; }
static int diaGetColor(struct UIItem *ui, int id, unsigned char *c) { memcpy(c, ui[id].rgb, 3); return 1; }
static int diaSetEnum(struct UIItem *ui, int id, const char **names) { ui[id].names = names; return 1; }
static int diaSetInt(struct UIItem *ui, int id, int v) { ui[id].defaultValue = ui[id].value = v; return 1; }
static int diaGetInt(struct UIItem *ui, int id, int *v) { *v = ui[id].value; return 1; }
static int schemeOnOpen;
static unsigned char pendingPanel[3];
static int diaExecuteDialog(struct UIItem *ui, int id, short menu, int (*up)(int))
{
    (void)id; (void)menu;
    schemeOnOpen = ui[UICFG_COLOR_SCHEME].value;
    if (edit == 1)
        ui[UICFG_TXTCOL].rgb[1] = 0x55; /* the user changed one colour */
    if (edit >= 2 && edit <= 5 && up) { /* Color Scheme: Red, then Gray, then (3) back to Custom; (4) then a colour by hand */
        ui[UICFG_COLOR_SCHEME].value = 2; up(1);
        ui[UICFG_COLOR_SCHEME].value = 8; up(1);
        if (edit == 3) { ui[UICFG_COLOR_SCHEME].value = 0; up(1); }
        if (edit == 4) { ui[UICFG_TXTCOL].rgb[1] = 0x55; up(1); }
        if (edit == 5) { ui[UICFG_COLOR_SCHEME].value = ui[UICFG_COLOR_SCHEME].defaultValue; up(1); }
    }
    if (edit == 6) { ui[UICFG_PANELCOL].rgb[0] = 0x33; if (up) up(1); }        /* Menu Box picked by hand */
    if (edit == 7) { ui[UICFG_PANEL_OPACITY].value = 2; if (up) up(1); }       /* Menu Box Opacity 50% */
    if (edit == 8 && up) { ui[UICFG_PANELCOL].rgb[0] = 0x33; up(1); ui[UICFG_COLOR_SCHEME].value = 2; up(1); }
    if (edit == 9 && up) { /* pending black text, before any theme apply */
        memset(ui[UICFG_TXTCOL].rgb, 0, 3); up(1);
        memcpy(pendingPanel, ui[UICFG_PANELCOL].rgb, 3);
    }
    return pressed;
}
static void setDefaultColors(void) { resets++; }
static void applyConfig(int theme, int lang, int force) { (void)theme; (void)lang; (void)force; applied++; }
@FUNCTION@
static int fails;
static void check(const char *what, int ok)
{
    if (!ok) { printf("FAIL %s\n", what); fails++; }
}
static void run(const char *what, int disk, int press, int edited, int wantKept, int wantApplied)
{
    diskTheme = disk; pressed = press; edit = edited; applied = 0;
    memset(gDefaultTextColor, 0, 3);
    guiShowColorsConfig();
    if ((gDefaultTextColor[1] == 0x55) != wantKept || applied != wantApplied) {
        printf("FAIL %s: kept=%d applied=%d\n", what, gDefaultTextColor[1] == 0x55, applied);
        fails++;
    }
}
static void riptopl(void)
{
    static const unsigned char bg[] = {0x0C, 0x3A, 0xA8}, ui[] = {0x4F, 0x5A, 0x74}, txt[] = {0x47, 0x52, 0x6C}, sel[] = {0xFF, 0xFF, 0xFF}, pl[] = {0x00, 0x02, 0x0A};
    memcpy(gDefaultBgColor, bg, 3); memcpy(gDefaultUITextColor, ui, 3); memcpy(gDefaultTitleColor, txt, 3);
    memcpy(gDefaultTextColor, txt, 3); memcpy(gDefaultSelTextColor, sel, 3); memcpy(gDefaultPlasBlendColor, pl, 3);
}
int main(void)
{
    run("OK with a change", 0, UIID_BTN_OK, 1, 1, 1);
    run("Back with a change", 0, UIID_BTN_CANCEL, 1, 1, 1);
    run("Back with nothing changed", 0, UIID_BTN_CANCEL, 0, 0, 0);
    run("no row to stand on", 0, -1, 0, 0, 0);
    run("Back on a disk theme (read-only)", 1, UIID_BTN_CANCEL, 0, 0, 0);
    run("Reset", 0, UICFG_RESETCOL, 0, 0, 1);
    if (resets != 1) { printf("FAIL Reset ran %d times\n", resets); fails++; }

    /* Color Scheme */
    riptopl(); pressed = UIID_BTN_OK; diskTheme = 0; edit = 0;
    guiShowColorsConfig();
    check("RiptOPL's own colours open as the RiptOPL scheme", schemeOnOpen == 1);
    check("the scheme names start with Custom, RiptOPL", diaColorsConfig[UICFG_COLOR_SCHEME].names &&
          !strcmp(diaColorsConfig[UICFG_COLOR_SCHEME].names[0], "Custom") && !strcmp(diaColorsConfig[UICFG_COLOR_SCHEME].names[1], "RiptOPL") &&
          diaColorsConfig[UICFG_COLOR_SCHEME].names[9] == NULL);
    gDefaultBgColor[0] = 0x01; edit = 0;
    guiShowColorsConfig();
    check("other colours open as Custom", schemeOnOpen == 0);
    riptopl(); edit = 2; applied = 0;
    guiShowColorsConfig();
    check("a scheme picked sets every colour", applied == 1 &&
          !memcmp(gDefaultBgColor, "\x50\x54\x5C", 3) && !memcmp(gDefaultUITextColor, "\x60\x60\x62", 3) &&
          !memcmp(gDefaultTitleColor, "\x58\x58\x5A", 3) && !memcmp(gDefaultTextColor, "\x58\x58\x5A", 3) &&
          !memcmp(gDefaultSelTextColor, "\xFF\xFF\xFF", 3) && !memcmp(gDefaultPlasBlendColor, "\x04\x04\x04", 3));
    riptopl(); edit = 3;
    guiShowColorsConfig();
    check("restoring preset colours shows their scheme", diaColorsConfig[UICFG_COLOR_SCHEME].value == 1);
    riptopl(); gDefaultBgColor[0] = 0x01; edit = 3; applied = 0;
    guiShowColorsConfig();
    check("Custom puts back the colours from before", gDefaultBgColor[0] == 0x01 && gDefaultBgColor[1] == 0x3A && gDefaultTextColor[0] == 0x47 && applied == 1);
    riptopl(); edit = 4;
    guiShowColorsConfig();
    check("a colour changed by hand shows Custom", diaColorsConfig[UICFG_COLOR_SCHEME].value == 0 && gDefaultTextColor[1] == 0x55 && gDefaultBgColor[0] == 0x50);
    riptopl(); edit = 5; pressed = UIID_BTN_CANCEL; applied = 0;
    guiShowColorsConfig();
    check("canceling a focused scheme preview restores the opening palette", diaColorsConfig[UICFG_COLOR_SCHEME].value == 1 && applied == 0);
    /* Menu Box: exercise the actual renderer helper and the pending dialog preview. */
    {
        const unsigned char bg[] = {12, 58, 168};
        unsigned char panel[3];
        setuiPanelFromBg(bg, GS_SETREG_RGBA(54, 54, 54, 128), panel);
        check("raw text gray 54 uses the light panel", !memcmp(panel, "\xAB\xBB\xE1", 3));
        setuiPanelFromBg(bg, GS_SETREG_RGBA(55, 55, 55, 128), panel);
        check("raw text gray 55 uses the dark panel", !memcmp(panel, "\x04\x14\x3A", 3));
        check("shown text channels double and clamp", setuiShown(GS_SETREG_RGBA(130, 54, 255, 128), 0) == GS_SETREG_RGBA(255, 108, 255, 0));
    }
    riptopl(); gPanelColorSet = 0; gPanelOpacity = 100; edit = 9; pressed = UIID_BTN_OK;
    theme.textColor = GS_SETREG_RGBA(71, 82, 108, 128);
    guiShowColorsConfig();
    check("pending black text updates the Menu Box before apply", !memcmp(pendingPanel, "\xAB\xBB\xE1", 3) &&
          !memcmp(diaColorsConfig[UICFG_PANELCOL].rgb, pendingPanel, 3) && gPanelColorSet == 0);
    riptopl(); gPanelColorSet = 0; gPanelOpacity = 100; edit = 2; pressed = UIID_BTN_OK;
    guiShowColorsConfig();
    check("an untouched Menu Box keeps following the background", gPanelColorSet == 0 &&
          diaColorsConfig[UICFG_PANELCOL].rgb[0] == 0x50 * 9 / 26 && diaColorsConfig[UICFG_PANELCOL].rgb[2] == 0x5C * 9 / 26);
    riptopl(); gPanelColorSet = 0; edit = 6; pressed = UIID_BTN_CANCEL; applied = 0;
    guiShowColorsConfig();
    check("a Menu Box colour picked by hand is kept and applied", gPanelColorSet == 1 && gDefaultPanelColor[0] == 0x33 &&
          gDefaultPanelColor[1] == 0x3A * 9 / 26 && applied == 1);
    riptopl(); edit = 8; pressed = UIID_BTN_OK;
    guiShowColorsConfig();
    check("a picked Menu Box stays when a scheme is chosen", gPanelColorSet == 1 && gDefaultPanelColor[0] == 0x33 && gDefaultBgColor[0] == 0xA8);
    riptopl(); gPanelColorSet = 0; edit = 0; pressed = UIID_BTN_CANCEL; applied = 0;
    guiShowColorsConfig();
    check("an untouched page leaves the Menu Box following", gPanelColorSet == 0 && applied == 0 && diaColorsConfig[UICFG_PANEL_OPACITY].value == 0);
    edit = 7; applied = 0;
    guiShowColorsConfig();
    check("Menu Box Opacity is kept and applied", gPanelOpacity == 50 && applied == 1);
    diskTheme = 1; edit = 7; applied = 0; gPanelOpacity = 100;
    guiShowColorsConfig();
    check("Menu Box Opacity also works on a disk theme", gPanelOpacity == 50 && applied == 1 && gPanelColorSet == 0);
    diskTheme = 0;
    if (!fails)
        printf("settings back: Theme Colors keeps a change on Back; Color Scheme sets all six colours; Menu Box follows the background until picked\n");
    return fails ? 1 : 0;
}
"""
colors_start = gui_c.find('static const int colorIds[]')
colors_end = gui_c.find('void guiShowColorsConfig(')
if colors_start < 0 or colors_end < colors_start:
    failures.append('src/ui/guisettings.cpp: the colour schemes (colorIds..guiShowColorsConfig) not found')
colors = function_text(gui_c, 'src/ui/guisettings.cpp', 'void guiShowColorsConfig(')
panel_functions = ''.join(function_text(nav_c, 'src/ui/settingsnav.cpp', sig) for sig in (
    'static u64 setuiShown(', 'static int setuiLuma(', 'void setuiPanelFromBg(',
))
if colors and colors_start >= 0 and panel_functions.count('{') >= 3:
    compile_and_run('theme_colors', COLORS_HARNESS.replace('@PANEL_FUNCTIONS@', panel_functions).replace('@FUNCTION@', gui_c[colors_start:colors_end] + colors), cpp=True)

if failures:
    print('Settings back checks FAILED:')
    for failure in failures:
        print(' - ' + failure)
    sys.exit(1)
