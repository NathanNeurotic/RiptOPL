"""Host test: Launch Disc with Neutrino composes only the optical arguments (-bsd=no, -dvd=no|esr, -cwd, -logo for an
original disc, -dbc), asks the argument preview before any teardown, and the Start menu keeps plain Launch Disc native."""
import os
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]

DRIVER = r"""
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define LOG(...) ((void)0)
#define NEUTRINO_LAUNCH_DECLINED -2
static int gEnableDebug, confirmAnswer = 1, confirms, handoffs, fits = 1;
static char seen[256];
static void join(int argc, char *const *argv) {
    seen[0] = '\0';
    for (int i = 0; i < argc; i++) {
        strcat(seen, i ? " " : "");
        strcat(seen, argv[i]);
    }
}
static void diagLog(const char *, ...) {}
static const char *sysLastPathSeparator(const char *p) { const char *s = strrchr(p, '/'); return s ? s : strrchr(p, ':'); }
static int elfldrArgsFit(const char *, int, char *const *, void *, void *) { return fits; }
static int sysNeutrinoConfirmArgv(int argc, char *const *argv) { confirms++; join(argc, argv); return confirmAnswer; }
static int sysLoadELFKeepIOP(const char *, const char *, int argc, char **argv) { handoffs++; join(argc, argv); return 0; }
@FUNC@
int main() {
    assert(sysNeutrinoDiscLaunch("mass0:/neutrino/neutrino.elf", 0, 1, 1) == 0 && confirms == 1 && !handoffs);
    assert(!strcmp(seen, "mass0:/neutrino/neutrino.elf -bsd=no -dvd=no -cwd=mass0:/neutrino/ -logo"));
    gEnableDebug = 1;
    assert(sysNeutrinoDiscLaunch("mc0:NEUTRINO/neutrino.elf", 1, 1, 0) == 0 && handoffs == 1);
    assert(!strcmp(seen, "mc0:NEUTRINO/neutrino.elf -bsd=no -dvd=esr -cwd=mc0:NEUTRINO/ -dbc"));
    confirmAnswer = 0;
    assert(sysNeutrinoDiscLaunch("mc0:NEUTRINO/neutrino.elf", 0, 0, 1) == NEUTRINO_LAUNCH_DECLINED);
    fits = 0;
    assert(sysNeutrinoDiscLaunch("mc0:NEUTRINO/neutrino.elf", 0, 0, 1) == -1 && confirms == 2);
    assert(sysNeutrinoDiscLaunch(nullptr, 0, 0, 1) == -1);
    puts("Neutrino disc argv: optical arguments only, preview before teardown");
    return 0;
}
"""


def main():
    src = (ROOT / "src/platform/sysneutrino.cpp").read_text(encoding="utf-8")
    start = src.index("int sysNeutrinoDiscLaunch(")
    func = src[start:src.index("\n}\n", start) + 3]
    menu = (ROOT / "src/ui/menusys.cpp").read_text(encoding="utf-8")
    plain = menu[menu.index("if (id == MENU_LAUNCH_PS2_DISC)"):menu.index("} else if (id == MENU_LAUNCH_NEUTRINO_DISC)")]
    assert "sysLaunchDisc(&guiRenderProbeFrame)" in plain and "Neutrino" not in plain, "Launch Disc must stay native"
    base = (ROOT / "src/sources/supportbase.cpp").read_text(encoding="utf-8")
    launch = base[base.index("int sbLaunchDiscNeutrino("):]
    assert launch.index("host::launch().discCheckBusy()") < launch.index("sysProbeNeutrinoDisc(")
    assert launch.index("sysNeutrinoDiscLaunch(path, esr, gPS2Logo, 1)") < launch.index("deinitEx("), \
        "the preview and budget check come before the teardown"
    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        (tmp / "d.cpp").write_text(DRIVER.replace("@FUNC@", func), encoding="utf-8")
        subprocess.run([os.environ.get("CXX", "c++"), "-Wall", "-Wextra", "-Werror", str(tmp / "d.cpp"), "-o",
                        str(tmp / "d")], check=True)
        subprocess.run([str(tmp / "d")], check=True)
    print("PASS: Neutrino disc launch")


if __name__ == "__main__":
    sys.exit(main())
