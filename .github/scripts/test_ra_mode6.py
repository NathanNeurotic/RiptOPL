"""Compile the production snapshot-only interrupt lifecycle, including retry."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
pad = (ROOT / "ee_core/src/padhook.c").read_text(encoding="utf-8")
start = pad.index("#ifdef RETROACHIEVEMENTS\n/* Compatibility Mode 6")
handlers = pad[start:pad.index("// Hook function for libpad", start)]
assert "#ifdef RETROACHIEVEMENTS\nstatic int RA_Intc_ID = -1;\n#endif" in pad
program = r'''
#include <assert.h>
#include <stdio.h>
#define kINTC_VBLANK_END 3
#ifdef RETROACHIEVEMENTS
static int RA_Intc_ID = -1;
static int IGR_Thread_ID = -1;
#define IGR_COMBO_START_SELECT 0xF6
static struct { volatile unsigned char combo_type; } Pad_Data;
static int registrations, enabled, frames, exits, fail;
static int (*callback)(int);
static int AddIntcHandler(int cause, int (*fn)(int), int next) {
    assert(cause == kINTC_VBLANK_END && next == 0);
    registrations++;
    if (fail) return -1;
    callback = fn; return 7;
}
static void EnableIntc(int cause) { assert(cause == kINTC_VBLANK_END); enabled++; }
static void RA_OnVblank(void) { frames++; }
static void ExitHandler(void) { exits++; }
#endif
@HANDLERS@
int main(void) {
#ifdef RETROACHIEVEMENTS
    fail = 1; Install_RA_Vblank();
    assert(registrations == 1 && !enabled && RA_Intc_ID == -1 && !callback);
    fail = 0; Install_RA_Vblank(); Install_RA_Vblank();
    assert(registrations == 2 && enabled == 1 && RA_Intc_ID == 7);
    assert(callback(3) == 0 && frames == 1 && exits == 1);
    IGR_RequestReset();
    assert(Pad_Data.combo_type == 0); /* the PC's reset cannot arm an absent IGR worker */
#endif
    puts("PASS: Mode 6 snapshot handler is RA-only, retryable and idempotent; no client reset without IGR");
}
'''.replace("@HANDLERS@", handlers)
with tempfile.TemporaryDirectory() as directory:
    src = Path(directory) / "mode6.c"
    exe = Path(directory) / "mode6"
    src.write_text(program, encoding="utf-8")
    for defines in ([], ["-DRETROACHIEVEMENTS"]):
        subprocess.run(["gcc", "-std=c99", "-Wall", "-Wextra", "-Werror",
                        *defines, str(src), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True, timeout=10)

# The regular IGR handler also runs in untracked games. Compile the production callback
# and prove it does no per-frame work in an untracked game, and keeps running in a tracked one.
ra = (ROOT / "ee_core/src/ra.c").read_text(encoding="utf-8")
start = ra.index("static int ra_patch_holds(")
patch_helpers = ra[start:ra.index("unsigned int RA_EventSessionToken(void)", start)]

def c_function(signature):
    begin = ra.index(signature)
    brace = ra.index("{", begin)
    depth = 0
    for end in range(brace, len(ra)):
        if ra[end] == "{":
            depth += 1
        elif ra[end] == "}":
            depth -= 1
            if depth == 0:
                return ra[begin:end + 1]
    raise AssertionError(signature)

callback = (patch_helpers + "\n" +
            c_function("static void RA_OnVblankInner(void)") + "\n" +
            c_function("void RA_OnVblank(void)"))
program = r'''
#include <assert.h>
#include <stdio.h>
#include "modules/network/common/ra_patch.h"
typedef unsigned int u32;
typedef unsigned char u8;
#define RA_START_DELAY 600
#define RA_PROBE 0
static void *ra_snap_buf;
static unsigned int ra_snap_iop, ra_frames, ra_snap_every = 1, ra_last_vblank_ticks, ra_frame_ticks;
static int ticks, overlays, sends;
static const struct ra_patch *ra_patches;
static unsigned int ra_patch_count, ra_patch_writes;
static int ra_patch_first_done, dflushes, iflushes;
static volatile unsigned int ra_vblank_active;
static void ra_event_ack_service(void) { }
static unsigned char ram[16];
#define UNCACHED_SEG(address) (ram + ((address) - 0x00100000u))
#define WRITEBACK_DCACHE 0
#define INVALIDATE_ICACHE 1
static void iFlushCache(int operation) {
    if (operation == WRITEBACK_DCACHE)
        dflushes++;
    else
        iflushes++;
}
static u32 ra_ticks(void) { ticks++; return (u32)(ticks * 100); }
static void RA_OverlayOnVblank(unsigned int frame) { assert(frame == ra_frames); overlays++; }
static void ra_snap_send(void) { sends++; }
''' + callback + r'''
int main(void)
{
    RA_OnVblank();
    assert(!ticks && !overlays && !ra_frames && !sends);
    ra_snap_iop = 1; /* a sender without a watch area is still an untracked game */
    RA_OnVblank();
    assert(!ticks && !overlays && !ra_frames && !sends);
    /* Tracked game while its sender is away (the game resets the IOP): the frame
       counter and the notice keep running, as they did before the gate existed. */
    ra_snap_iop = 0;
    ra_snap_buf = (void *)1;
    RA_OnVblank();
    assert(ticks == 1 && overlays == 1 && ra_frames == 1 && !sends);
    ra_snap_iop = 1;
    RA_OnVblank();
    assert(ticks == 2 && overlays == 2 && ra_frames == 2 && !sends);
    ra_frames = RA_START_DELAY;
    RA_OnVblank();
    assert(ticks == 3 && overlays == 3 && ra_frames == RA_START_DELAY + 1 && sends == 1);
    static const struct ra_patch patches[] = {
        {0x08100000, 0x77}, // byte, first frame
        {0x30100001, 0x00010001}, // next EXT write only when byte == 1
        {0x24100004, 0x12345678},
        {0x10100008, 0x4455},
    };
    ra_patches = patches;
    ra_patch_count = sizeof(patches) / sizeof(*patches);
    RA_OnVblank();
    assert(ram[0] == 0x77 && ram[4] == 0 && ram[8] == 0x55 && ram[9] == 0x44 && dflushes == 1 && iflushes == 1);
    assert(sends == 2 && ra_patch_writes == 2);
    ram[0] = 0;
    ram[1] = 1;
    RA_OnVblank();
    assert(ram[0] == 0 && ram[4] == 0x78 && ram[7] == 0x12 && dflushes == 2 && iflushes == 2);
    assert(sends == 3 && ra_patch_writes == 3);
    RA_OnVblank();
    /* Nothing to change: the dirty lines are written back, the ICache stays. */
    assert(dflushes == 3 && iflushes == 2 && sends == 4 && overlays == 6 && ticks == 6);
    ra_snap_buf = NULL;
    ram[4] = 0;
    RA_OnVblank();
    assert(ram[4] == 0x78 && dflushes == 4 && iflushes == 3 && sends == 4 && overlays == 6 && ticks == 6);
    puts("PASS: RAX1 keeps sending achievement samples when tracked and works without telemetry");
    puts("PASS: RA VBLANK polling is inactive in an untracked game and keeps running through a tracked game's IOP reset");
}
'''
with tempfile.TemporaryDirectory() as directory:
    src = Path(directory) / "ra_tick.c"
    exe = Path(directory) / "ra_tick"
    src.write_text(program, encoding="utf-8")
    subprocess.run(["gcc", "-std=c99", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT), str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=10)
