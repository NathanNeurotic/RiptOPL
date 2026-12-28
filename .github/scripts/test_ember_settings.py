"""Ember Beta 2 settings (docs/EMBER-INTEGRATION-PLAN.md, Part 10).

Global rows remain changed-only so existing hand-written EMBER/settings.txt files are preserved until
the user changes a row. Per-game rows follow Ember's native inheritance rule: Default removes that
game override so the global value applies; Timing, Dithering, Shading and Controller can override it.

Everything below is compiled from the production source text, not a copy of it.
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


def defines(source, where, names):
    out = []
    for name in names:
        match = re.search(r'^#define ' + name + r'\s+(\S+)', source, re.M)
        if match is None:
            failures.append('%s: #define %s not found' % (where, name))
            continue
        out.append('#define %s %s' % (name, match.group(1)))
    return '\n'.join(out) + '\n'


def ember_enums(source):
    blocks = re.findall(r'^enum \{[^}]*\bEMBER_[A-Z0-9_]+[^}]*\};', source, re.M)
    if len(blocks) < 5:
        failures.append('include/opl.h: expected the five Ember setting enums, found %d' % len(blocks))
    return '\n'.join(blocks) + '\n'


def compile_and_run(name, program):
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / (name + '.c')
        exe = Path(tmp) / (name + ('.exe' if sys.platform == 'win32' else ''))
        src.write_text(program, encoding='utf-8')
        build = subprocess.run(['gcc', '-std=gnu99', '-Wall', '-Werror', '-Wno-unused-function', '-o', str(exe), str(src)],
                               capture_output=True, text=True, check=False)
        if build.returncode != 0:
            failures.append('%s harness did not compile:\n%s' % (name, build.stderr))
            return
        run = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
        sys.stdout.write(run.stdout)
        if run.returncode != 0:
            lines = [line for line in run.stdout.splitlines() if line.startswith('FAIL')]
            failures.extend(lines or ['%s harness exited %d' % (name, run.returncode)])


opl_c = read('src/app/opl.cpp') + read('src/app/settingsio.cpp') + read('src/ui/menuitems.cpp')
opl_h = read('include/opl.h')
config_h = read('include/config.h')
cuesupport_h = read('include/cuesupport.h')

# --- Global settings: load, migration, save (src/opl.c) ------------------------------------------

CONFIG_KEYS = ('CONFIG_OPL_EMBER_DISPLAY', 'CONFIG_OPL_EMBER_DISPLAY_MODE', 'CONFIG_OPL_EMBER_TIMING',
               'CONFIG_OPL_EMBER_DITHER', 'CONFIG_OPL_EMBER_SHADING', 'CONFIG_OPL_EMBER_CONTROLLER')

GLOBALS_HARNESS = r'''
#include <stdio.h>
#include <string.h>

typedef struct config_set { int unused; } config_set_t;

/* A tiny config store: enough of configGetInt/configSetInt/configRemoveKey to run the real code. */
static struct { char key[64]; int value; int used; } store[16];
static config_set_t cfg;

static int configGetInt(config_set_t *c, const char *key, int *value)
{
    int i;
    (void)c;
    for (i = 0; i < 16; i++)
        if (store[i].used && strcmp(store[i].key, key) == 0) {
            *value = store[i].value;
            return 1;
        }
    return 0;
}
static int configSetInt(config_set_t *c, const char *key, const int value)
{
    int i, freeSlot = -1;
    (void)c;
    for (i = 0; i < 16; i++) {
        if (store[i].used && strcmp(store[i].key, key) == 0) {
            store[i].value = value;
            return 1;
        }
        if (!store[i].used && freeSlot < 0)
            freeSlot = i;
    }
    snprintf(store[freeSlot].key, sizeof(store[freeSlot].key), "%s", key);
    store[freeSlot].value = value;
    store[freeSlot].used = 1;
    return 1;
}
static int configRemoveKey(config_set_t *c, const char *key)
{
    int i;
    (void)c;
    for (i = 0; i < 16; i++)
        if (store[i].used && strcmp(store[i].key, key) == 0)
            store[i].used = 0;
    return 1;
}
static void clearStore(void) { memset(store, 0, sizeof(store)); }
static int has(const char *key, int *value) { return configGetInt(&cfg, key, value); }

@DEFINES@
@ENUMS@
int gEmberDisplay = 99, gEmberTiming = 99, gEmberDither = 99, gEmberShading = 99, gEmberController = 99;

@FUNCTIONS@

static int fails;
static void expect5(const char *what, int d, int t, int di, int s, int c)
{
    if (gEmberDisplay != d || gEmberTiming != t || gEmberDither != di ||
        gEmberShading != s || gEmberController != c) {
        printf("FAIL %s: got display %d timing %d dither %d shading %d controller %d, want %d %d %d %d %d\n",
               what, gEmberDisplay, gEmberTiming, gEmberDither, gEmberShading, gEmberController,
               d, t, di, s, c);
        fails++;
    }
}

int main(void)
{
    int v;
    const int U = EMBER_SETTING_UNSET;

    /* A config that never saw these keys: nothing is set, so no settings.txt is ever touched. */
    clearStore();
    emberLoadSettings(&cfg);
    expect5("fresh config", U, U, U, U, U);

    /* Each key keeps every value in its range, including 0 (= changed back to Default). */
    clearStore();
    configSetInt(&cfg, CONFIG_OPL_EMBER_DISPLAY_MODE, EMBER_DISPLAY_480P);
    configSetInt(&cfg, CONFIG_OPL_EMBER_TIMING, EMBER_TIMING_PAL);
    configSetInt(&cfg, CONFIG_OPL_EMBER_DITHER, EMBER_DITHER_OFF);
    configSetInt(&cfg, CONFIG_OPL_EMBER_SHADING, EMBER_SHADING_24);
    configSetInt(&cfg, CONFIG_OPL_EMBER_CONTROLLER, EMBER_CONTROLLER_D2A);
    emberLoadSettings(&cfg);
    expect5("every top value", EMBER_DISPLAY_480P, EMBER_TIMING_PAL, EMBER_DITHER_OFF, EMBER_SHADING_24, EMBER_CONTROLLER_D2A);
    clearStore();
    configSetInt(&cfg, CONFIG_OPL_EMBER_DISPLAY_MODE, 0);
    configSetInt(&cfg, CONFIG_OPL_EMBER_TIMING, 0);
    configSetInt(&cfg, CONFIG_OPL_EMBER_DITHER, 0);
    configSetInt(&cfg, CONFIG_OPL_EMBER_SHADING, 0);
    configSetInt(&cfg, CONFIG_OPL_EMBER_CONTROLLER, 0);
    emberLoadSettings(&cfg);
    expect5("changed back to Default", 0, 0, 0, 0, 0);

    /* Out of range reads as never set -- a hand-edited or future value must not be written. */
    clearStore();
    configSetInt(&cfg, CONFIG_OPL_EMBER_DISPLAY_MODE, EMBER_DISPLAY_COUNT);
    configSetInt(&cfg, CONFIG_OPL_EMBER_TIMING, EMBER_TIMING_COUNT);
    configSetInt(&cfg, CONFIG_OPL_EMBER_DITHER, -3);
    configSetInt(&cfg, CONFIG_OPL_EMBER_SHADING, 7);
    configSetInt(&cfg, CONFIG_OPL_EMBER_CONTROLLER, EMBER_CONTROLLER_COUNT);
    emberLoadSettings(&cfg);
    expect5("out of range", U, U, U, U, U);

    /* Migration from the old key. It was written on every save, so its 0 cannot be told from "never
       touched" and reads as unset; 1 (240) and 2 (480i -- it always was) were chosen and carry over. */
    clearStore();
    configSetInt(&cfg, CONFIG_OPL_EMBER_DISPLAY, 2);
    emberLoadSettings(&cfg);
    expect5("legacy ember_display=2", EMBER_DISPLAY_480, U, U, U, U);
    clearStore();
    configSetInt(&cfg, CONFIG_OPL_EMBER_DISPLAY, 1);
    emberLoadSettings(&cfg);
    expect5("legacy ember_display=1", EMBER_DISPLAY_240, U, U, U, U);
    clearStore();
    configSetInt(&cfg, CONFIG_OPL_EMBER_DISPLAY, 0);
    emberLoadSettings(&cfg);
    expect5("legacy ember_display=0", U, U, U, U, U);
    clearStore();
    configSetInt(&cfg, CONFIG_OPL_EMBER_DISPLAY, 3); /* the old build never wrote 3 */
    emberLoadSettings(&cfg);
    expect5("legacy ember_display=3", U, U, U, U, U);

    /* The new key wins whenever it is present, even at 0. */
    clearStore();
    configSetInt(&cfg, CONFIG_OPL_EMBER_DISPLAY, 1);
    configSetInt(&cfg, CONFIG_OPL_EMBER_DISPLAY_MODE, 0);
    emberLoadSettings(&cfg);
    expect5("new key beats legacy", 0, U, U, U, U);

    /* Save writes only what was changed, and always drops the legacy key after migrating it. */
    clearStore();
    configSetInt(&cfg, CONFIG_OPL_EMBER_DISPLAY, 2);
    emberLoadSettings(&cfg);
    gEmberDither = EMBER_DITHER_DEFAULT; /* changed back to Default: stored, so its key gets removed */
    emberSaveSettings(&cfg);
    if (!has(CONFIG_OPL_EMBER_DISPLAY_MODE, &v) || v != EMBER_DISPLAY_480) {
        printf("FAIL save: ember_display_mode must hold the migrated 480i (2)\n");
        fails++;
    }
    if (has(CONFIG_OPL_EMBER_DISPLAY, &v)) {
        printf("FAIL save: the legacy ember_display key must be dropped once migrated\n");
        fails++;
    }
    if (!has(CONFIG_OPL_EMBER_DITHER, &v) || v != 0) {
        printf("FAIL save: a setting changed back to Default must be stored as 0\n");
        fails++;
    }
    if (has(CONFIG_OPL_EMBER_SHADING, &v) || has(CONFIG_OPL_EMBER_CONTROLLER, &v)) {
        printf("FAIL save: a setting never changed in RiptOPL must not be written\n");
        fails++;
    }
    gEmberShading = U; /* and an unset one must be removed if an old value was stored */
    configSetInt(&cfg, CONFIG_OPL_EMBER_SHADING, EMBER_SHADING_24);
    emberSaveSettings(&cfg);
    if (has(CONFIG_OPL_EMBER_SHADING, &v)) {
        printf("FAIL save: an unset setting must remove its stored key\n");
        fails++;
    }

    if (!fails)
        printf("ember settings: global load, legacy migration and changed-only save verified\n");
    return fails ? 1 : 0;
}
'''

global_functions = ''.join(function_text(opl_c, 'src/opl.c', sig) for sig in (
    'static int emberSettingGet(',
    'static void emberSettingSet(',
    'static void emberLoadSettings(',
    'static void emberSaveSettings(',
))
global_defines = defines(config_h, 'include/config.h', CONFIG_KEYS) + \
    defines(opl_h, 'include/opl.h', ('EMBER_SETTING_UNSET',))
global_enums = ember_enums(opl_h)

if not failures:
    compile_and_run('ember_globals', GLOBALS_HARNESS.replace('@DEFINES@', global_defines)
                    .replace('@ENUMS@', global_enums).replace('@FUNCTIONS@', global_functions))

# The load and save must actually be called from the config load/save paths.
config_paths = re.sub(r'/\*.*?\*/|//[^\n]*', '', opl_c, flags=re.S)
load_config = function_text(config_paths, 'src/app/settingsio.cpp', 'void _loadConfig(')
save_config = function_text(config_paths, 'src/opl.c', 'static void _saveConfig(')
if 'emberLoadSettings(configOPL);' not in load_config:
    failures.append('src/opl.c: _loadConfig does not call emberLoadSettings(configOPL)')
if 'emberSaveSettings(configOPL);' not in save_config:
    failures.append('src/opl.c: the settings save does not call emberSaveSettings(configOPL)')
if re.search(r'configSetInt\(configOPL, CONFIG_OPL_EMBER_DISPLAY,', opl_c):
    failures.append('src/opl.c: the legacy ember_display key is still written directly')

# --- A settings row stores a value only when the user actually changed it (src/ui/guisettings.cpp) ------------

gui_c = read('src/ui/gui.cpp') + read('src/ui/guisettings.cpp') + read('src/ui/dialogs.cpp')

ROW_HARNESS = r'''
#include <stdio.h>

struct UIItem { int unused; };
#define EMBER_SETTING_UNSET -1
static int picked;
static int diaGetInt(struct UIItem *ui, int id, int *value) { (void)ui; (void)id; *value = picked; return 1; }

@FUNCTIONS@

static int fails;
static void expect(const char *what, int shown, int current, int pick, int want)
{
    int got;
    struct UIItem ui;
    picked = pick;
    got = emberSettingFromRow(&ui, 1, shown, current);
    if (got != want) {
        printf("FAIL %s: got %d, want %d\n", what, got, want);
        fails++;
    }
}

int main(void)
{
    expect("never set, left at Default", 0, EMBER_SETTING_UNSET, 0, EMBER_SETTING_UNSET);
    expect("never set, a value picked", 0, EMBER_SETTING_UNSET, 2, 2);
    expect("set, left alone", 1, 1, 1, 1);
    expect("set, changed back to Default", 1, 1, 0, 0);
    expect("stored Default, left alone", 0, 0, 0, 0);
    if (!fails)
        printf("ember settings: a row stores a value only when it was changed\n");
    return fails ? 1 : 0;
}
'''

# Every Ember row is on the PS1 page, gets its enum on the composed `ui`, and is read back through
# emberSettingFromRow -- a row wired any other way renders empty or never saves (see gui.c).
dialogs_c = read('src/ui/dialogs.cpp')
page = function_text(gui_c, 'src/ui/guisettings.cpp', 'static int guiSettingsShowPopstarter(')
for row, var in (('CFG_EMBER_DISPLAY', 'gEmberDisplay'), ('CFG_EMBER_TIMING', 'gEmberTiming'),
                 ('CFG_EMBER_DITHER', 'gEmberDither'), ('CFG_EMBER_SHADING', 'gEmberShading'),
                 ('CFG_EMBER_CONTROLLER', 'gEmberController')):
    if f'{{UI_ENUM, {row},' not in dialogs_c:
        failures.append(f'src/dialogs.c: no {row} row on the PS1 page')
    if page and f'diaSetEnum(ui, {row},' not in page:
        failures.append(f'src/ui/guisettings.cpp: {row} gets no enum list on the composed page')
    if page and f'emberSettingFromRow(ui, {row},' not in page:
        failures.append(f'src/ui/guisettings.cpp: {row} is not read back through emberSettingFromRow')
    if page and f'{var} = emberSettingShown' not in page and f'Shown = emberSettingShown({var})' not in page:
        failures.append(f'src/ui/guisettings.cpp: {var} is not shown through emberSettingShown')
if page and '_STR_EMBER_480P_CONFIRM' not in page:
    failures.append('src/ui/guisettings.cpp: choosing Ember 480p does not ask for confirmation')

# --- Ember Game Settings (per game) -------------------------------------------------------------

# An Ember row's CFG is keyed by its full folder name: its startup is that name cut to 12 characters,
# which made two "Crash Bandic..." games share one CFG, and a Favourites proxy has no startup at all.
populate = function_text(read('src/sources/supportbase.cpp'), 'src/sources/supportbase.cpp', 'config_set_t *sbPopulateConfigIn(')
if populate and not re.search(r'isPs1\s*=\s*isVcd\s*\|\|\s*cueIsCueEntry\(game\)', populate):
    failures.append('src/supportbase.c: sbPopulateConfig does not treat an Ember row as PS1')
if populate and 'cfgKey = isPs1 ? game->name : game->startup' not in populate:
    failures.append('src/supportbase.c: sbPopulateConfig does not key an Ember row by its full name')

menusys_c = read('src/ui/menusys.cpp')
vcd_menu = function_text(menusys_c, 'src/ui/menusys.cpp', 'void menuInitVcdMenu(')
if vcd_menu and not re.search(r'if \(isEmber && !readOnly\)\s*submenuAppendItem\(&appMenu, -1, NULL, APP_EMBER_GAME_SETTINGS', vcd_menu):
    failures.append('src/ui/menusys.cpp: Ember Game Settings is not offered only on Ember rows')
if not re.search(r'menuID == APP_EMBER_GAME_SETTINGS\)\s*\{\s*guiShowEmberGameSettings\(\);\s*menuReleaseConfig\(itemConfig\);', menusys_c):
    failures.append('src/ui/menusys.cpp: APP_EMBER_GAME_SETTINGS must release the borrowed CFG after the dialog')
if 'menuInitVcdMenu(kind == FAV_KIND_CUE, ' not in read('src/app/opl.cpp') + read('src/app/settingsio.cpp') + read('src/ui/menuitems.cpp'):
    failures.append('src/opl.c: the PS1 Triangle menu is not told whether the row is an Ember row')

game_page = function_text(gui_c, 'src/ui/guisettings.cpp', 'void guiShowEmberGameSettings(')
for key, row in (
    ('CONFIG_ITEM_EMBER_TIMING', 'CFG_EMBER_TIMING'),
    ('CONFIG_ITEM_EMBER_DITHER', 'CFG_EMBER_DITHER'),
    ('CONFIG_ITEM_EMBER_SHADING', 'CFG_EMBER_SHADING'),
    ('CONFIG_ITEM_EMBER_CONTROLLER', 'CFG_EMBER_CONTROLLER'),
):
    if game_page and f'diaGetInt(diaEmberGameConfig, {row},' not in game_page:
        failures.append(f'src/ui/guisettings.cpp: Ember Game Settings does not read {row} back')
    if game_page and f'configSetInt(configSet, {key},' not in game_page:
        failures.append(f'src/ui/guisettings.cpp: Ember Game Settings never stores {key}')
if game_page and 'menuSaveConfig()' not in game_page:
    failures.append('src/ui/guisettings.cpp: Ember Game Settings does not save the CFG')
if game_page and 'menuSaveEmberGameSettings(configSet)' not in game_page:
    failures.append('src/ui/guisettings.cpp: Ember Game Settings does not save settings.txt before launch')

row_function = function_text(gui_c, 'src/ui/guisettings.cpp', 'static int emberSettingFromRow(')
if row_function:
    compile_and_run('ember_row', ROW_HARNESS.replace('@FUNCTIONS@', row_function))

# --- The settings.txt rewrite (src/sources/cuesupport.cpp) ------------------------------------------------

cue_c = read('src/sources/cuesupport.cpp')

REWRITE_HARNESS = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define CUE_SETTINGS_MAX 8191
#define EMBER_SETTINGS_NAME "settings.txt"
#define open(path, flags) 1
#define close(fd) ((void)0)
static int chunk, failRead;
static int read(int fd, char *buf, int size)
{
    const char *parts[] = {"exit path: hdd0:__system:pfs:/x.elf\n", "exit path: mc0:/BOOT.ELF\n", ""};
    if (chunk && failRead)
        return -1;
    return snprintf(buf, size, "%s", parts[chunk++]);
}

#define EMBER_SETTING_UNSET -1
typedef struct
{
    const char *key;
    const char *value;
} cue_setting_t;

@FUNCTIONS@

static int fails;
static void expect(const char *what, const char *before, const cue_setting_t *want, int n, const char *wantOut)
{
    char out[256];
    int len = cueRewriteSettings(before, (int)strlen(before), want, n, out, sizeof(out));
    if (len < 0 || len != (int)strlen(wantOut) || memcmp(out, wantOut, len) != 0) {
        printf("FAIL %s: got [%.*s] (%d), want [%s]\n", what, len < 0 ? 0 : len, out, len, wantOut);
        fails++;
    }
}

int main(void)
{
    const cue_setting_t ditherOff[] = {{"dither", "off"}};
    const cue_setting_t dropDisplay[] = {{"display", NULL}};
    const cue_setting_t dropBoth[] = {{"display", NULL}, {"dither", NULL}};
    const cue_setting_t two[] = {{"display", "480p"}, {"dither", "on"}};
    char small[5];

    expect("new key into an empty file", "", ditherOff, 1, "dither:off\n");
    expect("replace, keeping comments and other keys", "Dither : on\r\n# my notes\nfoo: 1\n", ditherOff, 1,
           "# my notes\nfoo: 1\ndither:off\n");
    expect("remove one key, keep the rest", "display: 240\ncontroller: d2a\n", dropDisplay, 1, "controller: d2a\n");
    expect("a key not asked about is left alone", "shading: 24\n", ditherOff, 1, "shading: 24\ndither:off\n");
    expect("leading blanks and upper case still match", "  DISPLAY:480\n", dropDisplay, 1, "");
    expect("comment lines are never keys", "# display: 240\n; dither: off\n", dropBoth, 2, "# display: 240\n; dither: off\n");
    expect("a longer key is not ours", "displayx: 1\n", dropDisplay, 1, "displayx: 1\n");
    expect("several keys, written in order", "", two, 2, "display:480p\ndither:on\n");
    expect("every line of the key goes, once written", "dither:on\ndither:off\n", ditherOff, 1, "dither:off\n");
    expect("no final newline", "foo:1", ditherOff, 1, "foo:1\ndither:off\n");
    expect("nothing asked: file kept as is", "foo: 1\n# x\n", ditherOff, 0, "foo: 1\n# x\n");
    if (cueRewriteSettings("", 0, ditherOff, 1, small, sizeof(small)) != -1) {
        printf("FAIL a result that does not fit must return -1\n");
        fails++;
    }

    /* Unset settings produce no work at all, so a hand-written file is never opened for writing. */
    {
        cue_setting_t list[4];
        int n = 0;
        static const char *const values[] = {NULL, "on", "off"};
        cueWantSetting(list, &n, "dither", EMBER_SETTING_UNSET, values, 3);
        cueWantSetting(list, &n, "dither", 7, values, 3);
        if (n != 0) {
            printf("FAIL an unset or out-of-range setting must add nothing (added %d)\n", n);
            fails++;
        }
        cueWantSetting(list, &n, "dither", 0, values, 3);
        cueWantSetting(list, &n, "dither", 2, values, 3);
        if (n != 2 || list[0].value != NULL || strcmp(list[1].value, "off") != 0) {
            printf("FAIL Default must mean remove (NULL) and 2 must mean off\n");
            fails++;
        }
    }

    /* Exit Game's target decides whether the APA drivers must be left for Ember. */
    {
        static const struct { const char *text; int apa; } exits[] = {
            {"exit path: hdd0:__system:pfs:/launcher/RIPTOPL-RA-UNPAKT.ELF\n", 1},
            {"menu: on\r\nExit Path :HDD0:__common:pfs:/OPL.ELF\r\n", 1},
            {"exit path: mass0:/Ember/RIPT109.ELF\n", 0},
            {"exit path: hdd1:__common:pfs:/BOOT.ELF", 1},
            {"exit_path: hdd0:__system:pfs:/x.elf", 1},
            {"exitpath: HDD1:__common:pfs:/x.elf", 1},
            {"exit path: hdd0:__system:pfs:/x.elf\nexit_path: mass0:/BOOT.ELF", 0},
            {"exit path: hddbackup/BOOT.ELF\n", 0},
            {"exit path: hdd10:__common:pfs:/BOOT.ELF\n", 0},
            {"exit path: hdd0:\r\n", 0},
            {"exit path:\n", 0},
            {"# exit path: hdd0:__system:pfs:/x.elf\n", 0},
            {"exit paths: hdd0:__system:pfs:/x.elf\n", 0},
            {"exit path: hdd0:__system:pfs:/a.elf\nexit path: mc0:/BOOT/BOOT.ELF", 0},
            {"display: 480p\n", 0},
        };
        for (unsigned i = 0; i < sizeof(exits) / sizeof(exits[0]); i++) {
            if (cueSettingsExitPathIsApa(exits[i].text, (int)strlen(exits[i].text)) != exits[i].apa) {
                printf("FAIL exit path case %u: [%s] should be %d\n", i, exits[i].text, exits[i].apa);
                fails++;
            }
        }
        for (failRead = 0; failRead <= 1; failRead++) {
            chunk = 0;
            if (cueEmberExitPathIsApa("mass0:/EMBER/ember.elf")) {
                printf("FAIL classified an incomplete exit path read (error=%d)\n", failRead);
                fails++;
            }
        }
    }

    if (!fails)
        printf("ember settings: settings.txt rewrite keeps every line it was not asked about\n");
    return fails ? 1 : 0;
}
'''

rewrite_functions = ''.join(function_text(cue_c, 'src/sources/cuesupport.cpp', sig) for sig in (
    'static int cueLineSetsKey(',
    'static int cueRewriteSettings(',
    'static void cueWantSetting(',
    'static int cueReadSettings(',
    'static int cueSettingsExitPathIsApa(',
    'int cueEmberExitPathIsApa(',
))
if rewrite_functions.count('{') >= 4:
    compile_and_run('ember_rewrite', REWRITE_HARNESS.replace('@FUNCTIONS@', rewrite_functions))

# The launch path and explicit save only open a file when they have something to do there.
apply_fn = function_text(cue_c, 'src/sources/cuesupport.cpp', 'void cueApplySettings(')
save_game_fn = function_text(cue_c, 'src/sources/cuesupport.cpp', 'int cueSaveGameSettings(')
if apply_fn and not re.search(r'if \(nGlobal > 0\)', apply_fn):
    failures.append('cueApplySettings: the main settings.txt must only be touched when a global setting is set')
if save_game_fn and not re.search(r'if \(nGame == 0\)\s*return 1;', save_game_fn):
    failures.append('cueSaveGameSettings: a game with no managed setting must not touch settings.txt')

APPLY_HARNESS = r'''
#include <stdio.h>
#include <string.h>

typedef struct
{
    int timingPresent, timing;
    int ditherPresent, dither;
    int shadingPresent, shading;
    int controllerPresent, controller;
} config_set_t;

typedef struct
{
    const char *key;
    const char *value;
} cue_setting_t;

#define EMBER_GAMES_FOLDER "games"
#define EMBER_SETTINGS_NAME "settings.txt"
#define LOG(...) ((void)0)
@DEFINES@
@ENUMS@

int gEmberDisplay = EMBER_SETTING_UNSET;
int gEmberTiming = EMBER_SETTING_UNSET;
int gEmberDither = EMBER_SETTING_UNSET;
int gEmberShading = EMBER_SETTING_UNSET;
int gEmberController = EMBER_SETTING_UNSET;

static int globalTouches, gameTouches, writeResult = 1;
static char lastGamePath[768];

static int configGetInt(config_set_t *cfg, const char *key, int *value)
{
    if (strcmp(key, CONFIG_ITEM_EMBER_TIMING) == 0 && cfg->timingPresent) {
        *value = cfg->timing;
        return 1;
    }
    if (strcmp(key, CONFIG_ITEM_EMBER_DITHER) == 0 && cfg->ditherPresent) {
        *value = cfg->dither;
        return 1;
    }
    if (strcmp(key, CONFIG_ITEM_EMBER_CONTROLLER) == 0 && cfg->controllerPresent) {
        *value = cfg->controller;
        return 1;
    }
    if (strcmp(key, CONFIG_ITEM_EMBER_SHADING) == 0 && cfg->shadingPresent) {
        *value = cfg->shading;
        return 1;
    }
    return 0;
}
static const char *cueEmberFolder(void) { return "EMBER"; }
static char cueSep(const char *prefix) { (void)prefix; return '/'; }
static int cueRewriteSettingsFile(const char *path, const cue_setting_t *want, int count)
{
    (void)want;
    (void)count;
    if (strstr(path, "/games/") != NULL) {
        gameTouches++;
        snprintf(lastGamePath, sizeof(lastGamePath), "%s", path);
    } else
        globalTouches++;
    return writeResult;
}

@FUNCTIONS@

static int fails;
static void reset(config_set_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    gEmberDisplay = EMBER_SETTING_UNSET;
    gEmberTiming = EMBER_SETTING_UNSET;
    gEmberDither = EMBER_SETTING_UNSET;
    gEmberShading = EMBER_SETTING_UNSET;
    gEmberController = EMBER_SETTING_UNSET;
    globalTouches = gameTouches = 0;
    lastGamePath[0] = '\0';
    writeResult = 1;
}
static void expect(const char *what, int globalWant, int gameWant)
{
    if (globalTouches != globalWant || gameTouches != gameWant) {
        printf("FAIL %s: touched global=%d game=%d, want %d %d\n", what,
               globalTouches, gameTouches, globalWant, gameWant);
        fails++;
    }
}

int main(void)
{
    config_set_t cfg;

    reset(&cfg);
    cueApplySettings("mass0:/", "Game", &cfg);
    expect("empty global and game lists do no file I/O", 0, 0);

    reset(&cfg);
    gEmberDisplay = EMBER_DISPLAY_240;
    cueApplySettings("mass0:/", "Game", &cfg);
    expect("one global setting touches only main settings", 1, 0);

    reset(&cfg);
    cfg.timingPresent = 1;
    cfg.timing = EMBER_TIMING_NTSC;
    cfg.ditherPresent = 1;
    cfg.dither = EMBER_DITHER_OFF;
    cueApplySettings("mass0:/", "Game", &cfg);
    expect("per-game timing/dither touch only game settings", 0, 1);

    reset(&cfg);
    cfg.shadingPresent = 1;
    cfg.shading = EMBER_SHADING_24;
    cueApplySettings("mass0:/", "Game", &cfg);
    expect("one game setting touches only game settings", 0, 1);

    reset(&cfg);
    cfg.controllerPresent = 1;
    cfg.controller = EMBER_CONTROLLER_DEFAULT;
    cueApplySettings("mass0:/", "Game", &cfg);
    expect("per-game Default touches game settings to remove its key", 0, 1);

    reset(&cfg);
    cfg.controllerPresent = 1;
    cfg.controller = EMBER_CONTROLLER_D2A;
    cueApplySettings("mass0:/", NULL, &cfg);
    expect("no game identity means no game file access", 0, 0);

    reset(&cfg);
    cfg.shadingPresent = 1;
    cfg.shading = EMBER_SHADING_24;
    cueApplySettings("mass0:/", "../x", &cfg);
    expect("path-like game names do not touch game settings", 0, 0);

    reset(&cfg);
    gEmberDisplay = EMBER_DISPLAY_240;
    cfg.shadingPresent = 1;
    cfg.shading = EMBER_SHADING_24;
    if (!cueSaveGameSettings("mass0:/", "Game", &cfg))
        fails++;
    expect("explicit game save does not write global settings", 0, 1);
    if (strcmp(lastGamePath, "mass0:/EMBER/games/Game/settings.txt") != 0) {
        printf("FAIL explicit save used wrong game path: %s\n", lastGamePath);
        fails++;
    }
    writeResult = 0;
    if (cueSaveGameSettings("mass0:/", "Game", &cfg) != 0) {
        printf("FAIL failed settings.txt write reported success\n");
        fails++;
    }

    if (!fails)
        printf("ember settings: apply guards prevent file access for empty setting lists\n");
    return fails ? 1 : 0;
}
'''

if apply_fn and save_game_fn:
    apply_functions = (function_text(cue_c, 'src/sources/cuesupport.cpp', 'int cueNameLaunchable(') +
                       function_text(cue_c, 'src/sources/cuesupport.cpp', 'static void cueWantSetting(') +
                       save_game_fn +
                       apply_fn)
    apply_defines = (defines(config_h, 'include/config.h',
                             ('CONFIG_ITEM_EMBER_TIMING', 'CONFIG_ITEM_EMBER_DITHER',
                              'CONFIG_ITEM_EMBER_SHADING', 'CONFIG_ITEM_EMBER_CONTROLLER')) +
                     defines(cuesupport_h, 'include/cuesupport.h', ('CUE_NAME_LAUNCH_MAX',)) +
                     defines(opl_h, 'include/opl.h', ('EMBER_SETTING_UNSET',)))
    if apply_functions.count('{') >= 3:
        compile_and_run('ember_apply', APPLY_HARNESS.replace('@DEFINES@', apply_defines)
                        .replace('@ENUMS@', ember_enums(opl_h)).replace('@FUNCTIONS@', apply_functions))

# Execute the actual per-game editor against simulated dialog rows. An absent CFG value is -1,
# while the displayed Default row is 0: comparing those raw values used to rewrite an untouched game.
EDITOR_HARNESS = APPLY_HARNESS.split('@FUNCTIONS@', 1)[0] + r'''
#define _l(x) "label"
#define CFG_EMBER_TIMING 0
#define CFG_EMBER_DITHER 1
#define CFG_EMBER_SHADING 2
#define CFG_EMBER_CONTROLLER 3
#define diaEmberGameConfig 0
#define UIID_BTN_OK 1
static config_set_t editorCfg;
static int rows[4], changedRow = -1, changedValue, dialogResult = 1;
static int cfgWrites, gameWrites, cfgWriteResult = 1;
static config_set_t *gameMenuLoadConfig(void *unused) { (void)unused; return &editorCfg; }
static void diaSetEnum(int ui, int row, const char **values) { (void)ui; (void)row; (void)values; }
static void diaSetInt(int ui, int row, int value) { (void)ui; rows[row] = value; }
static int diaExecuteDialog(int ui, int a, int b, void *c) { (void)ui; (void)a; (void)b; (void)c; return dialogResult; }
static void diaGetInt(int ui, int row, int *value) { (void)ui; *value = row == changedRow ? changedValue : rows[row]; }
static int configSetInt(config_set_t *cfg, const char *key, int value)
{
    if (strcmp(key, CONFIG_ITEM_EMBER_TIMING) == 0) { cfg->timingPresent = 1; cfg->timing = value; }
    if (strcmp(key, CONFIG_ITEM_EMBER_DITHER) == 0) { cfg->ditherPresent = 1; cfg->dither = value; }
    if (strcmp(key, CONFIG_ITEM_EMBER_SHADING) == 0) { cfg->shadingPresent = 1; cfg->shading = value; }
    if (strcmp(key, CONFIG_ITEM_EMBER_CONTROLLER) == 0) { cfg->controllerPresent = 1; cfg->controller = value; }
    return 1;
}
static int menuSaveConfig(void) { cfgWrites++; return cfgWriteResult; }
static int menuSaveEmberGameSettings(config_set_t *cfg) { (void)cfg; gameWrites++; return 1; }
static int guiMsgBox(const char *text, int confirm, void *ui) { (void)text; (void)confirm; (void)ui; return 1; }
@EDITOR@
int main(void)
{
    guiShowEmberGameSettings();
    if (cfgWrites != 0 || editorCfg.timingPresent || editorCfg.ditherPresent || editorCfg.shadingPresent || editorCfg.controllerPresent)
        return puts("FAIL untouched Default created managed overrides"), 1;
    changedRow = CFG_EMBER_SHADING;
    changedValue = EMBER_SHADING_24;
    guiShowEmberGameSettings();
    if (cfgWrites != 1 || editorCfg.shading != EMBER_SHADING_24 || gameWrites != 2)
        return puts("FAIL changed game was not saved immediately"), 1;
    changedValue = 0;
    guiShowEmberGameSettings();
    if (cfgWrites != 2 || editorCfg.shading != 0 || !editorCfg.shadingPresent)
        return puts("FAIL return to Default did not manage removal"), 1;
    cfgWriteResult = 0;
    changedValue = EMBER_SHADING_24;
    guiShowEmberGameSettings();
    if (gameWrites != 3)
        return puts("FAIL failed CFG save still wrote settings.txt"), 1;
    dialogResult = -1;
    guiShowEmberGameSettings();
    if (cfgWrites != 3 || gameWrites != 3)
        return puts("FAIL cancelling the editor wrote settings"), 1;
    puts("ember settings: untouched Default, immediate save, reset, failed CFG and cancel verified");
    return 0;
}
'''
editor_functions = (function_text(gui_c, 'src/ui/guisettings.cpp', 'static int emberSettingShown(') +
                    function_text(gui_c, 'src/ui/guisettings.cpp', 'static int emberGameSettingGet(') + game_page)
compile_and_run('ember_editor', EDITOR_HARNESS.replace('@DEFINES@', apply_defines)
                .replace('@ENUMS@', ember_enums(opl_h)).replace('@EDITOR@', editor_functions))

# All five Ember launch legs call cueApplySettings with the game name and configSet.
for rel in ('src/sources/bdmlaunch.cpp', 'src/sources/ethsupport.cpp', 'src/sources/hddsupport.cpp', 'src/sources/mmcesupport.cpp', 'src/sources/udpfssupport.cpp'):
    content = read(rel)
    if 'cueApplySettings(' not in content:
        failures.append('%s: does not call cueApplySettings' % rel)
    if 'cueApplyDisplaySetting(' in content:
        failures.append('%s: still calls the legacy cueApplyDisplaySetting' % rel)
if 'cueApplyDisplaySetting(' in read('src/sources/cuesupport.cpp'):
    failures.append('src/sources/cuesupport.cpp: legacy cueApplyDisplaySetting is still present')

# --- APA HDD: the partition Ember inherits must be WRITE-THROUGH (src/sources/hddsupport.cpp) -----------------
# FIO_MT_RDWR is 0x00. PFS commits on write/close only when the mount flags carry 0x02 (ps2sdk libpfs
# PFS_FIO_ATTR_WRITEABLE); otherwise writes wait in its RAM cache for an unmount or sync that Ember never
# issues, and a reset loses the memory cards (Gageformer/Ember#69).
hdd_c = read('src/sources/hddsupport.cpp')
if not re.search(r'^#define HDD_PFS_MT_WRITETHROUGH 0x02\b', hdd_c, re.M):
    failures.append('src/sources/hddsupport.cpp: HDD_PFS_MT_WRITETHROUGH must be 0x02 (libpfs PFS_FIO_ATTR_WRITEABLE)')
ember_leg = function_text(hdd_c, 'src/sources/hddsupport.cpp', 'static void hddDoLaunchEmber(')
if ember_leg and 'fileXioMount(hddPrefix, mountSrc, FIO_MT_RDWR | HDD_PFS_MT_WRITETHROUGH)' not in ember_leg:
    failures.append('src/sources/hddsupport.cpp: the Ember partition must be mounted write-through, or its saves never reach the disk')

# Global Timing / Dithering / Shading / Controller reach every PS1 game; newly setting one warns and points at
# the per-game menu (FifthFox: Arcade's Greatest Hits 1 crashed; Gageformer: only Display belongs globally).
popstarter_page = function_text(gui_c, 'src/ui/guisettings.cpp', 'static int guiSettingsShowPopstarter(')
if popstarter_page:
    if 'guiMsgBox(_l(_STR_EMBER_GLOBAL_WARNING), 0, NULL);' not in popstarter_page:
        failures.append('guiSettingsShowPopstarter: newly setting a global Ember Timing/Dithering/Shading/Controller must warn')
    for name in ('emberTiming', 'emberDither', 'emberShading', 'emberController'):
        if '(%s != g%s && %s > 0)' % (name, name[0].upper() + name[1:], name) not in popstarter_page:
            failures.append('guiSettingsShowPopstarter: the global-Ember warning must cover a newly set %s' % name)
# Labels are positional: EMBER_GLOBAL_WARNING was APPENDED after HINT_EMBER_TIMING (the last label when it
# landed). Later labels may follow it; it must never move ahead of the ones that existed before it.
base_labels = [line.strip()[len('- label: '):] for line in read('lng/tmpl/_base.yml').splitlines()
               if line.strip().startswith('- label: ')]
if 'EMBER_GLOBAL_WARNING' not in base_labels:
    failures.append('lng/tmpl/_base.yml: EMBER_GLOBAL_WARNING label is missing')
elif 'HINT_EMBER_TIMING' in base_labels and base_labels.index('EMBER_GLOBAL_WARNING') < base_labels.index('HINT_EMBER_TIMING'):
    failures.append('lng/tmpl/_base.yml: EMBER_GLOBAL_WARNING must stay after HINT_EMBER_TIMING (labels are positional)')

if failures:
    print('Ember settings checks FAILED:')
    for failure in failures:
        print(' - ' + failure)
    sys.exit(1)
