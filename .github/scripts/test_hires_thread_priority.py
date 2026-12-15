"""Leaving a multi-pass (hires) video mode gives the thread that entered it its priority back.

gsKit_hires_init_screen ends with a HACK: ChangeThreadPriority(GetThreadId(), 2), so its caller sits right under the
priority-1 DMA thread it starts. gsKit_hires_deinit_global never undoes that. Renderer::setMode is the caller, and the
GUI thread runs at 31 (opl.cpp main), so one visit to a 704-wide, 720p or 1080i mode used to leave the GUI thread at 2
until reboot, above the background-music threads (30/31) it normally yields to, in every mode chosen after it.

This compiles the real Renderer::setMode and Renderer::end (src/gfx/renderman.cpp) on the host against a scripted
gsKit/kernel that bumps the caller exactly as gsHires.c does, and checks:

- a hires -> single-pass switch puts the GUI thread back at 31;
- hires -> hires -> single-pass and repeated back-and-forth trips always end at 31;
- off-thread applyConfig returns the boost to the GUI thread without starving it behind a download;
- a missed graphics interrupt is recovered without simulating a completed frame or disturbing VSINT;
- a failed ReferThreadStatus leaves the priority alone rather than writing a garbage one;
- single-pass modes never touch thread priorities.
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
src = (root / 'src/gfx/renderman.cpp').read_text(encoding='utf-8').replace('\r\n', '\n')


def function_text(source, signature):
    start = source.index(signature)
    brace = source.index('{', start)
    depth = 0
    for i in range(brace, len(source)):
        if source[i] == '{':
            depth += 1
        elif source[i] == '}':
            depth -= 1
            if depth == 0:
                return source[start:i + 1]
    raise SystemExit(f'unterminated {signature}')


table = src[src.index('static struct rm_mode rm_mode_table'):]
table = table[:table.index('};') + 2]
set_mode = function_text(src, 'int Renderer::setMode(int force)')
end = function_text(src, 'void Renderer::end(void)')

program = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
typedef unsigned long long u64;
enum { GS_MODE_PAL = 3, GS_MODE_NTSC = 2, GS_MODE_DTV_480P = 0x50, GS_MODE_DTV_576P = 0x53, GS_MODE_VGA_640_60 = 0x1a,
       GS_MODE_DTV_720P = 0x52, GS_MODE_DTV_1080I = 0x51 };
enum { GS_INTERLACED = 1, GS_NONINTERLACED = 0, GS_FIELD = 0, GS_FRAME = 1 };
enum { GS_PSM_CT24 = 1, GS_PSM_CT16S = 10, GS_PSMZ_16S = 0x3a, GS_SETTING_OFF = 0, GS_SETTING_ON = 1, GS_ONESHOT = 1,
       GS_ZTEST_OFF = 1, GS_CMODE_CLAMP = 1 };
enum rm_aratio { RM_ARATIO_4_3 = 0, RM_ARATIO_16_9 = 1 };
#define LOG(...) ((void)0)
struct test_t { int ATST, AREF, AFAIL; };
struct GSGLOBAL { int Mode, Width, Height, Interlace, Field, PSM, PSMZ, ZBuffering, PrimAlphaEnable, DoubleBuffering,
                  Dithering, OffsetX, OffsetY, ActiveBuffer; test_t *Test; test_t testStore; };
static GSGLOBAL globalStore, *gsGlobal;
static u64 gColBlack, gDefaultAlpha;
static int gVMode, gXOff, gYOff, gOverscan, gWideScreen;
constexpr int NUM_RM_VMODES = 20;
constexpr int RM_VMODE_AUTO = 0;
struct rm_mode { char mode; char hsync; short int width, height, passes, VCK, interlace, field, aratio, PAR1, PAR2, safeW, safeH, lineBlend; };
@TABLE@

// The scripted kernel: thread 1 is the GUI thread (31, as main sets it), thread 2 the IO worker (40).
static int priority[8] = {0, 31, 40};
static int current = 1, referFails = 0, priorityWrites = 0;
struct ee_thread_status_t { int current_priority; };
static int GetThreadId() { return current; }
static int ReferThreadStatus(int id, ee_thread_status_t *s) { if (referFails) return -1; s->current_priority = priority[id]; return id; } // the EE returns the thread id, not 0
static void ChangeThreadPriority(int id, int p) { priority[id] = p; priorityWrites++; }

static int hiresActive = 0;
using u32 = unsigned int;
enum { INTC_GS, INTC_VBLANK_S };
static int disabled, failInterrupt = -1, enables, writesIMR, maskedAll, risingEdges;
static int (*handlers[2])(int);
static u64 imr = 0xfb00;
struct Csr {
    u64 flags = 0;
    operator u64() const { return flags; }
    void operator=(u64 bits) { flags &= ~bits; }
} csr;
#define GS_CSR (&csr)
static bool gsIrqLine(u64 csrVal, u64 imrVal) {
    return ((csrVal & 0x1Fu) & ~((imrVal >> 8) & 0x1Fu)) != 0;
}
static int DIntr() { int on = !disabled; disabled = 1; return on; }
static void EIntr() { disabled = 0; }
static void ExitHandler() {}
static u64 iGsGetIMR() { return imr; }
static void iGsPutIMR(u64 value) {
    const bool before = gsIrqLine(csr.flags, imr);
    imr = value;
    const bool after = gsIrqLine(csr.flags, imr);
    if ((value & 0x1f00u) == 0x1f00u) ++maskedAll;
    if (!before && after) ++risingEdges;
    ++writesIMR;
}
static void iEnableIntc(int n) { assert(n == INTC_GS); ++enables; }
static u32 intcMask;
#define RM_INTC_MASK intcMask
static void EnableIntc(int n) { assert(n == INTC_VBLANK_S && handlers[n]); intcMask |= 1u << n; }
static void DisableIntc(int n) { assert(n == INTC_VBLANK_S && !handlers[n]); intcMask &= ~(1u << n); }
static int AddIntcHandler(int n, int (*fn)(int), int order) {
    assert(disabled && hiresActive && !handlers[n] && order == (n == INTC_GS ? -1 : 0));
    if (failInterrupt == n) return -1;
    handlers[n] = fn;
    return n + 4;
}
static void RemoveIntcHandler(int n, int id) {
    assert(disabled && hiresActive && handlers[n] && id == n + 4);
    handlers[n] = nullptr;
}
@GUARD@
static GSGLOBAL *gsKit_init_global() { memset(&globalStore, 0, sizeof(globalStore)); globalStore.Test = &globalStore.testStore; return &globalStore; }
static GSGLOBAL *gsKit_hires_init_global() { return gsKit_init_global(); }
static void gsKit_TexManager_setQueueLatency(int) {}
static void gsKit_TexManager_flush() {}
static void gsKit_deinit_global(GSGLOBAL *) {}
static void gsKit_hires_deinit_global(GSGLOBAL *) { assert(hiresActive && !handlers[0] && !handlers[1]); hiresActive = 0; } // never restores (gsHires.c)
static void gsKit_hires_init_screen(GSGLOBAL *, int) { hiresActive = 1; ChangeThreadPriority(GetThreadId(), 2); } // the HACK
static void gsKit_init_screen(GSGLOBAL *) {}
static void gsKit_mode_switch(GSGLOBAL *, int) {}
static void gsKit_set_test(GSGLOBAL *, int) {}
static void gsKit_set_primalpha(GSGLOBAL *, u64, int) {}
static void gsKit_set_clamp(GSGLOBAL *, int) {}
static void gsKit_hires_sync(GSGLOBAL *) {}
static void gsKit_hires_flip(GSGLOBAL *) {}
static void gsKit_clear(GSGLOBAL *, u64) {}
static void gsKit_setactive(GSGLOBAL *) {}
static void gsKit_sync_flip(GSGLOBAL *) {}
static int gsKit_add_vsync_handler(int (*)(int)) { return 7; }
static void gsKit_remove_vsync_handler(int) {}
static int rmOnVSync(int) { return 0; }

struct Renderer {
    short int vmode_ = -1;
    unsigned char hires_ = 0;
    int vsyncId_ = -1;
    int renderThread_ = -1;
    int hiresThread_ = -1;
    int hiresPriority_ = -1;
    int setMode(int force);
    void end(void);
    void setDisplayOffset(int, int) {}
    void setOverscan(int) {}
    void setAspectRatio(enum rm_aratio) {}
    int wideDisplay() const { return 0; }
};
@SETMODE@
@END@

static Renderer r;
static void to(int mode) { gVMode = mode; r.setMode(0); }

int main()
{
    // Rows 6..11 are the multi-pass ones (704x576i, 704x480i, 704x480p, 704x576p, 720p, 1080i).
    for (int hires = 6; hires <= 11; hires++) {
        to(2);
        to(hires);
        assert(priority[1] == 2);  // the bump gsKit relies on while the mode is up
        to(2);
        assert(priority[1] == 31); // and gone once it is left
    }

    // hires -> hires -> single-pass, and a dozen trips, still end at 31
    to(10); to(11); assert(priority[1] == 2); to(3); assert(priority[1] == 31);
    for (int i = 0; i < 12; i++) { to(6 + i % 6); to(i % 2 ? 14 : 15); }
    assert(priority[1] == 31);

    // Entered on the IO worker, left on the GUI thread: the WORKER gets its 40 back and the GUI thread is untouched.
    current = 2; to(11); assert(priority[2] == 2);
    current = 1; to(2); assert(priority[2] == 40 && priority[1] == 31);

    // Saved HIRES mode applied from IO: the GUI, not the downloader, runs at 2.
    r.renderThread_ = 1;
    current = 2; to(11); assert(priority[2] == 40 && priority[1] == 2 && !disabled);
    current = 1;
    assert(handlers[0] && handlers[1]);
    const u64 initialMask = imr;
    for (int i = 0; i < 10; ++i) { handlers[0](0); handlers[1](1); }
    assert(!writesIMR && !enables);
    csr.flags = 4;
    handlers[0](0);
    assert(imr == initialMask && writesIMR == 2 && maskedAll == 1 && risingEdges == 1 && csr.flags == 4);

    // Regression: when VSINT is unmasked and latched high alongside HSINT, masking HSMSK alone
    // leaves the 5-bit GS OR-line high (1 -> 1) and produces no rising edge. Masking all five
    // bits (0xFF00) drops the OR-line to 0 first so restoring IMR generates a 0 -> 1 edge.
    imr = 0xf300; // HSMSK (bit 10) and VSMSK (bit 11) both unmasked
    csr.flags = 4 | 8;
    risingEdges = 0; maskedAll = 0; writesIMR = 0;
    handlers[0](0);
    assert(imr == 0xf300 && writesIMR == 2 && maskedAll == 1 && risingEdges == 1 && csr.flags == (4 | 8));

    handlers[1](1); // last active field
    csr.flags = 2 | 4 | 8;
    risingEdges = 0; maskedAll = 0; writesIMR = 0; enables = 0;
    handlers[1](1); // one quiet field must not trigger recovery
    assert(!enables && writesIMR == 0);
    handlers[1](1); // second missed field masks all (0xFF00), clears HSINT, keeps VSINT for gsKit
    assert(enables == 1 && writesIMR == 2 && maskedAll == 1 && risingEdges == 1 && imr == 0xf300 && csr.flags == (2 | 8));
    handlers[1](1); // third quiet field waits before escalation
    assert(enables == 1 && writesIMR == 2);
    handlers[1](1); // fourth quiet field escalates and clears VSINT too so a stuck VSINT cannot wedge INTC_GS
    assert(enables == 2 && writesIMR == 4 && maskedAll == 2 && imr == 0xf300 && csr.flags == 2);
    handlers[0](0); handlers[1](1);
    assert(enables == 2 && writesIMR == 4);
    imr = initialMask;
    to(2);
    assert(priority[2] == 40 && priority[1] == 31 && !handlers[0] && !handlers[1]);
    for (int n = 0; n < 2; ++n) {
        failInterrupt = n;
        to(10);
        assert(!handlers[1]); // no watchdog without a counter
        to(2);
        assert(!handlers[0] && !handlers[1] && !disabled);
    }
    failInterrupt = -1;

    // The guard hands VBLANK_S back as it found it: off stays off (1.0.7 left HIRES that way), on stays on.
    intcMask = 0; to(11); assert(intcMask & (1u << INTC_VBLANK_S)); to(2); assert(!(intcMask & (1u << INTC_VBLANK_S)));
    intcMask = 1u << INTC_VBLANK_S; to(11); to(2); assert(intcMask & (1u << INTC_VBLANK_S));

    // ReferThreadStatus failing: no garbage priority written on the way out.
    referFails = 1; to(11); int writes = priorityWrites; to(2); assert(priorityWrites == writes); referFails = 0;
    priority[1] = 31;

    // single-pass modes never touch priorities
    writes = priorityWrites;
    for (int m = 0; m < NUM_RM_VMODES; m++) if (rm_mode_table[m].passes == 1) to(m);
    assert(priorityWrites == writes);

    puts("hires thread priority: ok");
    return 0;
}
'''
guard = src[src.index('static int hiresGsRearmId'):src.index('static Renderer gRenderer;')]
program = program.replace('@GUARD@', guard).replace('@TABLE@', table).replace('@SETMODE@', set_mode).replace('@END@', end)

with tempfile.TemporaryDirectory() as tmp:
    c = Path(tmp) / 'hires_priority.cpp'
    exe = Path(tmp) / 'hires_priority'
    c.write_text(program, encoding='utf-8')
    built = subprocess.run(['g++', '-std=gnu++17', '-Wall', '-Wno-unused-function', '-Wno-narrowing', str(c), '-o', str(exe)],
                           capture_output=True, text=True)
    if built.returncode != 0:
        print(built.stderr)
        sys.exit('FAIL: could not build the setMode/end harness')
    ran = subprocess.run([str(exe)], capture_output=True, text=True)
    print(ran.stdout, end='')
    if ran.returncode != 0:
        print(ran.stderr)
        sys.exit('FAIL: a video mode switch left a thread at the wrong priority')
