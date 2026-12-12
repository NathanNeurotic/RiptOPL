"""Exercise the real NBD startup and Ethernet cleanup with a power-latched DEV9."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
ctl = (root / "src/app/lwnbdctl.cpp").read_text()
eth = (root / "src/sources/ethsupport.cpp").read_text()
flags = (root / "include/iosupport.h").read_text()
src = "\n".join(line for line in flags.splitlines() if line.startswith("#define") and "_EXCEPTION" in line)
src += r"""
#include <cassert>
#include <initializer_list>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#define LOG(...) ((void)0)
constexpr int IO_MODE_SELECTED_ALL = 9;
char gExportName[32];
int gEnableWrite, ps2atad_irx, lwnbdsvr_irx, size_ps2atad_irx, size_lwnbdsvr_irx;
bool power = true, loaded, blocked, pending, cf, art = true, disconnected;
int fail, loads, start, resets;
int ethGetModulesLoaded() { return loaded; }
int ethLoadInitModules() { ++loads; loaded = true; return fail == 1 ? -1 : 0; }
void ethDeinitModules() { loaded = false; }
void sysShutdownDev9() { power = false; }
int sysLoadModuleBuffer(void *mod, int, int, char *) {
    assert(power && loaded && blocked);
    return fail == (mod == &ps2atad_irx ? 2 : 3) ? -1 : 0;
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
int startPads() { return 1; }
void delay(int) {}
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
        for (fail = 0; fail <= 3; ++fail) {
            power = true; loaded = warm; loads = resets = 0; disconnected = blocked = false;
            assert((loadLwnbdSvr(&start) == 0) == (fail == 0));
            assert(loads == 1 && resets == start && start == (fail != 1));
            assert(blocked == start && disconnected == start);
            if (!fail) {
                assert(loaded && power);
                shutdownLwnbdNetwork();
            }
            assert(power == (warm && fail == 1) && loaded == power);
        }
    }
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
print("NBD cold/warm start, ownership, failures and Ember cleanup passed")
