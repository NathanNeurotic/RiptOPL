"""Execute the IGR install and IOP reset hook with an unresolved worker stack.

Normal launches resolve the stack before these hooks. If EECoreConfig_t.igrStack is still NULL ee_core must
start no IGR worker and add no IGR VBLANK handler, the PC's reset must not arm a worker that is not there, and a
tracked game must still get its RetroAchievements snapshot tick, exactly once. With a stack the worker's own
handler ticks, so the RA-only handler is never added beside it.
"""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
pad = (ROOT / "ee_core/src/padhook.c").read_text(encoding="utf-8")
hooks = (ROOT / "ee_core/src/syshook.c").read_text(encoding="utf-8")


def function(source, signature):
    start = source.index(signature)
    return source[start:source.index("\n}", start) + 2]


ra_start = pad.index("#ifdef RETROACHIEVEMENTS\n/* Compatibility Mode 6")
ra_handlers = pad[ra_start:pad.index("// Hook function for libpad", ra_start)]

program = r'''
#include <assert.h>
#include <stdio.h>
typedef unsigned char u8;
typedef unsigned int u32;
typedef int s32;
#define kINTC_VBLANK_END 3
#define IGR_COMBO_START_SELECT 0xF6
#define COMPAT_MODE_6 0x20
#define PADOPEN_HOOK 0
#define DPRINTF(...) ((void)0)
static u8 IGR_Stack[4096] __attribute__((aligned(16)));
#define EECORE_IGR_STACK_BYTES sizeof(IGR_Stack)
struct cfg { void *igrStack; };
static struct cfg g_ee_core_config;
#define USE_LOCAL_EECORE_CONFIG struct cfg *config = &g_ee_core_config;
typedef struct { void *gp_reg; void (*func)(void *); void *stack;
 unsigned stack_size; int initial_priority; unsigned attr, option; int current_priority; } ee_thread_t;
typedef struct { void *src; } SifDmaTransfer_t;
struct _iop_reset_pkt { int arglen; char arg[80]; };
static struct { u8 *pad_buf; int vb_count; volatile u8 combo_type; u8 prev_frame; } Pad_Data;
static struct { int press, vb_count, latched; } Power_Button;
static int IGR_Thread_ID = -1, IGR_Intc_ID = -1;
#ifdef RETROACHIEVEMENTS
static int RA_Intc_ID = -1;
#endif
static int _gp, g_compat_mask, padOpen_hooked, disable_padOpen_hook;
static unsigned int ra_snap_iop;
static int creates, starts, deletes, igr_handlers, ra_handlers, enables, frames, exits;
static int (*ra_callback)(int);
static void IGR_Thread(void *p) { (void)p; }
static int IGR_Intc_Handler(int cause) { (void)cause; return 0; }
static int CreateThread(ee_thread_t *t) {
 assert(t->func == IGR_Thread && t->stack == IGR_Stack && t->stack_size == sizeof(IGR_Stack));
 creates++; return 5;
}
static int StartThread(int id, void *p) { assert(id == 5 && !p); starts++; return 0; }
static int DeleteThread(int id) { (void)id; deletes++; return 0; }
static int AddIntcHandler(int cause, int (*fn)(int), int next) {
 assert(cause == kINTC_VBLANK_END && fn && !next);
 if (fn == IGR_Intc_Handler) { igr_handlers++; return 7; }
 ra_handlers++; ra_callback = fn; return 8;
}
static void EnableIntc(int cause) { assert(cause == kINTC_VBLANK_END); enables++; }
#ifdef RETROACHIEVEMENTS
static int patched;
static int RA_PatchesActive(void) { return patched; }
static void RA_OnVblank(void) { frames++; }
static void ExitHandler(void) { exits++; }
#endif
static void Invalidate_PadBuffer(void) { Pad_Data.pad_buf = NULL; }
static int Install_PadOpen_Hook(int a, int b, int mode) { (void)a; (void)b; (void)mode; return 1; }
/* A tracked game's reset leaves the IOP snapshot buffer; an untracked one leaves none. */
static int tracked;
#define RA_MARK_STEP(step) ((void)0)
static int New_Reset_Iop(const char *arg, int len) { (void)arg; (void)len; ra_snap_iop = tracked ? 0x1000 : 0; return 1; }
@HANDLERS@
@INSTALL@
#ifdef RETROACHIEVEMENTS
@RA_START@
#endif
@DMA@
static void prepare(void *stack, int compat, int is_tracked) {
 g_ee_core_config.igrStack = stack; g_compat_mask = compat; tracked = is_tracked;
 IGR_Thread_ID = IGR_Intc_ID = -1; padOpen_hooked = 0; Pad_Data.combo_type = 0;
#ifdef RETROACHIEVEMENTS
 RA_Intc_ID = -1;
 patched = 0;
#endif
 creates = starts = deletes = igr_handlers = ra_handlers = enables = frames = exits = 0; ra_callback = 0;
}
int main(void) {
 struct _iop_reset_pkt packet = {0, ""};
 SifDmaTransfer_t dma = {&packet};

 /* No stack: no worker and no IGR VBLANK handler, on the first install and on every later pad reopen. */
 prepare(NULL, 0, 1);
 Install_IGR(); Install_IGR();
 assert(IGR_Thread_ID < 0 && IGR_Intc_ID < 0 && !creates && !starts && !igr_handlers && !enables);
#ifdef RETROACHIEVEMENTS
 IGR_RequestReset();
 assert(Pad_Data.combo_type == 0); /* the PC's reset cannot arm a worker that is not there */
#endif

 /* No stack, tracked game, IOP resets: the RA-only tick starts once, and only it. */
 prepare(NULL, 0, 1);
 assert(New_SifSetDma(&dma, 1) == 1 && New_SifSetDma(&dma, 1) == 1);
 assert(!creates && !igr_handlers && IGR_Thread_ID < 0);
#ifdef RETROACHIEVEMENTS
 assert(ra_handlers == 1 && enables == 1 && ra_callback);
 assert(ra_callback(kINTC_VBLANK_END) == 0 && frames == 1 && exits == 1);
#else
 assert(!ra_handlers && !enables);
#endif

 /* No stack, untracked game: no handler at all. */
 prepare(NULL, 0, 0);
 assert(New_SifSetDma(&dma, 1) == 1);
 assert(!creates && !igr_handlers && !ra_handlers && !enables);

#ifdef RETROACHIEVEMENTS
 /* A patch-only launch still needs the tick when no IGR worker is available. */
 prepare(NULL, 0, 0);
 patched = 1;
 assert(New_SifSetDma(&dma, 1) == 1 && New_SifSetDma(&dma, 1) == 1);
 assert(!ra_snap_iop && !igr_handlers && ra_handlers == 1 && enables == 1);
#endif

 /* With a stack: the worker and its handler, which ticks RA itself, so no RA-only handler beside it. */
 prepare(IGR_Stack, 0, 1);
 assert(New_SifSetDma(&dma, 1) == 1 && New_SifSetDma(&dma, 1) == 1);
 assert(creates == 1 && starts == 1 && igr_handlers == 1 && enables == 1 && !ra_handlers);

 /* Mode 6 keeps its RA-only tick whatever the stack. */
 prepare(IGR_Stack, COMPAT_MODE_6, 1);
 assert(New_SifSetDma(&dma, 1) == 1);
 assert(!creates && !igr_handlers);
#ifdef RETROACHIEVEMENTS
 assert(ra_handlers == 1);
#else
 assert(!ra_handlers);
#endif
 puts("PASS: no IGR stack: no worker, no IGR VBLANK handler, no PC reset, and RA still ticks once");
 return 0;
}
'''
program = program.replace("@HANDLERS@", ra_handlers)
program = program.replace("@INSTALL@", function(pad, "void Install_IGR("))
program = program.replace("@RA_START@", function(hooks, "static void StartStandaloneRaVblank("))
program = program.replace("@DMA@", function(hooks, "u32 New_SifSetDma("))

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory)
    source = path / "test.c"
    source.write_text(program, encoding="utf-8")
    for defines in ([], ["-DRETROACHIEVEMENTS"]):
        exe = path / "test"
        subprocess.run(["gcc", "-std=gnu99", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", "-fsanitize=address,undefined",
                        *defines, str(source), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True, timeout=10)
