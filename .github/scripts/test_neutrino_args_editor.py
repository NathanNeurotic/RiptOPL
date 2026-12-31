"""Check that the console editor can round-trip long fields and refuses overflow, and the Virtual Hard Drive switch."""

from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "src/sources/supportbase.cpp").read_text(encoding="utf-8").replace("\r\n", "\n")
source += (root / "src/ui/guigame.cpp").read_text(encoding="utf-8").replace("\r\n", "\n")


def function(name):
    match = re.search(r"^(?:static )?(?:int|void|bool) " + name + r"\([^;{]*\)\s*\{", source, re.M)
    if not match:
        raise RuntimeError(f"missing {name}")
    return source[match.start() : source.index("\n}", match.start()) + 2]


declarations = "\n".join(
    function(name) for name in ("naAppend", "naAppendKV", "neutrinoArgsParse", "neutrinoArgsAssemble")
)
switch = "\n".join(
    function(name) for name in ("neutrinoDriveSet", "guiGameShowNeutrinoDrive", "guiGameApplyNeutrinoDrive")
)
header = (root / "include/supportbase.h").read_text(encoding="utf-8")
struct = re.search(r"typedef struct\s*\{\s*int qb;.*?\} neutrino_args_t;", header, re.S)
if not struct:
    raise RuntimeError("missing neutrino_args_t")

harness = r"""
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
@STRUCT@
@FUNCTIONS@
static char neutrinoArgs[256], gNeutrinoArgs[256];
static int row;
#define diaSetInt(page, id, value) (row = (value))
#define diaGetInt(page, id, value) (*(value) = row)
@SWITCH@
// The switch as the page shows it for these arguments, then the arguments after it was moved to `on`
static int moved(const char *everyGame, const char *game, int shown, int on, const char *after)
{
    strcpy(gNeutrinoArgs, everyGame);
    strcpy(neutrinoArgs, game);
    guiGameShowNeutrinoDrive();
    if (row != shown)
        return 0;
    row = on;
    guiGameApplyNeutrinoDrive();
    guiGameShowNeutrinoDrive();
    return row == on && !strcmp(neutrinoArgs, after);
}
int main(void)
{
    const char *input = "-cfg=mc0:/NEUTRINO/config/a-very-long-configuration-name.toml -bsdfs=bd --b level=2";
    neutrino_args_t args;
    char output[256];
    neutrinoArgsParse(input, &args);
    if (strcmp(args.cfg, "mc0:/NEUTRINO/config/a-very-long-configuration-name.toml")) return 1;
    args.qb = 1;
    if (!neutrinoArgsAssemble(&args, output, sizeof(output))) return 2;
    if (strcmp(output, "-qb -cfg=mc0:/NEUTRINO/config/a-very-long-configuration-name.toml -bsdfs=bd --b level=2")) return 3;
    memset(args.cfg, 'x', sizeof(args.cfg) - 1);
    args.cfg[sizeof(args.cfg) - 1] = '\0';
    if (neutrinoArgsAssemble(&args, output, sizeof(output))) return 4;
    memset(&args, 0, sizeof(args));
    memset(args.extra, 'x', 220);
    args.extra[220] = '\0';
    if (!neutrinoArgsAssemble(&args, output, sizeof(output)) || strlen(output) != 220) return 5;
    // Without an image for every game: on enters the usual one, off takes the argument out again.
    if (!moved("", "-dbc", 0, 1, "-dbc -ata0=HDD/hdd0.img")) return 6;
    if (!moved("", "-ata0=HDD/other.img --b x", 1, 0, "--b x")) return 7;
    if (!moved("", "-ata0=HDD/other.img", 1, 1, "-ata0=HDD/other.img")) return 8;
    if (!moved("", "", 0, 0, "")) return 9;
    // With one: the game follows it, and only an exception is written.
    if (!moved("-ata0=HDD/all.img", "", 1, 0, "-ata0=no")) return 10;
    if (!moved("-ata0=HDD/all.img", "-ata0=no", 0, 1, "")) return 11;
    // No room for the argument: the switch goes back to off and nothing is cut.
    strcpy(gNeutrinoArgs, "");
    memset(neutrinoArgs, 'x', 250);
    neutrinoArgs[250] = '\0';
    row = 1;
    guiGameApplyNeutrinoDrive();
    if (row != 0 || strlen(neutrinoArgs) != 250) return 12;
    // Neutrino v1.9.0-beta6+ flags: -dev9=hide|share and -log=udp round-trip in their own fields;
    // unknown -dev9=/-log= values stay in extra and --b remains at the tail.
    neutrinoArgsParse("-dev9=share -log=udp --b foo=1", &args);
    if (args.dev9 != 2 || args.logUdp != 1 || strcmp(args.extra, "--b foo=1")) return 13;
    if (!neutrinoArgsAssemble(&args, output, sizeof(output)) || strcmp(output, "-dev9=share -log=udp --b foo=1")) return 14;
    neutrinoArgsParse("-dev9=hide -dev9=custom -log=file", &args);
    if (args.dev9 != 1 || args.logUdp != 0 || strcmp(args.extra, "-dev9=custom -log=file")) return 15;
    if (!neutrinoArgsAssemble(&args, output, sizeof(output)) || strcmp(output, "-dev9=hide -dev9=custom -log=file")) return 16;
    // -dev9=online (a Neutrino with online play) is a choice of the same row.
    neutrinoArgsParse("-dev9=online -bsdfs=no", &args);
    if (args.dev9 != 3 || strcmp(args.extra, "-bsdfs=no")) return 17;
    if (!neutrinoArgsAssemble(&args, output, sizeof(output)) || strcmp(output, "-dev9=online -bsdfs=no")) return 18;
    return 0;
}
"""

with tempfile.TemporaryDirectory() as tmp:
    program = Path(tmp) / "editor.c"
    binary = Path(tmp) / "editor"
    program.write_text(harness.replace("@STRUCT@", struct.group()).replace("@FUNCTIONS@", declarations).replace("@SWITCH@", switch), encoding="utf-8")
    subprocess.run(["gcc", "-std=gnu99", "-Wall", "-Werror", "-o", str(binary), str(program)], check=True)
    subprocess.run([str(binary)], check=True)

# The row offers every value the parser knows, in the parser's order.
page = (root / "src/ui/guisettings.cpp").read_text(encoding="utf-8")
names = re.search(r"\*neutrinoDev9Names\[\] = \{(.*?), NULL\};", page).group(1)
values = re.findall(r'"-dev9=(\w+)"\) == 0', function("neutrinoArgsParse"))
assert re.findall(r"_l\(_STR_(\w+)\)", names) == ["DEFAULT"] + ["NARGS_DEV9_" + value.upper() for value in values], names

print("neutrino args editor: long value round-trip, flag order, DEV9 values, and overflow rejection OK")
