"""Exercise the real NBD startup, IRX import/export table config, and Ethernet cleanup."""
from pathlib import Path
import re
import subprocess
import tempfile
import yaml

root = Path(__file__).resolve().parents[2]
ps2_cfg = yaml.safe_load((root / "ps2.yaml").read_text(encoding="utf-8"))
lwnbd_target = next(t for t in ps2_cfg["targets"] if t["name"] == "lwnbdsvr")
assert lwnbd_target.get("imports_lst") == "modules/network/lwNBD/ports/playstation2/imports.c"
assert lwnbd_target.get("exports_tab") == "modules/network/lwnbdsvr/exports.tab"
exports_tab = (root / lwnbd_target["exports_tab"]).read_text(encoding="utf-8")
# Only code lines count: the header comment names the same macros.
code_lines = [line.strip() for line in re.sub(r"/\*.*?\*/", "", exports_tab, flags=re.S).splitlines()]
def code_line(prefix):
    return next(i for i, line in enumerate(code_lines) if line.startswith(prefix))
retonly_def = code_line("void _retonly(void)")
assert code_line("DECLARE_EXPORT_TABLE(lwnbd") < code_line("END_EXPORT_TABLE") < retonly_def
assert not any(Path(s).name in ("imports.c", "exports.c") for s in lwnbd_target["sources"])
for target in ps2_cfg["targets"]:
    if target.get("type") == "iop":
        assert not any(Path(s).name in ("imports.c", "exports.c") for s in target.get("sources", [])), (
            f"IOP target {target['name']} must use imports_lst/exports_tab instead of sources"
        )

ctl = (root / "src/app/lwnbdctl.cpp").read_text()
eth = (root / "src/sources/ethsupport.cpp").read_text()
flags = (root / "include/iosupport.h").read_text()
src = "\n".join(line for line in flags.splitlines() if line.startswith("#define") and "_EXCEPTION" in line)
src += r"""
#include <cassert>
#include <cstdio>
#include <initializer_list>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#define LOG(...) ((void)0)
constexpr int IO_MODE_SELECTED_ALL = 9;
char gExportName[64];
int gEnableWrite, bdm_irx, ps2atad_irx, lwnbdsvr_irx, size_bdm_irx, size_ps2atad_irx, size_lwnbdsvr_irx;
bool power = true, loaded, blocked, pending, cf, art = true, disconnected;
int fail, loads, start, resets, loadCount;
void *loadOrder[4];
char capturedExport[32];
uint8_t capturedReadonly;
int ethGetModulesLoaded() { return loaded; }
bool resumeAsked;
void netAllowResumeOnce() { resumeAsked = true; }
int ethLoadInitModules() {
    // Every start, retries included, lets a stack that stopped part-way carry on; one request per start.
    assert(resumeAsked);
    resumeAsked = false;
    ++loads; loaded = true; return fail == 1 ? -1 : 0;
}
void ethDeinitModules() { loaded = false; }
void sysShutdownDev9() { power = false; }
int sysLoadModuleBuffer(void *mod, int, int argc, char *argv) {
    assert(power && loaded && blocked);
    if (loadCount < 4)
        loadOrder[loadCount++] = mod;
    if (mod == &lwnbdsvr_irx) {
        // lwnbdsvr reads its config as argv; argc must be the full struct size.
        assert(argv != nullptr && argc == static_cast<int>(sizeof(capturedExport) + 1));
        std::memcpy(capturedExport, argv, sizeof(capturedExport));
        capturedReadonly = static_cast<uint8_t>(argv[sizeof(capturedExport)]);
    }
    int failCode = (mod == &bdm_irx) ? 2 : (mod == &ps2atad_irx ? 3 : 4);
    return fail == failCode ? -1 : 0;
}
bool cacheAbortMmceImageLoadsTimed(int) { return art; }
bool cacheCancelPendingImageLoadsTimed(int) { return true; }
void ioBlockOpsTimed(int b,int) { blocked = b; }
void ioBlockOps(int b) { blocked = b; }
bool ioHasPendingRequests() { return pending; }
bool sysIsPccfOwned() { return cf; }
void audioEnd() { ++resets; }
void guiExecDeferredOps() {}
void clearErrorMessage() {}
void unloadPads() {}
void padInit(int) {}
/* The pads fail this many starts first. delay(n) spins n quarter seconds; DelayThread sleeps what it asks. */
int padFailures;
long long waitedUs;
int startPads() {
    if (padFailures > 0) {
        --padFailures;
        return 0;
    }
    return 1;
}
void delay(int ticks) { waitedUs += 250000LL * ticks; }
int DelayThread(int us) { waitedUs += us; return 0; }
struct item_list_t { bool enabled = true; } menu;
item_list_t *ethInstance() { return &menu; }
struct EthSource {
    void *p = nullptr;
    int n = 0;
    void *&games() { return p; }
    void *&ps1Games() { return p; }
    int &gameCount() { return n; }
    int &ps1GameCount() { return n; }
    void smbDisconnect() { disconnected = true; }
    void cleanUp(item_list_t *, int);
} gEthSupport;
"""
begin = eth.index("void EthSource::cleanUp(")
src += eth[begin:eth.index("\n}", begin) + 2]
src += """
void deinitAllSupport(int flags, int mode) {
    assert(mode == IO_MODE_SELECTED_ALL);
    gEthSupport.cleanUp(&menu, flags);
}
"""
src += ctl[ctl.index("constexpr int LWNBD_ART"):ctl.index("static void unloadLwnbdSvr(")]
src += r"""
int main() {
    for (bool *gate : {&art, &pending, &cf}) {
        *gate = !*gate;
        assert(loadLwnbdSvr(&start) != 0 && !start && !blocked && !resets && power);
        *gate = !*gate;
    }
    for (int warm = 0; warm <= 1; ++warm) {
        for (fail = 0; fail <= 4; ++fail) {
            power = true; loaded = warm; loads = resets = loadCount = 0;
            disconnected = blocked = false;
            std::memset(loadOrder, 0, sizeof(loadOrder));
            assert((loadLwnbdSvr(&start) == 0) == (fail == 0));
            assert(loads == 1 && resets == start && start == (fail != 1));
            assert(blocked == start && disconnected == start);
            if (fail == 0) {
                assert(loadCount == 3 && loadOrder[0] == &bdm_irx &&
                       loadOrder[1] == &ps2atad_irx && loadOrder[2] == &lwnbdsvr_irx);
                assert(loaded && power);
                shutdownLwnbdNetwork();
                assert(!power && !loaded);
            } else if (fail == 1) {
                assert(loadCount == 0 && power && loaded);
                // Retrying after a preflight failure must succeed without losing DEV9 power.
                fail = 0;
                assert(loadLwnbdSvr(&start) == 0 && start == 1 && loaded && power);
                assert(loadCount == 3 && loadOrder[0] == &bdm_irx &&
                       loadOrder[1] == &ps2atad_irx && loadOrder[2] == &lwnbdsvr_irx);
                shutdownLwnbdNetwork();
                assert(!power && !loaded);
                fail = 1;
            } else {
                assert(!power && !loaded);
                if (fail == 2)
                    assert(loadCount == 1 && loadOrder[0] == &bdm_irx);
                else if (fail == 3)
                    assert(loadCount == 2 && loadOrder[0] == &bdm_irx && loadOrder[1] == &ps2atad_irx);
                else
                    assert(loadCount == 3 && loadOrder[0] == &bdm_irx &&
                           loadOrder[1] == &ps2atad_irx && loadOrder[2] == &lwnbdsvr_irx);
            }
        }
    }

    // Export name defaults to "hdd0" when empty and safely truncates 31+ char names.
    fail = 0; power = true; loaded = false; blocked = false;
    gExportName[0] = '\0'; gEnableWrite = 0;
    assert(loadLwnbdSvr(&start) == 0);
    assert(std::strcmp(capturedExport, "hdd0") == 0 && capturedReadonly == 1);
    shutdownLwnbdNetwork();

    power = true; loaded = false; blocked = false;
    std::memset(gExportName, 'a', 40);
    gExportName[40] = '\0';
    gEnableWrite = 1;
    assert(loadLwnbdSvr(&start) == 0);
    assert(capturedExport[31] == '\0' && std::strlen(capturedExport) == 31 && capturedReadonly == 0);
    shutdownLwnbdNetwork();

    // Pads that do not start at once are tried again every 50 ms, about 5 s in all, as the loop says. delay(50)
    // waited 12.5 s a try: 100 tries were 20 minutes on the status screen.
    power = true; loaded = false; blocked = false;
    padFailures = 3; waitedUs = 0;
    assert(loadLwnbdSvr(&start) == 0 && padFailures == 0);
    std::printf("pads failed 3 starts: waited %lld ms\n", waitedUs / 1000);
    assert(waitedUs >= 3 * 50000 && waitedUs <= 3 * 50000 + 1000);
    shutdownLwnbdNetwork();

    loaded = true; disconnected = false;
    gEthSupport.cleanUp(&menu, UNMOUNT_EXCEPTION);
    assert(loaded && !disconnected);
    gEthSupport.cleanUp(&menu, NO_EXCEPTION);
    assert(!loaded && disconnected);
}
"""
with tempfile.TemporaryDirectory() as d:
    exe = Path(d) / "nbd"
    subprocess.run(["g++", "-std=c++17", "-x", "c++", "-", "-o", exe], input=src, text=True, check=True)
    subprocess.run([exe], check=True)
# Stopping the server restarts the pads the same way; no wait in this file spins in quarter seconds.
code = re.sub(r"/\*.*?\*/", "", re.sub(r"//[^\n]*", "", ctl), flags=re.S)
assert not re.search(r"(?<![A-Za-z_])delay\s*\(", code), "lwnbdctl.cpp: wait with DelayThread, not util.c's delay()"
print("NBD cold/warm start, module order, export bounds, ps2.yaml, pad restart and cleanup passed")
