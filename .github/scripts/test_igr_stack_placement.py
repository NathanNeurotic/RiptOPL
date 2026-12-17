"""Check per-launch IGR stack placement and the EE core's fallback."""

from pathlib import Path
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]
system = (ROOT / "src/platform/system.cpp").read_text(encoding="utf-8")
core = (ROOT / "ee_core/src/main.c").read_text(encoding="utf-8")
crt0 = (ROOT / "ee_core/src/crt0.S").read_text(encoding="utf-8")


def function(source, signature):
    start = source.index(signature)
    return source[start:source.index("\n}", start) + 2]


launch = system[system.index("void sysLaunchLoaderElf("):]
order = (
    "host::launch().raWorkBytes(",
    "host::launch().igrCheatsPlace(at, room)",
    "host::launch().igrRaHunt(",
    "igrOvlPlaced = sysPlaceIgrOverlay();",
    "igrStackLimit = IGROVL_BASE;",
    "sysReserveIgrStack(ModuleStorage, ModuleStorageSize, igrStackLimit, compatflags)",
    "ModuleStorageSize = IGROVL_BASE + IGROVL_SIZE",
    "ModuleStorageEnd =",
    "config->igrStack = igrStack;",
)
locations = [launch.index(token) for token in order]
assert locations == sorted(locations)
setup = crt0[crt0.index("setupthread:"):crt0.index("ctors:")]
assert setup.index("jal  IGR_SetupStack") < setup.index("syscall")
assert "subu $6, $sp, $5" in setup

program = r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>

#define COMPAT_MODE_6 0x20
#define OPL_MOD_STORAGE 0x97000
#define EECORE_IGR_STACK_BYTES 0x1000
struct { unsigned int _CompatMask; void *igrStack; } g_cfg;
#define USE_LOCAL_EECORE_CONFIG auto *config = &g_cfg
static unsigned char _stack[EECORE_IGR_STACK_BYTES];
static unsigned char _igr_fallback_end[0xc00];

@RESERVE@
@SETUP@

static void checkPlacement(unsigned int base, unsigned int end, unsigned int limit,
                           unsigned int mode, bool fits)
{
    unsigned int size = end - base;
    void *placed = sysReserveIgrStack((void *)(uintptr_t)base, size, limit, mode);
    assert(placed == (fits ? (void *)(uintptr_t)end : NULL));
    assert(size == end - base + (fits ? EECORE_IGR_STACK_BYTES : 0));

    g_cfg._CompatMask = mode;
    g_cfg.igrStack = placed;
    const bool fallback = !fits && !(mode & COMPAT_MODE_6);
    void *mainStack = fallback ? _igr_fallback_end : _stack;
    void *workerStack = fallback ? _stack : placed;
    assert(IGR_SetupStack() == mainStack && g_cfg.igrStack == workerStack);
    // LoadExecPS2 enters crt0 again with the resolved pointer.
    assert(IGR_SetupStack() == mainStack && g_cfg.igrStack == workerStack);
}

int main()
{
    checkPlacement(OPL_MOD_STORAGE, 0xcf000, 0xd0000, 0, true);
    checkPlacement(OPL_MOD_STORAGE, 0xcf040, 0xd0000, 0, false);
    checkPlacement(OPL_MOD_STORAGE, 0xd0040, 0xd0000, 0, false);
    checkPlacement(OPL_MOD_STORAGE, 0xcb000, 0xcc000, 0, true);
    checkPlacement(OPL_MOD_STORAGE, 0xcb040, 0xcc000, 0, false);
    checkPlacement(0x01fc7000, 0x01fd0000, 0x01fe8000, 0, false);
    checkPlacement(OPL_MOD_STORAGE, 0xc0000, 0xd0000, COMPAT_MODE_6, false);
}
'''.replace("@RESERVE@", function(system, "static void *sysReserveIgrStack(")).replace(
    "@SETUP@", function(core, "void *IGR_SetupStack(")
)

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory)
    source = path / "stack.cpp"
    executable = path / "stack.exe"
    source.write_text(program, encoding="utf-8")
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    str(source), "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True, timeout=10)
print("PASS: IGR stack placement preserves launch data and resolves the fallback once per launch")
