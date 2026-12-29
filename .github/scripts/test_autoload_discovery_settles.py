"""Run production USB/MX4SIO discovery probes; autoload must leave them for the menu.

Ported from the original's test of the same name."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "src/sources/bdmsupport.cpp").read_text(encoding="utf-8")
start = source.index("    // MX4SIO initial discovery")
end = source.index("    // Recheck late iLink roots", start)
probe = source[start:end]
reset_fn = source[source.index("void bdmIopWasReset(void)"):]
reset_fn = reset_fn[:reset_fn.index("\n}") + 2]
clear_stmt = "moduleLoadFirstPassDone = udpbdSecondProbeDone = mx4sioSecondProbeDone = usbSecondProbeDone = ilinkProbeDone = 0;"
assert clear_stmt in reset_fn, "bdmIopWasReset must clear all five discovery latches to 0"
program = r"""
#include <assert.h>
#include <stdio.h>
#include <string.h>
static int gEnableMX4SIO, mx4sioModLoaded, iUSBModLoaded, bdmAutoLaunch;
static int mx4sioSecondProbeDone, usbSecondProbeDone;
static int slept_us, refreshes, scans, ready, usb_ready_at, opens, closes, loaded_before_us;
typedef unsigned int u32;
typedef unsigned long long u64;
#define BDM_TYPE_SDC 1
#define kBUSCLK 147456000
static u64 iUSBModLoadedAt;
static u64 GetTimerSystemTime(void) { return (u64)(slept_us + loaded_before_us) * (kBUSCLK / 1000) / 1000; }
static int bdmGetDeviceRootByType(int type, char *root, unsigned int size) {
    assert(type == BDM_TYPE_SDC && size >= 8);
    (void)root;
    return ready;
}
static int fileXioDopen(const char *path) {
    assert(!strcmp(path, "usb0:/"));
    opens++;
    return usb_ready_at >= 0 && slept_us >= usb_ready_at ? 7 : -1;
}
static void fileXioDclose(int fd) { assert(fd == 7); closes++; }
static void DelayThread(int us) { assert(us > 0 && us <= 600000); slept_us += us; }
static void bdmReprobeDevices(void) { refreshes++; }
static void bdmProbeMassSlots(const char *stage) { (void)stage; scans++; }
static void run(void) {
""" + probe + r"""
}
int main(int argc, char **argv) {
    ready = argc > 1;
    usb_ready_at = !ready ? -1 : !strcmp(argv[1], "late") ? 900000 : 0;
    /* "early": USBMASS_BD loaded 700 ms before this pass (the boot resolver), so no floor is left */
    loaded_before_us = ready && !strcmp(argv[1], "early") ? 700000 : 0;
    int expected_delay = !ready ? 2600000 : usb_ready_at ? usb_ready_at : loaded_before_us ? 0 : 600000;
    int expected_opens = !ready ? 20 : usb_ready_at / 100000 + 1;
    int expected_refreshes = ready ? 1 : 2;
    gEnableMX4SIO = mx4sioModLoaded = iUSBModLoaded = bdmAutoLaunch = 1;
    run(); run();
    assert(slept_us == 0 && refreshes == 0 && scans == 0 && opens == 0);
    bdmAutoLaunch = 0;
    run();
    assert(slept_us == expected_delay && opens == expected_opens && closes == ready);
    assert(refreshes == expected_refreshes && scans == 1);
    run();
    assert(slept_us == expected_delay && opens == expected_opens && scans == 1);
    gEnableMX4SIO = 0; run();
    gEnableMX4SIO = 1; ready = 0; run();
    assert(slept_us == expected_delay + 600000 && opens == expected_opens && scans == 1);
    puts("autoload skips settles; fallback waits once for ready, late or absent USB");
    return 0;
}
"""
with tempfile.TemporaryDirectory() as temp:
    cfile = Path(temp) / "settles.c"
    exe = Path(temp) / "settles.exe"
    cfile.write_text(program, encoding="utf-8")
    subprocess.run(["gcc", "-std=gnu99", "-Wall", "-Wextra", "-Werror", str(cfile), "-o", str(exe)], check=True, timeout=30)
    for args in ([], ["ready"], ["late"], ["early"]):
        subprocess.run([str(exe), *args], check=True, timeout=10)
