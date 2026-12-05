"""Execute the production PADEMU warning and core-selection logic with host stubs.

Ported from the original's test of the same name. RiptOPL also warns on the DVR Neutrino leg,
which the original leaves out, and reads the Favorites source mode through menuConfigSourceMode.
"""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]


def function(path, signature):
    source = (root / path).read_text(encoding="utf-8")
    # Keep offsets while hiding comments and literals from the brace scanner.
    masked = re.sub(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'',
                    lambda match: " " * len(match.group()), source, flags=re.DOTALL)
    start = source.index(signature)
    brace = masked.index("{", start)
    depth = 1
    end = brace + 1
    while depth and end < len(source):
        depth += (masked[end] == "{") - (masked[end] == "}")
        end += 1
    if depth:
        raise ValueError(f"Unterminated function: {path}: {signature}")
    return source[start:end]


warning = function("src/sources/supportbase.cpp", "void sysNeutrinoWarnPadEmu(")
core = function("src/ui/menusys.cpp", "static int menuConfigSourceMode(") + "\n" + \
    function("src/ui/menusys.cpp", "static int gameMenuCoreIsNeutrino(")
picker = "\n".join(function("src/sources/bdmsupport.cpp", signature) for signature in (
    "bool bdmNetRequiresExplicitOpl(",
    "int bdmNetBlockCoreLoader(",
    "int bdmDefaultCoreForMode(",
))
legs = {"src/sources/bdmlaunch.cpp": 1, "src/sources/hddsupport.cpp": 2,
        "src/sources/mmcesupport.cpp": 1, "src/sources/udpfssupport.cpp": 1}
for path, count in legs.items():
    source = (root / path).read_text(encoding="utf-8")
    at = 0
    for _ in range(count):
        args = source.index("if (sysNeutrinoArgsPreflight(", at)
        notice = source.index("sysNeutrinoWarnPadEmu(configSet);", args)
        at = source.index("sysLaunchNeutrino(", notice)
        assert args < notice < at, path

program = r'''
#include <assert.h>
#include <stddef.h>
#define CONFIG_GAME 1
#define CONFIG_ITEM_PADEMUSOURCE 1
#define CONFIG_ITEM_ENABLEPADEMU 2
#define CONFIG_ITEM_CORE_LOADER 3
#define _STR_NEUTRINO_PADEMU_WARN 1
#define LOG(...) ((void)0)
typedef struct { int source_present, source, enabled_present, enabled, core_present, core; } config_set_t;
static config_set_t global, game;
static void *gAutoLaunchGame, *gAutoLaunchBDMGame;
static int notices;
static config_set_t *configGetByType(int) { return &global; }
static int configGetInt(config_set_t *c, int key, int *value) {
    if (!c) return 0;
    if (key == CONFIG_ITEM_PADEMUSOURCE && c->source_present) { *value=c->source; return 1; }
    if (key == CONFIG_ITEM_ENABLEPADEMU && c->enabled_present) { *value=c->enabled; return 1; }
    if (key == CONFIG_ITEM_CORE_LOADER && c->core_present) { *value=c->core; return 1; }
    return 0;
}
static const char *_l(int) { return "warning"; }
struct Ui { int msgBox(const char *, int, void *) { notices++; return 1; } };
namespace host { static Ui ui() { return Ui(); } }
enum { ETH_MODE=1, HTTP_MODE, UDPFS_MODE, BDM_MODE, FAV_MODE, HDD_MODE, LIB_VIEW_PS1 };
enum { NET_BOOT_UDPBD, NET_BOOT_UDPFS };
typedef struct { int mode; } item_list_t;
typedef struct { struct { int id; } item; } row_t;
typedef struct { void *userdata; row_t *current; } menu_t;
typedef struct { menu_t *item; } selected_t;
static item_list_t support;
static row_t row;
static menu_t menu = { &support, &row };
static selected_t selected = { &menu }, *selected_item = &selected;
static config_set_t *itemConfig = &game;
static int gDefaultCoreLoader, view, favMode, udpbd, pccf, netProtocol;
static int menuSelectedRowView(item_list_t *) { return view; }
static int favGetItemSourceMode(int) { return favMode; }
static int bdmModeIsPCCF(int mode) { return mode == BDM_MODE && pccf; }
static int bdmModeIsUDPBD(int mode) { return mode == BDM_MODE && udpbd; }
static int bdmGetLoadedNetProtocol(void) { return netProtocol; }
@WARNING@
@PICKER@
@CORE@
int main(void) {
    global.enabled_present=1; global.enabled=1;
    sysNeutrinoWarnPadEmu(&game); assert(notices == 1);
    game.source_present=1; game.source=1; game.enabled_present=1; game.enabled=0;
    sysNeutrinoWarnPadEmu(&game); assert(notices == 1);
    game.enabled=1; global.enabled=0;
    sysNeutrinoWarnPadEmu(&game); assert(notices == 2);
    game.enabled_present=0;
    sysNeutrinoWarnPadEmu(&game); assert(notices == 2);
    game.enabled_present=1; game.enabled=1;
    gAutoLaunchGame=&game; sysNeutrinoWarnPadEmu(&game); assert(notices == 2);
    gAutoLaunchGame=NULL; gAutoLaunchBDMGame=&game;
    sysNeutrinoWarnPadEmu(&game); assert(notices == 2); gAutoLaunchBDMGame=NULL;
    support.mode=FAV_MODE; menu.current=NULL; view=0; gDefaultCoreLoader=0; game.core_present=0;
    assert(!gameMenuCoreIsNeutrino()); menu.current=&row;
    for (int favourite=0; favourite<2; favourite++) {
        for (int mode=ETH_MODE; mode<=HDD_MODE; mode++) {
            if (mode == FAV_MODE) continue;
            support.mode=favourite ? FAV_MODE : mode; favMode=mode;
            for (int defaultCore=0; defaultCore<2; defaultCore++) {
                gDefaultCoreLoader=defaultCore;
                for (int choice=-1; choice<3; choice++) {
                    game.core_present=choice>=0; game.core=choice;
                    for (udpbd=0; udpbd<2; udpbd++) {
                        for (pccf=0; pccf<2; pccf++) {
                            if (udpbd && pccf) continue;
                            for (netProtocol=NET_BOOT_UDPBD; netProtocol<=NET_BOOT_UDPFS; netProtocol++) {
                                view=0;
                                int sourceDefault=defaultCore;
#ifdef RETROACHIEVEMENTS
                                if (mode==UDPFS_MODE || (mode==BDM_MODE && udpbd && netProtocol==NET_BOOT_UDPFS))
                                    sourceDefault=1;
#endif
                                int expected=(choice<0 || choice==2) ? sourceDefault : choice;
                                if (mode==HTTP_MODE || (mode==BDM_MODE && pccf)) expected=0;
                                assert(gameMenuCoreIsNeutrino()==expected);
                                view=LIB_VIEW_PS1; assert(gameMenuCoreIsNeutrino()==0);
                            }
                        }
                    }
                }
            }
        }
    }
    return 0;
}
'''.replace("@WARNING@", warning).replace("@CORE@", core).replace("@PICKER@", picker)

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory)
    (path / "test.cpp").write_text(program, encoding="utf-8")
    for defines in ([], ["-DRETROACHIEVEMENTS"]):
        subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-DPADEMU", *defines,
                        str(path / "test.cpp"), "-o", str(path / "test.exe")], check=True)
        subprocess.run([str(path / "test.exe")], check=True)
    # PADEMU-disabled builds must keep the shared launch calls harmless.
    disabled = "#include <stddef.h>\ntypedef int config_set_t;\n" + warning + "\nint main(void) { sysNeutrinoWarnPadEmu(NULL); return 0; }\n"
    (path / "disabled.cpp").write_text(disabled, encoding="utf-8")
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    str(path / "disabled.cpp"), "-o", str(path / "disabled.exe")], check=True)
    subprocess.run([str(path / "disabled.exe")], check=True)
print("Neutrino PADEMU: inheritance, autolaunch, forced sources and Favourites passed")
