"""Ember's settings in RiptOPL (docs/EMBER-INTEGRATION-PLAN.md, Part 10).

One table, emberSettings, holds every key of Ember's settings.txt that takes a fixed value: its spelling, its
values and where RiptOPL keeps the choice. A setting never changed in RiptOPL is not written, so a settings.txt
made by hand keeps working; one changed back to Default is removed from the file. The exit path is the one
key with free text and follows the same rule.

Everything below is compiled from the production source text, not a copy of it.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
failures = []

# Ember 0.812's README: the values of each key, and whether a game's own settings.txt is read for it too.
EMBER_KEYS = {
    'display': (('480', '240', '480p'), False),
    'deinterlace': (('blend', 'weave', 'progressive'), True),
    'deflicker': (('off', 'on'), True),
    'shading': (('15', '24', '24d'), True),
    'dither': (('on', 'off'), True),
    'timing': (('auto', 'ntsc', 'pal'), True),
    'controller': (('auto', 'analog', 'd2a'), True),
    'memory card': (('vmc', 'ps2', 'ps1', 'mmce'), True),
    'menu': (('on', 'alt', 'off'), True),
    'debug': (('off', 'on'), False),
}
# What a row calls each value. "480" is 480i to Ember.
LABELS = {
    '240': '240p', '480': '480i', '480p': '480p', 'blend': 'Blend', 'weave': 'Weave', 'progressive': 'Progressive',
    'on': '_STR_ON', 'off': '_STR_OFF', 'auto': '_STR_AUTO', '15': '15-bit', '24': '_STR_EMBER_SHADING_24', '24d': '_STR_EMBER_SHADING_24D',
    'ntsc': 'NTSC', 'pal': 'PAL', 'analog': 'Analog', 'd2a': 'D2A', 'vmc': 'VMC', 'ps2': 'PS2', 'ps1': 'PS1',
    'mmce': 'MMCE', 'alt': 'Alt',
}


def read(rel):
    return (root / rel).read_text(encoding='utf-8').replace('\r\n', '\n')


def function_text(source, where, signature):
    match = re.search(r'^' + re.escape(signature) + r'[^;{]*\)\s*\{', source, re.M)
    if match is None:
        failures.append('%s: %s...) not found' % (where, signature))
        return ''
    end = source.index('\n}', match.start())
    return source[match.start():end] + '\n}\n'


def piece(source, where, pattern):
    match = re.search(pattern, source, re.M | re.S)
    if match is None:
        failures.append('%s: nothing matches %s' % (where, pattern))
        return ''
    return match.group(0) + '\n'


def compile_and_run(name, program):
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / (name + '.c')
        exe = Path(tmp) / (name + ('.exe' if sys.platform == 'win32' else ''))
        src.write_text(program, encoding='utf-8')
        build = subprocess.run(['gcc', '-std=gnu99', '-Wall', '-Werror', '-Wno-unused-function', '-Wno-unused-variable',
                                '-o', str(exe), str(src)], capture_output=True, text=True, check=False)
        if build.returncode != 0:
            failures.append('%s harness did not compile:\n%s' % (name, build.stderr))
            return ''
        run = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
        if run.returncode != 0:
            lines = [line for line in run.stdout.splitlines() if line.startswith('FAIL')]
            failures.extend(lines or ['%s harness exited %d' % (name, run.returncode)])
        return run.stdout


opl_h = read('include/opl.h')
config_h = read('include/config.h')
cuesupport_h = read('include/cuesupport.h')
cue_c = read('src/sources/cuesupport.cpp')
gui_c = read('src/ui/guisettings.cpp')
dialogs_c = read('src/ui/dialogs.cpp')
menusys_c = read('src/ui/menusys.cpp')
settingsio_c = read('src/app/settingsio.cpp')

# --- The table: exactly Ember's keys and values --------------------------------------------------

CONFIG_SET = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* As much of a config set as the code under test uses. */
typedef struct
{
    char key[32][64], value[32][300];
    int used;
} config_set_t;
static int cfgFind(config_set_t *c, const char *key)
{
    for (int i = 0; i < c->used; i++)
        if (strcmp(c->key[i], key) == 0)
            return i;
    return -1;
}
static int configSetStr(config_set_t *c, const char *key, const char *value)
{
    int i = cfgFind(c, key);
    if (i < 0)
        i = c->used++;
    snprintf(c->key[i], sizeof(c->key[i]), "%s", key);
    snprintf(c->value[i], sizeof(c->value[i]), "%s", value);
    return 1;
}
static int configSetInt(config_set_t *c, const char *key, int value)
{
    char text[12];
    snprintf(text, sizeof(text), "%d", value);
    return configSetStr(c, key, text);
}
static int configGetInt(config_set_t *c, const char *key, int *value)
{
    int i = cfgFind(c, key);
    if (i < 0)
        return 0;
    *value = atoi(c->value[i]);
    return 1;
}
static int configGetStrCopy(config_set_t *c, const char *key, char *value, int size)
{
    int i = cfgFind(c, key);
    snprintf(value, size, "%s", i < 0 ? "" : c->value[i]);
    return i >= 0;
}
static int configRemoveKey(config_set_t *c, const char *key)
{
    int i = cfgFind(c, key);
    if (i >= 0)
        c->key[i][0] = '\0';
    return 1;
}
static int cfgKeys(config_set_t *c)
{
    int n = 0;
    for (int i = 0; i < c->used; i++)
        n += c->key[i][0] != '\0';
    return n;
}
static int fails;
#define CHECK(what, ok)                 \
    do {                                \
        if (!(ok)) {                    \
            printf("FAIL %s\n", what);  \
            fails++;                    \
        }                               \
    } while (0)
'''

TABLE = CONFIG_SET + (
    ''.join(m.group(0) + '\n' for m in re.finditer(r'^#define CONFIG_(?:OPL|ITEM)_EMBER_\w+\s+"[^"]*"', config_h, re.M)) +
    piece(opl_h, 'include/opl.h', r'^#define EMBER_SETTING_UNSET[^\n]*') +
    piece(opl_h, 'include/opl.h', r'^#define EMBER_DISPLAY_480P[^\n]*') +
    piece(opl_h, 'include/opl.h', r'^enum \{\s*EMBER_DISPLAY = 0,.*?^\};') +
    piece(cuesupport_h, 'include/cuesupport.h', r'^#define EMBER_VALUES_MAX \d+') +
    piece(cuesupport_h, 'include/cuesupport.h', r'^typedef struct\s*\{[^}]*\} ember_setting_t;') +
    piece(cue_c, 'src/sources/cuesupport.cpp', r'^const ember_setting_t emberSettings\[.*?^\};') +
    function_text(cue_c, 'src/sources/cuesupport.cpp', 'int cueGetSetting(') +
    '''
int gEmberSettings[EMBER_SETTING_COUNT];
char gEmberExitPath[256];
int gEmberExitPathSet;
static void unsetAll(void)
{
    for (int i = 0; i < EMBER_SETTING_COUNT; i++)
        gEmberSettings[i] = EMBER_SETTING_UNSET;
    gEmberExitPath[0] = '\\0';
    gEmberExitPathSet = 0;
}
''')

DUMP_HARNESS = TABLE + r'''
int main(void)
{
    for (int i = 0; i < EMBER_SETTING_COUNT; i++) {
        const ember_setting_t *s = &emberSettings[i];
        printf("%s|%s|%s|%s", s->key, s->configKey, s->gameKey != NULL ? s->gameKey : "", s->values[0] == NULL ? "" : "?");
        for (int v = 1; s->values[v] != NULL; v++)
            printf("%s%s", v > 1 ? "," : "", s->values[v]);
        printf("\n");
    }
    return 0;
}
'''

table = []
if not failures:
    table = [line.split('|') for line in compile_and_run('ember_table', DUMP_HARNESS).splitlines()]
    packed = (root / 'ship/EMBER/ember.elf').read_bytes()
    if sorted(row[0] for row in table) != sorted(EMBER_KEYS):
        failures.append('emberSettings: has %s, Ember reads %s' % (sorted(row[0] for row in table), sorted(EMBER_KEYS)))
    for key, config_key, game_key, values in table:
        want, per_game = EMBER_KEYS.get(key, ((), False))
        if sorted(values.split(',')) != sorted(want):
            failures.append('emberSettings: %s offers %s, Ember knows %s' % (key, values, ','.join(want)))
        if bool(game_key) != per_game:
            failures.append('emberSettings: %s must%s be offered per game' % (key, '' if per_game else ' not'))
        # An Ember older than the settings would skip them without a word. It reads plain numbers as numbers.
        for word in (key, *values.split(',')):
            if not word.isdigit() and word.encode() + b'\0' not in packed:
                failures.append('ship/EMBER/ember.elf: the packed Ember does not know "%s" (%s)' % (word, key))
    for column, what in ((1, 'main'), (2, 'per-game')):
        keys = [row[column] for row in table if row[column]]
        if len(set(keys)) != len(keys):
            failures.append('emberSettings: two settings share a %s config key' % what)
    # Settings files hold these numbers, so a value keeps its place for good.
    order = {row[0]: row[3] for row in table}
    for key, values in (('display', '240,480,480p'), ('timing', 'auto,ntsc,pal'), ('dither', 'on,off'),
                        ('controller', 'auto,analog,d2a')):
        if order.get(key) != values:
            failures.append('emberSettings: the saved numbers of %s mean %s, not %s' % (key, values, order.get(key)))
    if not order.get('shading', '').startswith('15,24'):
        failures.append('emberSettings: shading 1 is 15 and 2 is 24 in every saved file')

# --- Global settings: load, migration, save (src/app/settingsio.cpp) ------------------------------

GLOBALS_HARNESS = TABLE + r'''
@FUNCTIONS@
static config_set_t cfg;
static void load(void) { emberLoadSettings(&cfg); }
static void clear(void) { memset(&cfg, 0, sizeof(cfg)); }
static int allBut(int setting, int want)
{
    for (int i = 0; i < EMBER_SETTING_COUNT; i++)
        if (i != setting && gEmberSettings[i] != want)
            return 0;
    return 1;
}

int main(void)
{
    int v;
    char text[64];

    clear();
    load();
    CHECK("a config that never saw these keys sets nothing", allBut(-1, EMBER_SETTING_UNSET) && !gEmberExitPathSet);
    emberSaveSettings(&cfg);
    CHECK("and saving it writes none of them", cfgKeys(&cfg) == 0);

    /* Every value of every setting survives a save and a load, 0 (= changed back to Default) included. */
    for (int i = 0; i < EMBER_SETTING_COUNT; i++) {
        for (v = 0; v == 0 || emberSettings[i].values[v] != NULL; v++) {
            unsetAll();
            clear();
            gEmberSettings[i] = v;
            emberSaveSettings(&cfg);
            CHECK("one setting saves one key", cfgKeys(&cfg) == 1);
            unsetAll();
            load();
            CHECK(emberSettings[i].key, gEmberSettings[i] == v && allBut(i, EMBER_SETTING_UNSET));
        }
        /* Edited by hand, or from a later build: it must not be written into anyone's file. */
        configSetInt(&cfg, emberSettings[i].configKey, v);
        load();
        CHECK("one past the last value reads as never set", gEmberSettings[i] == EMBER_SETTING_UNSET);
        configSetInt(&cfg, emberSettings[i].configKey, 99);
        load();
        CHECK("a wild value reads as never set", gEmberSettings[i] == EMBER_SETTING_UNSET);
        configSetInt(&cfg, emberSettings[i].configKey, -3);
        load();
        CHECK("a negative value reads as never set", gEmberSettings[i] == EMBER_SETTING_UNSET);
        emberSaveSettings(&cfg);
        CHECK("saving an unset setting removes its old key", !configGetInt(&cfg, emberSettings[i].configKey, &v));
    }

    /* The old display key was written on every save, so its 0 cannot be told from "never touched" and
       reads as unset; 1 (240) and 2 (480i -- it always was) were chosen and carry over. It never held 3. */
    for (v = 0; v <= 3; v++) {
        clear();
        configSetInt(&cfg, CONFIG_OPL_EMBER_DISPLAY, v);
        load();
        CHECK("the old display key carries over", gEmberSettings[EMBER_DISPLAY] == (v == 1 || v == 2 ? v : EMBER_SETTING_UNSET));
    }
    clear();
    configSetInt(&cfg, CONFIG_OPL_EMBER_DISPLAY, 1);
    configSetInt(&cfg, CONFIG_OPL_EMBER_DISPLAY_MODE, 0);
    load();
    CHECK("the new display key wins, even at 0", gEmberSettings[EMBER_DISPLAY] == 0);
    emberSaveSettings(&cfg);
    CHECK("a save drops the old display key", !configGetInt(&cfg, CONFIG_OPL_EMBER_DISPLAY, &v));

    /* The exit path: a path, or empty once it was cleared here. */
    clear();
    unsetAll();
    strcpy(gEmberExitPath, "mc0:/APPS/RIPTOPL.ELF");
    gEmberExitPathSet = 1;
    emberSaveSettings(&cfg);
    unsetAll();
    load();
    CHECK("the exit path survives", gEmberExitPathSet && strcmp(gEmberExitPath, "mc0:/APPS/RIPTOPL.ELF") == 0);
    gEmberExitPath[0] = '\0';
    emberSaveSettings(&cfg);
    CHECK("a cleared exit path is saved as empty", configGetStrCopy(&cfg, CONFIG_OPL_EMBER_EXIT_PATH, text, sizeof(text)) && text[0] == '\0');
    unsetAll();
    load();
    CHECK("and stays cleared, not unset", gEmberExitPathSet && gEmberExitPath[0] == '\0');
    return fails != 0;
}
'''

global_functions = ''.join(function_text(settingsio_c, 'src/app/settingsio.cpp', sig) for sig in (
    'static void emberLoadSettings(', 'static void emberSaveSettings('))
if not failures:
    compile_and_run('ember_globals', GLOBALS_HARNESS.replace('@FUNCTIONS@', global_functions))

# The load and save must actually be called from the config load/save paths.
config_paths = re.sub(r'/\*.*?\*/|//[^\n]*', '', settingsio_c, flags=re.S)
if 'emberLoadSettings(configOPL);' not in function_text(config_paths, 'src/app/settingsio.cpp', 'void _loadConfig('):
    failures.append('src/app/settingsio.cpp: _loadConfig does not call emberLoadSettings(configOPL)')
if 'emberSaveSettings(configOPL);' not in function_text(config_paths, 'src/app/settingsio.cpp', 'static void _saveConfig('):
    failures.append('src/app/settingsio.cpp: the settings save does not call emberSaveSettings(configOPL)')

# --- The settings.txt rewrite (src/sources/cuesupport.cpp) ------------------------------------------------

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
    const char *parts[] = {"menu: on\n", "debug: on\n", ""};
    if (chunk && failRead)
        return -1;
    return snprintf(buf, size, "%s", parts[chunk++]);
}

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

    /* A network read may come in parts; one that breaks off is no file to rewrite. */
    for (failRead = 0; failRead <= 1; failRead++) {
        char text[64] = "";
        int len;
        chunk = 0;
        len = cueReadSettings(1, text, sizeof(text) - 1);
        if (failRead ? len != -1 : (len != 19 || strcmp(text, "menu: on\ndebug: on\n") != 0)) {
            printf("FAIL reading in parts (error=%d): %d [%s]\n", failRead, len, text);
            fails++;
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
    'static int cueReadSettings(',
))
if rewrite_functions.count('{') >= 4:
    compile_and_run('ember_rewrite', REWRITE_HARNESS.replace('@FUNCTIONS@', rewrite_functions))

# --- What a launch writes (src/sources/cuesupport.cpp) --------------------------------------------

WRITER_HARNESS = TABLE + r'''
#include <strings.h>
#include "@ROOT@/include/igrexit_path.h"
#define EMBER_GAMES_FOLDER "games"
#define EMBER_SETTINGS_NAME "settings.txt"
#define LOG(...) ((void)0)
@DEFINES@
typedef struct
{
    const char *key;
    const char *value;
} cue_setting_t;

static char mainFile[2048], gameFile[2048], gamePath[768];
static int mainWrites, gameWrites, writeResult;
static const char *cueEmberFolder(const char *prefix) { (void)prefix; return "EMBER"; }
static char cueSep(const char *prefix) { (void)prefix; return '/'; }
static int cueRewriteSettings(const char *before, int len, const cue_setting_t *want, int wantCount, char *after, int afterSize);
static int cueRewriteSettingsFile(const char *path, const cue_setting_t *want, int count)
{
    char after[2048];
    int game = strstr(path, "/games/") != NULL;
    char *file = game ? gameFile : mainFile;
    int len = cueRewriteSettings(file, (int)strlen(file), want, count, after, sizeof(after) - 1);

    if (game) {
        gameWrites++;
        snprintf(gamePath, sizeof(gamePath), "%s", path);
    } else
        mainWrites++;
    if (len < 0 || !writeResult)
        return 0;
    after[len] = '\0';
    strcpy(file, after);
    return 1;
}
@FUNCTIONS@

static config_set_t cfg;
static void reset(const char *mainText, const char *gameText)
{
    unsetAll();
    memset(&cfg, 0, sizeof(cfg));
    snprintf(mainFile, sizeof(mainFile), "%s", mainText);
    snprintf(gameFile, sizeof(gameFile), "%s", gameText);
    mainWrites = gameWrites = 0;
    writeResult = 1;
}
static void files(const char *what, const char *mainText, const char *gameText)
{
    if (strcmp(mainFile, mainText) != 0 || strcmp(gameFile, gameText) != 0) {
        printf("FAIL %s: main [%s] game [%s]\n", what, mainFile, gameFile);
        fails++;
    }
}
static int lastValue(int setting)
{
    int v = 1;
    while (emberSettings[setting].values[v + 1] != NULL)
        v++;
    return v;
}

int main(void)
{
    reset("menu: off\n", "timing: pal\n");
    cueApplySettings("mass0:/", "Game", &cfg, 0);
    CHECK("nothing set: no file is opened", mainWrites == 0 && gameWrites == 0);
    files("nothing set", "menu: off\n", "timing: pal\n");

    /* Each global setting on its own, then all of them, as Ember spells them. */
    for (int i = 0; i < EMBER_SETTING_COUNT; i++) {
        char want[64];
        reset("", "");
        gEmberSettings[i] = lastValue(i);
        snprintf(want, sizeof(want), "%s:%s\n", emberSettings[i].key, emberSettings[i].values[lastValue(i)]);
        cueApplySettings("mass0:/", "Game", &cfg, 0);
        files(emberSettings[i].key, want, "");
        CHECK("a global setting leaves the game's file alone", gameWrites == 0);
        gEmberSettings[i] = 0;
        cueApplySettings("mass0:/", "Game", &cfg, 0);
        files("back to Default takes the key out", "", "");
    }

    /* The same for a game, only for the keys Ember reads there. */
    for (int i = 0; i < EMBER_SETTING_COUNT; i++) {
        char want[64] = "";
        const char *key = emberSettings[i].gameKey != NULL ? emberSettings[i].gameKey : emberSettings[i].configKey;
        reset("", "");
        configSetInt(&cfg, key, lastValue(i));
        if (emberSettings[i].gameKey != NULL)
            snprintf(want, sizeof(want), "%s:%s\n", emberSettings[i].key, emberSettings[i].values[lastValue(i)]);
        cueApplySettings("mass0:/", "Game", &cfg, 0);
        files(emberSettings[i].key, "", want);
        CHECK("a game's setting leaves the main file alone", mainWrites == 0);
        CHECK("only a key Ember reads per game opens the game's file", gameWrites == (emberSettings[i].gameKey != NULL));
        configSetInt(&cfg, key, 0);
        cueApplySettings("mass0:/", "Game", &cfg, 0);
        files("a game back to Default inherits again", "", "");
        configSetInt(&cfg, key, 42);
        gameWrites = 0;
        cueApplySettings("mass0:/", "Game", &cfg, 0);
        CHECK("a value from nowhere is not written", gameWrites == 0);
    }

    /* The exit path. Ember takes the last of three spellings, so the other two must not stay behind. */
    reset("# mine\nexit_path: mass:/OLD.ELF\nmenu: off\nExitPath : mc1:/X.ELF\nexit path:mc0:/Y.ELF\n", "");
    cueApplySettings("mass0:/", "Game", &cfg, 0);
    CHECK("an exit path never set here is not touched", mainWrites == 0);
    strcpy(gEmberExitPath, "mass0:/My Apps/RIPTOPL.ELF");
    gEmberExitPathSet = 1;
    cueApplySettings("mass0:/", "Game", &cfg, 0);
    files("the exit path replaces every spelling", "# mine\nmenu: off\nexit path:mass0:/My Apps/RIPTOPL.ELF\n", "");
    strcpy(gEmberExitPath, "hdd0:__.EMBER:pfs:/RIPTOPL.ELF");
    cueApplySettings("pfs0:/", "Game", &cfg, 1);
    files("same APA partition", "# mine\nmenu: off\nexit path:pfs0:/RIPTOPL.ELF\n", "");
    /* Ember opens the text as it stands, so for APA it names the slot RiptOPL leaves the partition on. */
    {
        static const char *const apa[][2] = {
            {"hdd0:__system:pfs:/launcher/RIPTOPL-RA-UNPAKT.ELF", "pfs1:/launcher/RIPTOPL-RA-UNPAKT.ELF"},
            {"HDD0:/__common/My Apps/OPL.ELF", "pfs1:/My Apps/OPL.ELF"},
            {"hdd0:__common", "hdd0:__common"}, /* no file: kept as typed */
            {"mc0:/BOOT/BOOT.ELF", "mc0:/BOOT/BOOT.ELF"},
        };
        for (int i = 0; i < 4; i++) {
            char want[320];
            strcpy(gEmberExitPath, apa[i][0]);
            snprintf(want, sizeof(want), "# mine\nmenu: off\nexit path:%s\n", apa[i][1]);
            cueApplySettings("mass0:/", "Game", &cfg, 0);
            files(apa[i][0], want, "");
        }
    }
    gEmberExitPath[0] = '\0';
    cueApplySettings("mass0:/", "Game", &cfg, 0);
    files("a cleared exit path is taken out", "# mine\nmenu: off\n", "");

    /* Names and results. */
    reset("", "");
    configSetInt(&cfg, emberSettings[EMBER_TIMING].gameKey, 1);
    cueApplySettings("mass0:/", NULL, &cfg, 0);
    cueApplySettings("mass0:/", "../x", &cfg, 0);
    cueApplySettings("mass0:/", "Game", NULL, 0);
    CHECK("no game, a path for a name or no CFG: no game file", gameWrites == 0);
    gEmberSettings[EMBER_DISPLAY] = 1;
    CHECK("an explicit game save works", cueSaveGameSettings("mass0:/", "Game", &cfg) == 1);
    CHECK("in the game's folder", strcmp(gamePath, "mass0:/EMBER/games/Game/settings.txt") == 0);
    CHECK("and leaves the main file alone", mainWrites == 0);
    writeResult = 0;
    CHECK("a failed write is reported", cueSaveGameSettings("mass0:/", "Game", &cfg) == 0);

    return fails != 0;
}
'''

writer_functions = ''.join(function_text(cue_c, 'src/sources/cuesupport.cpp', sig) for sig in (
    'int cueNameLaunchable(', 'static int cueLineSetsKey(', 'static int cueRewriteSettings(', 'static void cueWantSetting(',
    'int cueSaveGameSettings(', 'void cueApplySettings('))
writer_functions = function_text(read('src/platform/system.cpp'), 'src/platform/system.cpp', 'int sysEmberExitOnApa(') + writer_functions
name_max = piece(cuesupport_h, 'include/cuesupport.h', r'^#define CUE_NAME_LAUNCH_MAX \d+')
if not failures:
    compile_and_run('ember_writer', WRITER_HARNESS.replace('@ROOT@', root.as_posix()).replace('@DEFINES@', name_max).replace('@FUNCTIONS@', writer_functions))

# Every way to start an Ember game brings the settings up to date first.
for rel in ('src/sources/bdmlaunch.cpp', 'src/sources/ethsupport.cpp', 'src/sources/hddsupport.cpp',
            'src/sources/mmcesupport.cpp', 'src/sources/udpfssupport.cpp'):
    if 'cueApplySettings(' not in read(rel):
        failures.append('%s: does not call cueApplySettings' % rel)

# --- The two pages (src/ui/guisettings.cpp) -------------------------------------------------------

PAGE_HARNESS = TABLE + r'''
#define _l(id) #id
enum { @ROWIDS@, ROW_COUNT };
struct UIItem { int unused; };
static struct UIItem mainPage[1], diaEmberGameConfig[1];
static const char *const *rowNames[ROW_COUNT];
static int row[ROW_COUNT], changedRow, changedValue;
#define UIID_BTN_OK 1

/* The per-game page has no Display and no Start-up Log row, and a missing row is simply not there. */
static int onPage(struct UIItem *ui, int id) { return ui == mainPage || (id != CFG_EMBER_DISPLAY && id != CFG_EMBER_DEBUG); }
static void diaSetEnum(struct UIItem *ui, int id, const char **names) { if (onPage(ui, id)) rowNames[id] = names; }
static void diaSetInt(struct UIItem *ui, int id, int value) { if (onPage(ui, id)) row[id] = value; }
static int diaGetInt(struct UIItem *ui, int id, int *value)
{
    if (!onPage(ui, id))
        return 0;
    *value = id == changedRow ? changedValue : row[id];
    return 1;
}
static int asked480p, warned, answer = 1;
static int guiMsgBox(const char *text, int confirm, void *ui)
{
    (void)ui;
    asked480p += confirm && strcmp(text, "_STR_EMBER_480P_CONFIRM") == 0;
    warned += strcmp(text, "_STR_EMBER_GLOBAL_WARNING") == 0;
    return answer;
}
static config_set_t game;
static int dialogResult = UIID_BTN_OK, cfgSaves, fileSaves, cfgSaveResult = 1;
static config_set_t *gameMenuLoadConfig(void *unused) { (void)unused; return &game; }
static int diaExecuteDialog(struct UIItem *ui, int id, int x, void *updater) { (void)ui; (void)id; (void)x; (void)updater; return dialogResult; }
static int menuSaveConfig(void) { cfgSaves++; return cfgSaveResult; }
static int menuSaveEmberGameSettings(config_set_t *c) { (void)c; fileSaves++; return 1; }
static char emberExitPathEdit[sizeof(gEmberExitPath)];
static char gBootDir[256], gBootLaunchDir[256], gBootElfName[64];
static char keyboardShows[256];
static const char *typed; /* NULL: left with Circle */
static int guiShowKeyboard(char *value, int size)
{
    snprintf(keyboardShows, sizeof(keyboardShows), "%s", value);
    if (typed != NULL)
        snprintf(value, size, "%s", typed);
    return typed != NULL;
}

@FUNCTIONS@

int main(void)
{
    /* What each row offers, for the comparison with Ember's values. */
    unsetAll();
    emberSetRows(mainPage, gEmberSettings);
    for (int i = 0; i < EMBER_SETTING_COUNT; i++) {
        printf("ROW %s|%s|", emberSettings[i].key, rowName[emberRows[i]]);
        for (int n = 0; rowNames[emberRows[i]][n] != NULL; n++)
            printf("%s%s", n > 0 ? "," : "", rowNames[emberRows[i]][n]);
        printf("\n");
        CHECK("a setting never changed shows as Default", row[emberRows[i]] == 0);
    }

    /* The global page: only a changed row is taken over. */
    for (int i = 0; i < EMBER_SETTING_COUNT; i++) {
        unsetAll();
        emberSetRows(mainPage, gEmberSettings);
        changedRow = -1;
        warned = 0;
        emberApplyRows(mainPage);
        CHECK("OK on an untouched page changes nothing", gEmberSettings[i] == EMBER_SETTING_UNSET && !gEmberExitPathSet);
        changedRow = emberRows[i];
        changedValue = 1;
        emberApplyRows(mainPage);
        for (int j = 0; j < EMBER_SETTING_COUNT; j++)
            CHECK("one changed row changes one setting", gEmberSettings[j] == (j == i ? 1 : EMBER_SETTING_UNSET));
        CHECK("what can break a game warns, the rest does not",
              warned == (i == EMBER_SHADING || i == EMBER_DITHER || i == EMBER_TIMING || i == EMBER_CONTROLLER));
        emberSetRows(mainPage, gEmberSettings);
        changedValue = warned = 0;
        emberApplyRows(mainPage);
        CHECK("back to Default is a change, without a warning", gEmberSettings[i] == 0 && warned == 0);
    }
    unsetAll();
    emberSetRows(mainPage, gEmberSettings);
    changedRow = CFG_EMBER_DISPLAY;
    changedValue = EMBER_DISPLAY_480P;
    CHECK("the 480p row is 480p", strcmp(emberSettings[EMBER_DISPLAY].values[EMBER_DISPLAY_480P], "480p") == 0);
    answer = 0;
    asked480p = 0;
    emberApplyRows(mainPage);
    CHECK("480p asks first, and No keeps the mode", asked480p == 1 && gEmberSettings[EMBER_DISPLAY] == EMBER_SETTING_UNSET);
    answer = 1;
    emberApplyRows(mainPage);
    CHECK("Yes takes it", asked480p == 2 && gEmberSettings[EMBER_DISPLAY] == EMBER_DISPLAY_480P);
    emberSetRows(mainPage, gEmberSettings);
    emberApplyRows(mainPage);
    CHECK("480p that was already set does not ask again", asked480p == 2);

    changedRow = -1;
    strcpy(emberExitPathEdit, "mc0:/APPS/RIPTOPL.ELF");
    emberApplyRows(mainPage);
    CHECK("a typed exit path is taken over", gEmberExitPathSet && strcmp(gEmberExitPath, emberExitPathEdit) == 0);
    emberExitPathEdit[0] = '\0';
    emberApplyRows(mainPage);
    CHECK("an emptied one stays managed, so Ember's key goes", gEmberExitPathSet && gEmberExitPath[0] == '\0');

    /* Its keyboard starts from the way back to this RiptOPL while nothing is set. */
    {
        static const char *const own[][4] = {
            {"hdd0:__system:pfs:/launcher", "mass0:/", "RIPTOPL.ELF", "hdd0:__system:pfs:/launcher/RIPTOPL.ELF"},
            {"mass:/APPS", "mass0:/APPS", "RIPTOPL.ELF", "mass0:/APPS/RIPTOPL.ELF"},
            {"mc0:", "mc0:", "RIPTOPL.ELF", "mc0:RIPTOPL.ELF"},
            {"pfs1:/launcher", "mass0:/", "RIPTOPL.ELF", ""}, /* back from Ember: the partition is unknown */
            {"", "", "", ""},
        };
        char text[32];
        for (int i = 0; i < 5; i++) {
            strcpy(gBootLaunchDir, own[i][0]);
            strcpy(gBootDir, own[i][1]);
            strcpy(gBootElfName, own[i][2]);
            typed = NULL;
            CHECK("Circle leaves the path empty", !guiEmberExitPathHandler(text, sizeof(text)) && emberExitPathEdit[0] == '\0');
            CHECK(own[i][0], strcmp(keyboardShows, own[i][3]) == 0);
        }
        typed = "mc0:/APPS/LAUNCHSTATION.ELF";
        CHECK("a path is taken over", guiEmberExitPathHandler(text, sizeof(text)) && strcmp(emberExitPathEdit, typed) == 0 && strcmp(text, typed) == 0);
        strcpy(gBootElfName, "RIPTOPL.ELF");
        typed = NULL;
        CHECK("a set path is shown as it is", !guiEmberExitPathHandler(text, sizeof(text)) && strcmp(keyboardShows, "mc0:/APPS/LAUNCHSTATION.ELF") == 0);
    }

    /* The per-game page. */
    guiShowEmberGameSettings();
    CHECK("OK on an untouched game stores nothing", cfgKeys(&game) == 0 && cfgSaves == 0);
    changedRow = CFG_EMBER_MEMORY_CARD;
    changedValue = 2;
    guiShowEmberGameSettings();
    CHECK("a changed row is stored, and only that one", cfgKeys(&game) == 1 && cueGetSetting(&game, emberSettings[EMBER_MEMORY_CARD].gameKey, EMBER_MEMORY_CARD) == 2);
    CHECK("and saved at once", cfgSaves == 1 && fileSaves == 2);
    changedValue = 0;
    guiShowEmberGameSettings();
    CHECK("back to Default is stored, so the key goes", cueGetSetting(&game, emberSettings[EMBER_MEMORY_CARD].gameKey, EMBER_MEMORY_CARD) == 0 && cfgSaves == 2);
    cfgSaveResult = 0;
    changedValue = 3;
    guiShowEmberGameSettings();
    CHECK("a CFG that cannot be saved leaves settings.txt alone", cfgSaves == 3 && fileSaves == 3);
    dialogResult = -1;
    guiShowEmberGameSettings();
    CHECK("leaving without OK saves nothing", cfgSaves == 3 && fileSaves == 3);
    return fails != 0;
}
'''

page_functions = (piece(gui_c, 'src/ui/guisettings.cpp', r'^static const short emberRows\[.*?\};') +
                  ''.join(function_text(gui_c, 'src/ui/guisettings.cpp', sig) for sig in (
                      'static void emberSetRows(', 'static int emberSettingFromRow(', 'static void emberApplyRows(',
                      'int guiEmberExitPathHandler(',
                      'void guiShowEmberGameSettings(')))
row_ids = sorted(set(re.findall(r'\bCFG_EMBER_\w+', page_functions)))
if not failures:
    names = 'static const char *const rowName[ROW_COUNT] = {%s};\n' % ', '.join('"%s"' % name for name in row_ids)
    output = compile_and_run('ember_pages', PAGE_HARNESS.replace('@ROWIDS@', ', '.join(row_ids))
                             .replace('@FUNCTIONS@', names + page_functions))
    values_of = {line[0]: line[3].split(',') for line in table}
    main_page = piece(dialogs_c, 'src/ui/dialogs.cpp', r'^struct UIItem diaVcdConfig\[\] = \{.*?^\s*\{UI_TERMINATOR\}\};')
    game_page = piece(dialogs_c, 'src/ui/dialogs.cpp', r'^struct UIItem diaEmberGameConfig\[\] = \{.*?^\s*\{UI_TERMINATOR\}\};')
    tab = piece(read('src/ui/settingsnav.cpp'), 'src/ui/settingsnav.cpp', r'^static const short navPs1Ember\[\] = \{[^}]*\};')
    rows = [line[4:].split('|') for line in output.splitlines() if line.startswith('ROW ')]
    if len(rows) != len(table):
        failures.append('emberSetRows: fills %d rows for %d settings' % (len(rows), len(table)))
    for key, row_id, shown in rows:
        want = ['_STR_DEFAULT'] + [LABELS[value] for value in values_of[key]]
        if shown.split(',') != want:
            failures.append('emberSetRows: %s shows %s, its values are %s' % (key, shown, ','.join(want)))
        if main_page.count('{UI_ENUM, %s,' % row_id) != 1 or not re.search(r'\b%s\b' % row_id, tab):
            failures.append('Settings > PS1 Games > Ember: %s needs one row, on that tab' % row_id)
        if game_page.count('{UI_ENUM, %s,' % row_id) != EMBER_KEYS[key][1]:
            failures.append('Ember Game Settings: %s must%s have a row' % (row_id, '' if EMBER_KEYS[key][1] else ' not'))
    if '{UI_STRING, CFG_EMBER_EXIT_PATH,' not in main_page or 'CFG_EMBER_EXIT_PATH' not in tab or 'EXIT_PATH' in game_page:
        failures.append('the exit path is one row, on the global Ember tab only')

# The global page fills the composed copy it shows, never the template it was made from, and an edit past the
# path's 31-character preview counts as a change.
page = function_text(gui_c, 'src/ui/guisettings.cpp', 'static int guiSettingsShowPopstarter(')
for want in ('emberSetRows(ui, gEmberSettings);', 'diaSetString(ui, CFG_EMBER_EXIT_PATH, emberExitPathEdit);',
             'emberApplyRows(ui);', 'strcmp(emberExitPathEdit, gEmberExitPath) != 0'):
    if page and want not in page:
        failures.append('guiSettingsShowPopstarter: %s is missing' % want)

# An Ember row's CFG is keyed by its full folder name: its startup is that name cut to 12 characters,
# which made two "Crash Bandic..." games share one CFG, and a Favourites proxy has no startup at all.
populate = function_text(read('src/sources/supportbase.cpp'), 'src/sources/supportbase.cpp', 'config_set_t *sbPopulateConfigIn(')
if populate and not re.search(r'isPs1\s*=\s*isVcd\s*\|\|\s*cueIsCueEntry\(game\)', populate):
    failures.append('src/sources/supportbase.cpp: sbPopulateConfig does not treat an Ember row as PS1')
if populate and 'cfgKey = isPs1 ? game->name : game->startup' not in populate:
    failures.append('src/sources/supportbase.cpp: sbPopulateConfig does not key an Ember row by its full name')

vcd_menu = function_text(menusys_c, 'src/ui/menusys.cpp', 'void menuInitVcdMenu(')
if vcd_menu and not re.search(r'if \(isEmber && !readOnly\)\s*submenuAppendItem\(&appMenu, -1, NULL, APP_EMBER_GAME_SETTINGS', vcd_menu):
    failures.append('src/ui/menusys.cpp: Ember Game Settings is not offered only on Ember rows')
if not re.search(r'menuID == APP_EMBER_GAME_SETTINGS\)\s*\{\s*guiShowEmberGameSettings\(\);\s*menuReleaseConfig\(itemConfig\);', menusys_c):
    failures.append('src/ui/menusys.cpp: APP_EMBER_GAME_SETTINGS must release the borrowed CFG after the dialog')
if 'menuInitVcdMenu(kind == FAV_KIND_CUE, ' not in read('src/app/opl.cpp') + settingsio_c + read('src/ui/menuitems.cpp'):
    failures.append('the PS1 Triangle menu is not told whether the row is an Ember row')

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
print('ember settings: table, load and save, settings.txt and both pages verified')
