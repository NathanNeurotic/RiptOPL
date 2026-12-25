"""The two kernel patches of a game start find their places, also in a kernel that another loader has patched before.

Runs the real functions on a small copy of the kernel, at the addresses it has on the console.
"""

from pathlib import Path
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]
system = (ROOT / "src/platform/system.cpp").read_text(encoding="utf-8")


def function(signature):
    start = system.index(signature)
    return system[start:system.index("\n}", start) + 2]


program = r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
typedef uint16_t u16;
typedef uint32_t u32;

@FUNCTIONS@

static u32 *const kernel = (u32 *)(uintptr_t)0x80000000;
static u32 *const decoy = kernel + 0xb000 / 4, *const clear = kernel + 0xda58 / 4, *const copy = kernel + 0x5754 / 4;

// a0 = address, jal, as the console's kernel does it
static void call(u32 *at, u32 address)
{
    at[0] = 0x3c040000 | address >> 16;
    at[1] = 0x0c0038e8;
    at[2] = 0x34840000 | (address & 0xffff);
}

static void clearsFrom(u32 before, bool found)
{
    call(decoy, 0x80015580); // the same three instructions with an address of the kernel's own
    call(clear, before);
    assert(initInitializeUserMemory((void *)(uintptr_t)0xb1240) == (found ? clear : NULL));
    assert(clear[0] == (found ? 0x3c04000b : 0x3c040000 | before >> 16) && clear[1] == 0x0c0038e8);
    assert(clear[2] == (0x34840000 | (found ? 0x1240 : before & 0xffff)));
    assert(decoy[0] == 0x3c048001 && decoy[2] == 0x34845580);
}

int main()
{
    assert(mmap(kernel, 0x80000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == kernel);

    clearsFrom(0x82000, true);     // the console's own
    clearsFrom(0xb5580, true);     // left behind by Neutrino's loader
    clearsFrom(0x80082000, false); // no address a loader would use

    const u32 eeload[] = {0x8fa30010, 0x0240302d, 0x8fa50014, 0x8c67000c, 0x18e00009};
    assert(initLoadExecPS2((void *)(uintptr_t)0x841f8) == NULL);
    memcpy(copy, eeload, sizeof(eeload));
    assert(initLoadExecPS2((void *)(uintptr_t)0x841f8) == copy);
    assert(copy[1] == 0x3c120008 && copy[2] == 0x365241f8 && copy[3] == 0x24070000 && copy[4] == eeload[4]);
}
'''.replace("@FUNCTIONS@", "\n".join(
    function(name) for name in ("static void *initLoadExecPS2(", "static void *initInitializeUserMemory(")))

with tempfile.TemporaryDirectory() as directory:
    source = Path(directory) / "kernel.cpp"
    executable = Path(directory) / "kernel"
    source.write_text(program, encoding="utf-8")
    subprocess.run(["g++", "-std=c++17", "-fpermissive", "-w", str(source), "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True)

print("ok: both kernel patches find their places")
