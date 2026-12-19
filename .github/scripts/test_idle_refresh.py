"""Drive the menu's actual refresh hook with busy frames, queue rejection and hotplug."""
from pathlib import Path
import subprocess
import tempfile

source = (Path(__file__).resolve().parents[2] / 'src/app/opl.cpp').read_text()
start = source.index('void menuUpdateHook()\n{')
hook = source[start:source.index('\n}', start) + 2]
idle_start = source.index('static void menuIdleDeferredUpdate(')
idle = source[idle_start:source.index('\n}', idle_start) + 2]
fields = source[source.index('static unsigned int frameCounter;'):source.index('static unsigned int lastSeenBdmGeneration;')]
unit = r"""
#include <cassert>
#include <cstring>
#include <ctime>
constexpr int BDM_MODE = 0, BDM_MODE_LAST = 7, ETH_MODE = 8, UDPFS_MODE = 9, MODE_COUNT = 10;
constexpr int MENU_MIN_INACTIVE_FRAMES = 8, MENU_BG_RESCAN_MIN_INACTIVE_FRAMES = 60;
constexpr int MENU_GENERAL_UPDATE_DELAY = 60, MENU_BG_RESCAN_MIN_INTERVAL_TICKS = 2 * CLOCKS_PER_SEC;
constexpr int IO_OK = 0, IO_MENU_UPDATE_DEFFERED = 1, IO_IDLE_REFRESH = 2;
struct item_list_t { short mode; int enabled, updateDelay; } devices[MODE_COUNT];
struct Module { item_list_t *support; } list_support[MODE_COUNT];
int guiInactiveFrames = 100, gAutoRefresh = 1, queued[MODE_COUNT], reject = -1;
unsigned int lastSeenBdmGeneration, generation;
bool art, busy;
clock_t ticks = 3 * CLOCKS_PER_SEC;
#define clock() ticks
void udpfsShowPendingNotice() {}
bool ioHasPendingRequests() { return busy; }
bool cacheHasPendingArt() { return art; }
unsigned int bdmGetGeneration() { return generation; }
void cacheInvalidateFailMemo() {}
int indexAll, indexMass;
void artIndexInvalidate() { ++indexAll; }
void artIndexInvalidateDevice(const char *prefix) { assert(!strcmp(prefix, "mass")); ++indexMass; }
void bgmInvalidateDefault() {}
int resets, massResets, dirty;
unsigned forcedGeneration;
unsigned int bdmGetForcedGeneration() { return forcedGeneration; }
void vcdInvalidateGameIds() { ++resets; }
void vcdInvalidateBdmGameIds() { ++massResets; }
bool isMmceMode(int) { return false; }
void libViewMarkDirty(int) { ++dirty; }
bool bdmSlotEverConnected(int mode) { return mode == 0; }
bool reconciliation[MODE_COUNT];
bool bdmSlotReconciliationPending(int mode) { return mode >= BDM_MODE && mode <= BDM_MODE_LAST && reconciliation[mode]; }
int urgent[MODE_COUNT], executed[MODE_COUNT];
bool deferIdle;
short *waiting;
void menuDeferredUpdate(void *data) { ++executed[*static_cast<short *>(data)]; }
static void menuIdleDeferredUpdate(void *data);
int ioPutRequest(int type, short *mode) {
    if (*mode == reject) return -1;
    ++queued[*mode];
    if (type == IO_IDLE_REFRESH) {
        if (deferIdle) waiting = mode;
        else menuIdleDeferredUpdate(mode);
    } else {
        assert(type == IO_MENU_UPDATE_DEFFERED);
        ++urgent[*mode];
        menuDeferredUpdate(mode);
    }
    return IO_OK;
}
"""
unit += fields + idle + hook + r"""
int main() {
    resetRefreshFrames();
    for (short i = 0; i < MODE_COUNT; ++i) {
        devices[i] = {i, 1, i == UDPFS_MODE ? 300 : i == ETH_MODE ? -1 : 0};
        list_support[i].support = &devices[i];
    }
    for (int tick = 1; tick <= 8; ++tick) {
        int prior = 0;
        for (int i = 1; i <= 7; ++i) prior += queued[i];
        ticks += CLOCKS_PER_SEC;
        for (int f = 0; f < 60; ++f) {
            art = tick == 5 && f == 59;
            busy = tick == 6 && f == 0;
            reject = tick == 6 && f == 1 ? UDPFS_MODE : -1;
            menuUpdateHook();
            if (tick == 6 && f == 2) assert(queued[UDPFS_MODE] == 1);
        }
        int now = 0;
        for (int i = 1; i <= 7; ++i) now += queued[i];
        assert(now - prior <= 1);
    }
    for (int f = 0; f < 3; ++f) menuUpdateHook();
    for (int i = 1; i <= 7; ++i) assert(queued[i] == 1);
    assert(!queued[ETH_MODE] && queued[UDPFS_MODE] == 1);
    art = true;
    for (int f = 0; f < 300; ++f) menuUpdateHook();
    assert(queued[UDPFS_MODE] == 1 && queued[1] == 1);
    // Continuous tab changes must not hide a real event or start background work.
    guiInactiveFrames = 0;
    ++generation;
    busy = true;
    for (int f = 0; f < 60; ++f) menuUpdateHook();
    assert(lastSeenBdmGeneration != generation && queued[1] == 1);
    busy = false;
    for (int f = 0; f < 60; ++f) menuUpdateHook();
    for (int i = 1; i <= 7; ++i) assert(queued[i] == 2);
    assert(queued[UDPFS_MODE] == 1);
    art = false;
    guiInactiveFrames = 100;
    ticks += 3 * CLOCKS_PER_SEC;
    emptyProbeSlot = reject = 3;
    for (int f = 0; f < 60; ++f) menuUpdateHook();
    assert(emptyProbeSlot == 3 && queued[3] == 2);
    reject = -1;
    for (int f = 0; f < 60; ++f) menuUpdateHook();
    assert(emptyProbeSlot == 4 && queued[3] == 3);
    devices[4].enabled = 0;
    for (int f = 0; f < 60; ++f) menuUpdateHook();
    assert(emptyProbeSlot == 5);
    int prior = queued[UDPFS_MODE];
    gAutoRefresh = 0;
    guiInactiveFrames = 100;
    for (int f = 0; f < 600; ++f) menuUpdateHook();
    assert(queued[UDPFS_MODE] == prior);
    assert(massResets == 1 && !resets && !dirty);
    // A queue retry runs the probes again without forgetting IDs a second time.
    reject = 1; ++generation;
    for (int f = 0; f < 60; ++f) menuUpdateHook();
    assert(massResets == 2 && lastSeenBdmGeneration != generation);
    reject = -1;
    for (int f = 0; f < 60; ++f) menuUpdateHook();
    assert(massResets == 2 && lastSeenBdmGeneration == generation);
    // A device settings apply followed immediately by an attach still resets all sources.
    forcedGeneration = ++generation;
    ++generation;
    for (int f = 0; f < 60; ++f) menuUpdateHook();
    assert(resets == 1 && massResets == 2 && dirty == 2);
    // A hotplug drops only the BDM folder listings; only a settings apply drops every device's.
    assert(indexMass == 2 && indexAll == 1);
    // A periodic request accepted while idle must not run after art/input returns.
    short mode = 0;
    const int before = executed[mode];
    const auto stamp = lastBgRescan[mode];
    guiInactiveFrames = 0; menuIdleDeferredUpdate(&mode);
    guiInactiveFrames = 100; art = true; menuIdleDeferredUpdate(&mode);
    art = false; ++generation; menuIdleDeferredUpdate(&mode);
    assert(executed[mode] == before && lastBgRescan[mode] == stamp);
    // Genuine events remain urgent even with art busy; no skipped idle work consumes the event.
    art = true; guiInactiveFrames = 0;
    const int events = urgent[mode];
    for (int f = 0; f < 60; ++f) menuUpdateHook();
    assert(urgent[mode] == events + 1 && lastSeenBdmGeneration == generation);
    art = false; guiInactiveFrames = 100; ticks += CLOCKS_PER_SEC;
    menuIdleDeferredUpdate(&mode);
    assert(executed[mode] == before + 2 && lastBgRescan[mode] == ticks);
    // Already accepted reconciliation retries must run even if navigation/art resumes.
    const int priorReconcile = executed[mode];
    reconciliation[mode] = true;
    guiInactiveFrames = 0; art = true;
    menuIdleDeferredUpdate(&mode);
    assert(executed[mode] == priorReconcile + 1);
    // Once settled, ordinary polls remain discretionary; a new event still takes precedence.
    reconciliation[mode] = false;
    menuIdleDeferredUpdate(&mode); assert(executed[mode] == priorReconcile + 1);
    guiInactiveFrames = 100; art = false;
    // A queued automatic refresh must respect a subsequent settings change.
    short net = UDPFS_MODE;
    const int netBefore = executed[net];
    menuIdleDeferredUpdate(&net); assert(executed[net] == netBefore);
    gAutoRefresh = 1; menuIdleDeferredUpdate(&net);
    assert(executed[net] == netBefore + 1 && lastAutoRefresh[net] == frameCounter);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "refresh"
    subprocess.run(["g++", "-std=c++17", "-x", "c++", "-", "-o", exe], input=unit, text=True, check=True)
    subprocess.run([exe], check=True)
print("Idle refresh retries missed frames, rotates empty slots and honors hotplug")
