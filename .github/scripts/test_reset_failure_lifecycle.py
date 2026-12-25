"""Execute production reset callers with failed special-reset stages, standard/RA."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
manager = (ROOT / "ee_core/src/iopmgr.c").read_text(encoding="utf-8")
hooks = (ROOT / "ee_core/src/syshook.c").read_text(encoding="utf-8")
# The real syscall trampoline must preserve C's failure result. A C-only
# harness misses an unconditional success written in the MIPS return slot.
assembly = (ROOT / "ee_core/src/asm.S").read_text(encoding="utf-8")
trampoline = assembly[assembly.index("_SifSetDma:"):assembly.index(".end    _SifSetDma")]
after_call = trampoline[trampoline.index("jal     New_SifSetDma"):]
assert "jr      $ra\n    nop" in after_call
assert "$v0" not in after_call, "reset trampoline overwrites C return value"


def function(source, signature):
    start = source.index(signature)
    return source[start:source.index("\n}", start) + 2]


program = r'''
#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "ee_core/include/reset_arg_bounds.h"
typedef unsigned int u32;
typedef int s32;
typedef struct {void *src;} SifDmaTransfer_t;
#define RESET_ARG_MAX 79
typedef struct _iop_reset_pkt {int arglen; char arg[RESET_ARG_MAX + 1];} SifCmdResetData_t;
typedef struct {void *epc, *gp;} t_ExecData;
static struct {unsigned int ModStorageStart;} storage;
#define USE_LOCAL_EECORE_CONFIG __typeof__(storage) *config = &storage; (void)config
#define DPRINTF(...) ((void)0)
#define DBGCOL(...) ((void)0)
#define BGCOLND(...) ((void)0)
#define COMPAT_MODE_6 64
#define PADOPEN_HOOK 0
static int EnableDebug, iop_reboot_count, set_reg_disabled=1, set_reg_hook;
static int g_compat_mask, padOpen_hooked, disable_padOpen_hook;
static int special_calls, fail_stage, exits, loads, wipes, sleeps, ticks;
static int telemetry_ready, patches_active, elf_success, execs, ticks_at_exec;
static unsigned last_payload_length;
static char last_payload[RESET_ARG_MAX + 1];
static unsigned int ra_snap_iop;
#ifdef RETROACHIEVEMENTS
static int resetFailed, marks, mark_order[16], probes, no_room;
#define RA_MARK_STEP(step) (mark_order[marks++ & 15] = (step))
#include "modules/network/common/ra_snap.h"
static int IopHasRebootRoom(void) {probes++;return !no_room;}
#define FULL_EXITS 4 /* the full way drops LOADFILE before the reboot too */
#else
#define RA_MARK_STEP(step) ((void)0)
#define FULL_EXITS 3
#endif
#ifdef RETROACHIEVEMENTS
static int RA_PatchesActive(void) { return patches_active; }
#endif
static int igr_stack_bytes[4];
static struct {void *igrStack;} g_ee_core_config;
static int _end;
static void SifInitRpc(int n) {(void)n;}
static int base_resets;
static int Reset_Iop(const char *s,int n) {(void)s;(void)n;base_resets++;return 1;}
static int SifIopSync(void) {return 1;}
static void SifInitIopHeap(void) {}
static void LoadFileInit(void) {}
static void sbv_patch_enable_lmb(void) {}
static int ResetIopSpecial(const char *a,unsigned int n) {
 last_payload_length=n;
 if (n) {assert(n<=sizeof(last_payload));memcpy(last_payload,a,n);}
 if (++special_calls==fail_stage) return 0;
 ra_snap_iop=telemetry_ready ? 42 : 0;return 1;
}
static void SifExitIopHeap(void) {exits++;}
static void LoadFileExit(void) {exits++;}
static void SifExitRpc(void) {exits++;}
#define OPL_MODULE_ID_MCEMU 1
static int LoadOPLModule(int id,int mode,int n,void *p) {
 (void)id;(void)mode;(void)n;(void)p;loads++;return 1;
}
static int igr_installs;
static void Install_IGR(void) {igr_installs++;}
static int pad_buffer_live, invalidations, hook_scans;
static void Invalidate_PadBuffer(void) {
 assert(disable_padOpen_hook == 1);
 pad_buffer_live=0;invalidations++;
}
static int Install_PadOpen_Hook(int a,int b,int c) {
 (void)a;(void)b;(void)c;
 assert(!pad_buffer_live && disable_padOpen_hook);
 hook_scans++;return 1;
}
#ifdef RETROACHIEVEMENTS
static void Install_RA_Vblank(void) {if (!ticks) ticks++;}
#endif
static void WipeUserMemory(void *a,void *b) {(void)a;(void)b;wipes++;}
static void FlushCache(int n) {(void)n;}
static int LoadElf(char *s,t_ExecData *e) {
 (void)s;
 assert(ticks==0);
 loads++;
 if (!elf_success) return -1;
 e->epc=&storage;e->gp=NULL;return 0;
}
static void apply_patches(char *s) {(void)s;}
static void CleanExecPS2(void *e,void *g,int n,char **a) {
 (void)g;(void)n;(void)a;
 assert(e==&storage);
 execs++;
 ticks_at_exec=ticks;
}
static void SleepThread(void) {sleeps++;}
@RESET@
#ifdef RETROACHIEVEMENTS
@RA_START@
#endif
@DMA@
@ELF@
static void prepare(int stage) {
 fail_stage=stage;special_calls=exits=loads=wipes=sleeps=ticks=0;
 telemetry_ready=1;patches_active=elf_success=execs=ticks_at_exec=0;
 iop_reboot_count=1;set_reg_disabled=1;set_reg_hook=0;ra_snap_iop=99;
#ifdef RETROACHIEVEMENTS
 resetFailed=0;
 no_room=1; /* the full way, unless a case asks for the short one */
#endif
 disable_padOpen_hook=0;g_compat_mask=COMPAT_MODE_6;g_ee_core_config.igrStack=igr_stack_bytes;
 pad_buffer_live=1;invalidations=hook_scans=igr_installs=0;padOpen_hooked=0;
}
int main(void) {
 char arg[11]="0123456789";
 for(int stage=1;stage<=2;stage++) {
  prepare(stage);
  assert(!New_Reset_Iop(arg,11));
  assert(exits==FULL_EXITS && loads==0 && set_reg_hook==0 && iop_reboot_count==1);
#ifdef RETROACHIEVEMENTS
  assert(ra_snap_iop==0);
#endif
 }
 prepare(1);assert(!New_Reset_Iop(arg,11));
 fail_stage=0;special_calls=0;
 assert(New_Reset_Iop(arg,11));
 assert(iop_reboot_count==2 && set_reg_hook==4 && loads==1);
 prepare(0);
 assert(New_Reset_Iop(arg,11));
 assert(special_calls==2 && exits==FULL_EXITS && loads==1 && set_reg_hook==4);
 prepare(0);assert(New_Reset_Iop(arg,9));assert(special_calls==1);
 char full_arg[80]; memset(full_arg,'A',sizeof(full_arg));
 prepare(0);assert(New_Reset_Iop(full_arg,80));
 assert(special_calls==2 && last_payload_length==70);
 for(unsigned n=0;n<last_payload_length;n++) assert(last_payload[n]=='A');
 for(int bad=81;bad<=83;bad++) {
  prepare(0);assert(New_Reset_Iop(full_arg,bad));assert(special_calls==1);
 }
 prepare(0);assert(New_Reset_Iop(NULL,80));assert(special_calls==1);
 struct _iop_reset_pkt packet={11,"0123456789"};
 SifDmaTransfer_t dma={&packet};
 for(int stage=1;stage<=2;stage++) {
  prepare(stage);assert(New_SifSetDma(&dma,1)==0);
  assert(!disable_padOpen_hook && ticks==0 && loads==0);
  assert(!pad_buffer_live && invalidations==1 && igr_installs==0);
 }
 prepare(0);assert(New_SifSetDma(&dma,1)==1);
 assert(!disable_padOpen_hook);
 assert(!pad_buffer_live && invalidations==1 && igr_installs==0);
#ifdef RETROACHIEVEMENTS
 assert(ticks==1);
#else
 assert(ticks==0);
#endif
 for(int stage=0;stage<=2;stage++) {
  prepare(stage);g_compat_mask=0;padOpen_hooked=1;
  assert(New_SifSetDma(&dma,1)==(stage==0));
  assert(!pad_buffer_live && invalidations==1 && padOpen_hooked==1 && hook_scans==0);
  assert(!disable_padOpen_hook && ticks==0 && igr_installs==1);
 }
 for(int stage=0;stage<=2;stage++) {
  prepare(stage);g_compat_mask=0;padOpen_hooked=0;
  assert(New_SifSetDma(&dma,1)==(stage==0));
  assert(!pad_buffer_live && invalidations==1 && padOpen_hooked==1 && hook_scans==1 && igr_installs==1);
 }
 prepare(0);g_compat_mask=0;padOpen_hooked=1;
 assert(New_SifSetDma(&dma,1)==1 && igr_installs==1 && hook_scans==0);
 assert(New_SifSetDma(&dma,1)==1 && igr_installs==2 && hook_scans==0);
 /* No IGR stack (igrStack NULL): Install_IGR starts no worker and adds no VBLANK handler, so a
    tracked game outside Mode 6 gets the RA-only tick; with a stack the worker's handler ticks instead. */
 prepare(0);g_compat_mask=0;padOpen_hooked=1;g_ee_core_config.igrStack=NULL;
 assert(New_SifSetDma(&dma,1)==1 && igr_installs==1);
#ifdef RETROACHIEVEMENTS
 assert(ticks==1);
#else
 assert(ticks==0);
#endif
 prepare(1);patches_active=elf_success=1;sysLoadElf("game.elf",0,NULL);
 assert(wipes==0 && loads==0 && sleeps==1 && set_reg_disabled==1 && ticks==0 && execs==0);
 prepare(0);sysLoadElf("game.elf",0,NULL);
 assert(wipes==1 && loads==2 && sleeps==1 && ticks==0 && execs==0);
 for (int tracked=0;tracked<=1;tracked++) {
  prepare(0);elf_success=1;
  telemetry_ready=tracked;patches_active=!tracked;
  sysLoadElf("game.elf",0,NULL);
  assert(execs==1 && !igr_installs && !hook_scans);
  // ExecPS2 resets kernel state: nothing may be armed before the handoff.
  assert(ticks_at_exec==0 && ticks==0);
  // The game's own IOP reset arms it, for telemetry or a patch-only plan.
  assert(New_SifSetDma(&dma,1)==1);
#ifdef RETROACHIEVEMENTS
  assert(ticks==1);
#else
  assert(ticks==0);
#endif
 }
#ifdef RETROACHIEVEMENTS
 /* xeRAbora 2.8.0's short way: the game's first reset reboots straight from our own modules. */
 #define SHORT_PREPARE() (prepare(0), elf_success=1, sysLoadElf("game.elf",0,NULL), \
                          special_calls=base_resets=probes=exits=no_room=0)
 prepare(0);elf_success=1;base_resets=probes=marks=no_room=0;
 sysLoadElf("game.elf",0,NULL);
 assert(base_resets==1 && special_calls==1 && probes==0 && iop_reboot_count==1); /* the ELF load: always the full way */
 assert(marks==5);
 for(int i=0;i<5;i++) assert(mark_order[i]==i); /* BEGIN, IOP, WIPED, ELF, ENTER */
 SHORT_PREPARE();marks=0;
 assert(New_SifSetDma(&dma,1)==1 && mark_order[0]==RA_MARK_RESET);
 assert(base_resets==0 && probes==1 && special_calls==1 && last_payload_length==1);
 assert(exits==3 && iop_reboot_count==2 && set_reg_hook==4);
 /* One time only: the IOP now carries the game's image. */
 special_calls=base_resets=probes=0;
 assert(New_SifSetDma(&dma,1)==1 && base_resets==1 && special_calls==2 && probes==0);
 /* A second ELF started by the game goes the full way, and its own first reset the short one. */
 elf_success=1;base_resets=probes=ticks=0;sysLoadElf("second.elf",0,NULL);
 assert(base_resets==1 && probes==0);
 base_resets=0;assert(New_SifSetDma(&dma,1)==1 && base_resets==0 && probes==1);
 /* A reset without an image, or with a packet that is no good, goes the full way. */
 int imageless[]={0,9,10,81,83};
 for(int i=0;i<5;i++) {
  SHORT_PREPARE();assert(New_Reset_Iop(full_arg,imageless[i]) && probes==0 && base_resets==1);
 }
 /* The shortest and the longest image argument. */
 SHORT_PREPARE();assert(New_Reset_Iop(full_arg,11) && !base_resets && last_payload_length==1);
 SHORT_PREPARE();assert(New_Reset_Iop(full_arg,80) && !base_resets && last_payload_length==70);
 /* No room: nothing is loaded into the running IOP, the full way runs. */
 SHORT_PREPARE();no_room=1;assert(New_Reset_Iop(arg,11) && probes==1 && base_resets==1 && special_calls==2);
 assert(iop_reboot_count==2 && set_reg_hook==4);
 /* The image does not go in: the same. */
 SHORT_PREPARE();fail_stage=1;assert(New_Reset_Iop(arg,11) && base_resets==1 && special_calls==3 && iop_reboot_count==2);
 /* A failed reset may leave the IOP anywhere: the game's next try takes the full way. */
 SHORT_PREPARE();no_room=1;fail_stage=2;assert(!New_Reset_Iop(arg,11) && probes==1 && iop_reboot_count==1);
 no_room=fail_stage=base_resets=probes=0;assert(New_Reset_Iop(arg,11) && probes==0 && base_resets==1);
 /* Both ways fail: reported once. */
 SHORT_PREPARE();no_room=1;fail_stage=1;
 assert(!New_Reset_Iop(arg,11) && iop_reboot_count==1 && set_reg_hook==0 && ra_snap_iop==0);
 puts("PASS: the first game reset takes the short way once, falls back to the full one, and the ELF load never takes it");
#endif
 prepare(0);elf_success=1;telemetry_ready=0;sysLoadElf("game.elf",0,NULL);
 assert(execs==1 && ticks_at_exec==0);
 prepare(0);elf_success=1;g_compat_mask=0;sysLoadElf("game.elf",0,NULL);
 assert(execs==1 && ticks_at_exec==0);
 puts("PASS: reset failures and direct launches with telemetry, patches only, or neither");
}
'''.replace("@RESET@", function(manager, "int New_Reset_Iop(").replace("    static int resetFailed;\n", ""))
program = program.replace("@RA_START@", function(hooks, "static void StartStandaloneRaVblank("))
program = program.replace("@DMA@", function(hooks, "u32 New_SifSetDma("))
program = program.replace("@ELF@", function(hooks, "void sysLoadElf("))

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory)
    source = path / "test.c"
    source.write_text(program, encoding="utf-8")
    for defines in ([], ["-DRETROACHIEVEMENTS"]):
        exe = path / "test.exe"
        subprocess.run(["gcc", "-std=gnu99", "-Wall", "-Wextra", "-Werror",
                        "-Wno-unused-parameter", "-Wno-int-to-pointer-cast",
                        "-I", str(ROOT), *defines, str(source), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True, timeout=10)
