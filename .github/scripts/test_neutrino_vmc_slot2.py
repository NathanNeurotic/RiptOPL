"""Neutrino gets a VMC for slot 1 only.

Its mc_emu has a fixed table (vmcSpec, unchanged since it was added in 2023): slot 1 is emulated, slot 2 never is.
Neutrino loads the module for either argument, so -mc1 alone took slot 1 away from the game with no file behind it.
Runs the real sbBuildVmcNeutrinoArgs.
"""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = (ROOT / "src/sources/supportbase.cpp").read_text(encoding="utf-8")
start = SOURCE.index("void sbBuildVmcNeutrinoArgs(")
FUNCTION = SOURCE[start:SOURCE.index("\n}\n", start) + 3]

PROGRAM = r'''
#include <cassert>
#include <cstdio>
#include <cstring>
#define NEUTRINO_VMC_SLOTS 2
#define LOG(...) ((void)0)
struct neutrino_vmc_args_t { char arg[NEUTRINO_VMC_SLOTS][160]; };
struct config_set_t { const char *name[2]; int disabled[2]; };
enum { _STR_NEUTRINO_VMC_MISSING = 1, _STR_NEUTRINO_VMC_SLOT2 = 2 };
static int shown, missing;
static const char *_l(int id) { shown = shown * 10 + id; return ""; }
namespace host {
struct Ui { void warning(const char *, int) {} };
static Ui instance;
static Ui &ui() { return instance; }
}
static void configGetVMC(config_set_t *c, char *vmc, int length, int slot) { snprintf(vmc, length, "%s", c->name[slot]); }
static void configGetVMCDisable(config_set_t *c, int slot, int *disabled) { *disabled = c->disabled[slot]; }
static int sbFileExists(const char *) { return !missing; }
@FUNCTION@
static void check(const char *vmc1, const char *vmc2, int off1, int off2, const char *arg, int messages)
{
    config_set_t config = {{vmc1, vmc2}, {off1, off2}};
    neutrino_vmc_args_t args;
    memset(&args, 'x', sizeof(args));
    shown = 0;
    sbBuildVmcNeutrinoArgs(&config, "mass0:/", &args);
    if (strcmp(args.arg[0], arg) || args.arg[1][0] || shown != messages)
        fprintf(stderr, "VMCs [%s] [%s], off %d %d: got [%s] [%s], messages %d\n", vmc1, vmc2, off1, off2, args.arg[0], args.arg[1], shown);
    assert(!strcmp(args.arg[0], arg) && args.arg[1][0] == '\0' && shown == messages);
}
int main()
{
    const char *one = "-mc0=mass0:/VMC/A 1.bin";
    check("", "", 0, 0, "", 0);
    check("A 1", "", 0, 0, one, 0);
    check("", "B", 0, 0, "", 2);     // slot 2 only: no argument at all, so slot 1 keeps its real card
    check("A 1", "B", 0, 0, one, 2); // slot 2's file is not opened and not counted either
    check("A 1", "B", 1, 0, "", 2);  // Disable VMC 1
    check("A 1", "B", 0, 1, one, 0); // Disable VMC 2: nothing to say
    missing = 1;
    check("A 1", "", 0, 0, "", 1);
    check("", "B", 0, 0, "", 2);
}
'''.replace("@FUNCTION@", FUNCTION)

with tempfile.TemporaryDirectory() as tmp:
    src, exe = Path(tmp) / "slot2.cpp", Path(tmp) / "slot2.exe"
    src.write_text(PROGRAM, encoding="utf-8")
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)

print("PASS: Neutrino gets a VMC for slot 1 only, and the menu says so")
