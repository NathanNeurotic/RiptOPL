"""Compile the real Neutrino -gc converter and pin the per-core compatibility contract."""
from pathlib import Path
import os
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]


def read(path):
    return (root / path).read_text(encoding="utf-8").replace("\r\n", "\n")


source = read("src/platform/sysneutrino.cpp")
header = read("include/iosupport.h")
ui = read("src/ui/guigame.cpp")
support = read("src/sources/supportbase.cpp")

match = re.search(r"^static int convertCompatmaskToModes\([^)]*\)\s*\{", source, re.M)
assert match is not None, "missing convertCompatmaskToModes"
function = source[match.start():source.index("\n}", match.start()) + 2]
defines = "\n".join(re.findall(r"^#define COMPAT_MODE_\d+ .*$", header, re.M))
assert "COMPAT_MODE_10" in defines, "missing COMPAT_MODE_10"

program = defines + "\n#include <stdio.h>\n#include <string.h>\n" + function + r'''
static int check(int mask, const char *want)
{
    char out[16];
    int n = convertCompatmaskToModes(mask, out, sizeof(out));
    if (strcmp(out, want) != 0 || n != (int)strlen(want)) {
        printf("mask %#x: got \"%s\" (%d), want \"%s\"\n", mask, out, n, want);
        return 1;
    }
    return 0;
}
int main(void)
{
    int bad = 0;
    char tiny[2];
    bad |= check(0, "");
    bad |= check(COMPAT_MODE_10, "0");
    bad |= check(COMPAT_MODE_10 | COMPAT_MODE_1 | COMPAT_MODE_3 | COMPAT_MODE_7, "037");
    bad |= check(COMPAT_MODE_1 | COMPAT_MODE_2 | COMPAT_MODE_3 | COMPAT_MODE_5 | COMPAT_MODE_7, "37");
    bad |= check(COMPAT_MODE_1 | COMPAT_MODE_2 | COMPAT_MODE_5, "");
    bad |= check(COMPAT_MODE_4 | COMPAT_MODE_6 | COMPAT_MODE_8 | COMPAT_MODE_9, "");
    bad |= check(COMPAT_MODE_3, "3");
    /* MODE0 remains first, and a short output buffer remains terminated. */
    if (convertCompatmaskToModes(COMPAT_MODE_10 | COMPAT_MODE_3 | COMPAT_MODE_7, tiny, sizeof(tiny)) != 1 || strcmp(tiny, "0") != 0)
        bad = 1;
    puts(bad ? "FAIL" : "ok");
    return bad;
}
'''

with tempfile.TemporaryDirectory() as tmp:
    src, exe = Path(tmp) / "modes.c", Path(tmp) / "modes"
    src.write_text(program)
    subprocess.run(["cc", "-std=c99", "-Wall", "-Werror", str(src), "-o", str(exe)], check=True)
    result = subprocess.run([str(exe)], capture_output=True, text=True)
    assert result.returncode == 0, result.stdout + result.stderr

state_match = re.search(r"^static void guiGameSetCoreAwareState\(void\)\s*\{", ui, re.M)
assert state_match is not None, "missing guiGameSetCoreAwareState"
state = ui[state_match.start():ui.index("\n}", state_match.start()) + 2]
for index in (0, 1, 3, 4, 5, 7, 8):
    line = f"diaSetEnabled(diaCompatConfig, COMPAT_MODE_BASE + {index}, !neutrino);"
    assert line in state, f"Mode {index + 1} must be disabled under Neutrino"
for index in (6, 9):
    line = f"diaSetEnabled(diaCompatConfig, COMPAT_MODE_BASE + {index}, neutrino);"
    assert line in state, f"Mode {index + 1} must be Neutrino-only"
for unsupported_mode in (1, 2, 4, 5, 6, 8, 9):
    unsupported = rf"\bCOMPAT_MODE_{unsupported_mode}\b"
    assert re.search(unsupported, function) is None, f"unsupported COMPAT_MODE_{unsupported_mode} must not reach Neutrino -gc"
assert "if (convertCompatmaskToModes(compatmask, gcModes, sizeof(gcModes)) > 0)" in source, "do not emit an empty -gc"
assert "COMPAT_MODE_BASE + 2" not in state, "shared Mode 3 must remain enabled for both cores"
assert "diaSetInt(" not in state and "diaSetString(" not in state, "core-aware greying must not mutate saved values"
assert "guiGameRefreshCompatDefaults(neutrino);" in state, "core changes must also refresh inherited mode values"

ui_helpers = []
for signature in (
    "static int guiGameReadCompatModes()",
    "static void guiGameSetCompatModes(int modes)",
    "static void guiGameRefreshCompatDefaults(int neutrino)",
    "static bool guiGameInheritsCompatModes(int modes)",
):
    start = ui.index(signature)
    ui_helpers.append(ui[start:ui.index("\n}", start) + 2])

save_start = ui.index("    if (guiGameInheritsCompatModes(compatMode))")
save_modes = ui[save_start:ui.index("    diaGetInt(diaCompatConfig, COMPAT_LOADER", save_start)]
load_start = ui.index("    compatTitleDefaults[0] = sbTitleCompatDefault")
load_end = ui.index("    guiGameSetCompatModes(compatDisplayedModes);", load_start)
load_modes = ui[load_start:ui.index("\n", load_end)]

dialog_program = defines + r'''
#ifdef TEST_CFG_IO
#include "include/opl.h"
#include "include/config.h"
int gEnableDebug;
#endif
#include <cassert>
enum { COMPAT_MODE_COUNT = 10, COMPAT_MODE_BASE = 0, diaCompatConfig = 0 };
static int rows[COMPAT_MODE_COUNT];
static int compatShownNeutrino, compatTitleDefaults[2], compatDisplayedModes, compatEditedModes;
static bool compatModesExplicit;
static void diaGetInt(int, int row, int *value) { *value = rows[row]; }
static void diaSetInt(int, int row, int value) { rows[row] = value; }
''' + "\n".join(ui_helpers) + r'''
#ifdef TEST_CFG_IO
static int sbTitleCompatDefault(config_set_t *configSet, int neutrino, int)
{
    const char *startup = NULL;
    assert(configGetStr(configSet, CONFIG_ITEM_STARTUP, &startup));
    assert(!strcmp(startup, "SLES_511.14"));
    return neutrino ? 0 : COMPAT_MODE_1;
}

static void loadDialogModes(config_set_t *configSet, int neutrino)
{
    const int device = 0;
    compatShownNeutrino = neutrino;
''' + load_modes + r'''
}

static void saveDialogModes(config_set_t *configSet)
{
    const int compatMode = guiGameReadCompatModes();
    int result = 0;
''' + save_modes + r'''
    assert(result || guiGameInheritsCompatModes(compatMode));
    assert(configWrite(configSet));
}
#endif

int main()
{
    compatTitleDefaults[0] = COMPAT_MODE_1;
    compatShownNeutrino = 1;
    guiGameRefreshCompatDefaults(0);
    assert(compatShownNeutrino == 0 && guiGameReadCompatModes() == COMPAT_MODE_1);
    guiGameRefreshCompatDefaults(1);
    assert(compatShownNeutrino == 1 && guiGameReadCompatModes() == 0);
    assert(guiGameInheritsCompatModes(0));

    // Disable the OPL title default, then save on Neutrino, whose default is already zero.
    guiGameRefreshCompatDefaults(0);
    guiGameSetCompatModes(0);
    guiGameRefreshCompatDefaults(1);
    assert(guiGameReadCompatModes() == 0 && !guiGameInheritsCompatModes(0));
    guiGameRefreshCompatDefaults(0);
    assert(guiGameReadCompatModes() == 0);
    guiGameSetCompatModes(COMPAT_MODE_1);
    guiGameRefreshCompatDefaults(0);
    guiGameRefreshCompatDefaults(1);
    assert(guiGameInheritsCompatModes(0));

    // A manual change follows the dialog across core switches; other bits inherit.
    guiGameSetCompatModes(COMPAT_MODE_3);
    guiGameRefreshCompatDefaults(0);
    assert(guiGameReadCompatModes() == (COMPAT_MODE_1 | COMPAT_MODE_3));
    guiGameSetCompatModes(COMPAT_MODE_3);
    guiGameRefreshCompatDefaults(1);
    guiGameRefreshCompatDefaults(0);
    assert(guiGameReadCompatModes() == COMPAT_MODE_3);
    guiGameSetCompatModes(COMPAT_MODE_1 | COMPAT_MODE_3);
    guiGameRefreshCompatDefaults(0);
    guiGameRefreshCompatDefaults(1);
    assert(guiGameReadCompatModes() == COMPAT_MODE_3);

    // An explicit zero remains zero when choosing a core with an OPL-only default.
    compatModesExplicit = true;
    guiGameSetCompatModes(0);
    guiGameRefreshCompatDefaults(0);
    assert(compatShownNeutrino == 0 && guiGameReadCompatModes() == 0);
    assert(!guiGameInheritsCompatModes(0));

#ifdef TEST_CFG_IO
    // Save a real CFG on Neutrino after disabling the inherited Mode 1 under OPL.
    config_set_t *config = configAlloc(0, NULL, "SLES_511.14.cfg");
    assert(config != NULL && configSetStr(config, CONFIG_ITEM_STARTUP, "SLES_511.14"));
    loadDialogModes(config, 0);
    assert(guiGameReadCompatModes() == COMPAT_MODE_1);
    guiGameSetCompatModes(0);
    guiGameRefreshCompatDefaults(1);
    saveDialogModes(config);
    configFree(config);

    config = configAlloc(0, NULL, "SLES_511.14.cfg");
    assert(config != NULL && configRead(config));
    int reopenedModes = -1;
    assert(configGetInt(config, CONFIG_ITEM_COMPAT, &reopenedModes) && reopenedModes == 0);
    configSetStr(config, CONFIG_ITEM_STARTUP, "SLES_511.14"); // restored by the game source on reopen
    loadDialogModes(config, 0);
    assert(compatModesExplicit && guiGameReadCompatModes() == 0);
    configFree(config);
#endif
}
'''

with tempfile.TemporaryDirectory() as tmp:
    src, exe = Path(tmp) / "dialog.cpp", Path(tmp) / "dialog"
    src.write_text(dialog_program)
    options = ["-std=gnu++17"]
    inputs = [str(src)]
    # The production file-buffer host library uses POSIX APIs. Keep the native Windows
    # converter and dialog checks runnable, and run the CFG round trip in Linux CI.
    if os.name != "nt":
        host = root / "tests/host"
        includes = (host / "stub", host / "stub/include", root / "include", root)
        options += ["-DTEST_CFG_IO", "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined", "-no-pie"]
        options += [f"-I{path}" for path in includes]
        inputs.append(str(host / "lib_config_host.cpp"))
    subprocess.run(["c++", *options, *inputs, "-o", str(exe)], check=True)
    subprocess.run([str(exe)], cwd=tmp, check=True)

table_match = re.search(r"sbTitleCompatDefaults\[\]\s*=\s*\{(.*?)\n\};", support, re.S)
assert table_match is not None, "missing title compatibility defaults"
table = table_match.group(1)
for game_id in ("SLES_511.14", "SLUS_210.41", "SLUS_210.44", "SLUS_217.23"):
    entry = next((line for line in table.splitlines() if f'"{game_id}"' in line), "")
    assert "TITLE_CORE_OPL" in entry and "TITLE_CORE_ALL" not in entry, f"{game_id} has an OPL-only default"
for line in table.splitlines():
    if "TITLE_CORE_ALL" in line:
        modes = [int(mode) for mode in re.findall(r"COMPAT_MODE_(\d+)", line)]
        assert all(mode == 3 for mode in modes), f"only shared Mode 3 may be a cross-core default"

assert '"SLUS_213.86"' in support, "keep the Tales of the Abyss OPL seek-delay default"
assert "COMPAT_MODE_9" not in function, "RiptOPL Mode 9 must never become Neutrino MODE9"
print("neutrino compat modes: ok")
