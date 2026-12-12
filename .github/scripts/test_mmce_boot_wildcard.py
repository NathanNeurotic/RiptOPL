"""Host test: an MMCE boot path without a slot number (OSDMenu's mmce?:/ or mmce:/, issue #750) settles on the
slot that holds the running ELF, so the settings home and Check for Updates name one card."""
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
#include <stdarg.h>
struct DIR { int x; };
static DIR aDir;
static char gBootDir[256], gBootLaunchDir[256], gBootElfName[64];
static const char *present; // the one file or root that exists
static int delays, resets;
static char configRoot[256];
static void configEnd() { resets++; }
static void configInit(char *dir) { snprintf(configRoot, sizeof(configRoot), "%s", dir); }
static int loads;
static void mmceLoadModules() { ++loads; }
static int usbLoads, gBootHomeBdm, gBootDirBdmType;
static constexpr int BDM_TYPE_USB = 1;
static void bdmLoadCoreModules(int force) { assert(force); ++usbLoads; }
@RESTORE@
static void diagLog(const char *, ...) {}
#define LOG(...) ((void)0)
#define O_RDONLY 0
static int open(const char *path, int) { return present && (!strcmp(path, present) || !strcmp(present, "both")) ? 3 : -1; }
static void close(int) {}
static DIR *opendir(const char *path) { return present && !strncmp(present, path, strlen(path)) ? &aDir : nullptr; }
static void closedir(DIR *) {}
static void DelayThread(int us) { assert(us == 200000); delays++; }
static void resolve() {
    @BRANCH@
}
static void run(const char *dir, const char *elf, const char *exists, const char *want) {
    snprintf(gBootDir, sizeof(gBootDir), "%s", dir);
    snprintf(gBootLaunchDir, sizeof(gBootLaunchDir), "%s", dir);
    snprintf(gBootElfName, sizeof(gBootElfName), "%s", elf);
    present = exists;
    configInit(gBootDir);
    resets = delays = loads = 0;
    resolve();
    assert(loads == (!strncmp(dir, "mmce", 4)));
    assert(!strcmp(configRoot, want));
    assert(resets == (strcmp(dir, want) != 0));
    if (strcmp(gBootDir, want) || strcmp(gBootLaunchDir, want)) {
        fprintf(stderr, "%s -> %s / %s, wanted %s\n", dir, gBootDir, gBootLaunchDir, want);
        assert(0);
    }
}
int main() {
    run("mmce?:/APPS/APP_RIPTOPL", "RIPTOPL.ELF", "mmce1:/APPS/APP_RIPTOPL/RIPTOPL.ELF", "mmce1:/APPS/APP_RIPTOPL");
    run("mmce?:/APPS/APP_RIPTOPL", "RIPTOPL.ELF", "mmce0:/APPS/APP_RIPTOPL/RIPTOPL.ELF", "mmce0:/APPS/APP_RIPTOPL");
    run("mmce:/APPS/APP_RIPTOPL", "RIPTOPL.ELF", "mmce1:/APPS/APP_RIPTOPL/RIPTOPL.ELF", "mmce1:/APPS/APP_RIPTOPL");
    run("mmce0:/APPS/APP_RIPTOPL", "RIPTOPL.ELF", "mmce0:", "mmce0:/APPS/APP_RIPTOPL");
    assert(delays == 0);
    restoreUpdateBootDevice();
    assert(loads == 2 && usbLoads == 0);
    run("mmce?:/APPS", "RIPTOPL.ELF", "both", "mmce?:/APPS");
    run("mmce?:/APPS", "", "mmce0:", "mmce?:/APPS");
    run("mass0:/APPS", "RIPTOPL.ELF", nullptr, "mass0:/APPS");
    gBootHomeBdm = 1;
    restoreUpdateBootDevice();
    assert(loads == 0 && usbLoads == 0); // unclassified mass is not proof of USB
    gBootDirBdmType = BDM_TYPE_USB;
    restoreUpdateBootDevice();
    assert(loads == 0 && usbLoads == 1);
    gBootHomeBdm = 0;
    run("mc0:/APPS", "RIPTOPL.ELF", nullptr, "mc0:/APPS");
    restoreUpdateBootDevice();
    assert(loads == 0 && usbLoads == 1);
    // Nothing found: the path is kept as given after the bounded wait.
    run("mmce?:/APPS/APP_RIPTOPL", "RIPTOPL.ELF", nullptr, "mmce?:/APPS/APP_RIPTOPL");
    assert(delays == 10);
    puts("MMCE slot wildcard settles on the card that holds the ELF");
    return 0;
}
"""


def main():
    src = (ROOT / "src/app/settingsio.cpp").read_text(encoding="utf-8")
    start = src.index('    if (!strncmp(gBootDir, "mmce", 4)) {')
    end = src.index("        return;\n    }\n", start) + len("        return;\n    }\n")
    branch = src[start:end]
    restore = src[src.index("static int bootHomeIsKnownMmce("):src.index("static int bootPathIsConcreteMass(")]
    swap = (ROOT / "src/app/lwnbdctl.cpp").read_text(encoding="utf-8").split("int oplSwapNicForUpdate(", 1)[1]
    assert swap.index("reset();") < swap.index("restoreUpdateBootDevice();") < swap.index("initAllSupport(1);")
    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        (tmp / "d.cpp").write_text(DRIVER.replace("@BRANCH@", branch).replace("@RESTORE@", restore), encoding="utf-8")
        exe = tmp / "d"
        subprocess.run([os.environ.get("CXX", "c++"), "-O1", "-Wall", "-Wextra", "-Werror", str(tmp / "d.cpp"),
                        "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    print("PASS: MMCE boot wildcard")


if __name__ == "__main__":
    sys.exit(main())
