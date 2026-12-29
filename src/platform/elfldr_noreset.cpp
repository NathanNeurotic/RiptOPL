/*
  No-IOP-reset ELF handoff (NHDDL parity) for the Neutrino launch path.

  ps2sdk's LoadELFFromFileWithPartition SifLoadElf()s the target through the live IOP but then
  SifIopReset()s and reloads ONLY rom0:SIO2MAN/MCMAN/MCSERV before jumping in
  (ee/elf-loader/src/loader/src/loader.c). Neutrino must read its config/modules (-cwd) and open
  the game ISO through the LAUNCHER's mounts before doing its own IOP reset, so that handoff
  black-screens every setup whose neutrino/ folder or game lives on a BDM device.

  ps2sdk gained a NoReset entry point in 8890d8b5 (2026-06-30), but neither build container ships
  it yet (ps2dev:latest probed 2026-07-04 carries a 2026-06-21 SDK; the PS2MAXSDK pin is 2025-07-25),
  so we vendor the child loader instead (elfldr/loader.c, the NHDDL approach): copy it into
  BIOS-unused memory at 0x84000, ExecPS2 into it with argv[0] = target path, and it SifLoadElf()s
  the target through OPL's still-live mounts -- no IOP reset. Works identically on both SDKs.
*/

#include <kernel.h>
#include "include/elfldr_args.h"
#include "include/opl.h"        // gArtAbandoned
#include "include/ioman.h"      // LOG (kernel argv-budget refusal trace)
#include "include/launchdiag.h" // UDPBD hang-triage stage markers (keep-IOP handoffs only)
#include "include/system.h"     // SYS_LOAD_ELF_RESET_ROM0_MC
#include "include/sysexec.h"    // sysExecPS2
#include <sifrpc.h>
#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h> // fileXioOpen/fileXioDopen: the probe's second opinion (the child's own route)
#include <delaythread.h> // DelayThread: the probe's bounded settle retry
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>

extern unsigned char elfldr_irx[];
extern unsigned int size_elfldr_irx;

constexpr int ELFLDR_ELF_MAGIC = 0x464c457f;
constexpr int ELFLDR_PT_LOAD = 1;

typedef struct
{
    u8 ident[16];
    u16 type;
    u16 machine;
    u32 version;
    u32 entry;
    u32 phoff;
    u32 shoff;
    u32 flags;
    u16 ehsize;
    u16 phentsize;
    u16 phnum;
    u16 shentsize;
    u16 shnum;
    u16 shstrndx;
} elfldr_header_t;

typedef struct
{
    u32 type;
    u32 offset;
    void *vaddr;
    u32 paddr;
    u32 filesz;
    u32 memsz;
    u32 flags;
    u32 align;
} elfldr_pheader_t;

// Wipe the BIOS-unused region the child loader is linked into (0x84000 - 0x100000,
// below OPL itself -- see elfldr/linkfile).
static void wipeBramMem(void)
{
    int i;
    for (i = 0x00084000; i < 0x100000; i += 64) {
        __asm__ __volatile__(
            "\tsq $0, 0(%0) \n"
            "\tsq $0, 16(%0) \n"
            "\tsq $0, 32(%0) \n"
            "\tsq $0, 48(%0) \n" ::"r"(i));
    }
}

// The probe below asks one question -- can the child load this file through our live mounts? -- and
// the child reads it through fileXio (elfldr/loader.c loadElfViaFileXio). A failed open() used to end
// the handoff on the spot. UDPBD triage (FatBaldDad, #755): neutrino.elf on mmce0: opened fine before
// the teardown and failed this probe after it. So before refusing, try the child's own fileXio route,
// then give a device that is still settling a bounded ~3 s. A first open() that works costs nothing.
#define PROBE_RETRIES  12
#define PROBE_RETRY_US (250 * 1000)

// 1 = open() works, 2 = only fileXio opens it, 0 = neither.
static int probeTargetOnce(const char *filename)
{
    int fd = open(filename, O_RDONLY);
    if (fd >= 0) {
        close(fd);
        return 1;
    }
    fd = fileXioOpen(filename, 0x1, 0666); // 0x1 = FIO_O_RDONLY
    if (fd >= 0) {
        fileXioClose(fd);
        return 2;
    }
    return 0;
}

// For a refusal: does the device itself still answer? "mmce0:/NEUTRINO/neutrino.elf" -> "mmce0:/".
static int probeDeviceRootOpens(const char *filename)
{
    char root[32];
    const char *colon = strchr(filename, ':');
    int n, dfd;

    if (colon == NULL)
        return 0;
    n = (int)(colon - filename) + 1;
    if (n + 2 > (int)sizeof(root))
        return 0;
    memcpy(root, filename, n);
    root[n] = '/';
    root[n + 1] = '\0';
    dfd = fileXioDopen(root);
    if (dfd < 0)
        return 0;
    fileXioDclose(dfd);
    return 1;
}

// 0 = the child can load it, -1 = refuse. diag = paint the UDPBD triage markers.
static int probeTarget(const char *filename, int diag)
{
    int how, i, rootOk;

    how = probeTargetOnce(filename);
    if (how == 1)
        return 0;
    for (i = 0; how == 0 && i < PROBE_RETRIES; i++) {
        DelayThread(PROBE_RETRY_US);
        how = probeTargetOnce(filename);
    }
    if (how != 0) {
        LOG("[ELFLDR] %s opened only %s\n", filename, how == 2 ? "through fileXio" : "on a retry");
        if (diag)
            launchDiagHold(how == 2 ? 15 : 16, 2000);
        return 0;
    }
    rootOk = probeDeviceRootOpens(filename);
    LOG("[ELFLDR] %s will not open; its device root %s -- refusing handoff\n", filename, rootOk ? "opens" : "does not open");
    if (diag)
        launchDiagRefuse(rootOk ? LAUNCHDIAG_REFUSE_OPEN_ROOT_OK : LAUNCHDIAG_REFUSE_OPEN_ROOT_GONE);
    return -1;
}

static int sysLoadELFCommon(const char *filename, const char *partition, int argc, char *argv[], int resetIop, int cleanupHdd, const char *fallback)
{
    elfldr_header_t *eh;
    elfldr_pheader_t *eph;
    void *pdata;
    int i;
    int diag = !resetIop && gLaunchDiag;
    const char *loaderArg = cleanupHdd                             ? (resetIop == SYS_LOAD_ELF_RESET_ROM0_MC ? "-la=RHM" : (resetIop ? "-la=RH" : "-la=H")) :
                            resetIop == SYS_LOAD_ELF_RESET_ROM0_MC ? "-la=RM" :
                            resetIop                               ? "-reset-iop" :
                                                                     NULL;
    int extra_args = (loaderArg != NULL) + (fallback != NULL);
    char optionMarker[] = ELFLDR_OPTION_MARKER;
    char fallbackArg[fallback != NULL ? (int)strlen(fallback) + 11 : 1];
    if (fallback != NULL) {
        strcpy(fallbackArg, "-fallback=");
        strcat(fallbackArg, fallback);
    }

    // The child loads through filename's live mount. Any portable APA path is already present in
    // the caller-controlled target argv[0]; partition is retained for API compatibility.
    (void)partition;

    // argv here is the target's FULL argv -- argv[0] INCLUDED and caller-controlled (Neutrino:
    // its own path; POPSTARTER: the XX./SB. selector it string-parses; Apps: bootpath). At least argv[0] must
    // be supplied: the child forwards &argv[1] verbatim, never synthesizing a replacement.
    if (argc < 1 || argv == NULL || argv[0] == NULL)
        return -1;

    // Probe the target through our still-live mounts so a bad path fails fast in OPL
    // instead of inside the child loader (which can only fall through to OSDSYS).
    if (filename == NULL) {
        if (diag)
            launchDiagRefuse(LAUNCHDIAG_REFUSE_ARGS);
        return -1;
    }
    sysLaunchMark(LAUNCH_MARK_LOADER);
    // Skip fileXio/open probing when deinit() abandoned a wedged art worker: its orphaned
    // thread still holds the EE fileXio RPC lock, so probing here would deadlock on teal/purple.
    // The child elfldr runs in a fresh EE process and tries SifLoadElf (rom0:LOADFILE) first.
    if (!gArtAbandoned && probeTarget(filename, diag) < 0) {
        if (fallback == NULL || probeTarget(fallback, diag) < 0)
            return -1;
        /* The primary vanished after the parent's probe: start with the fallback. */
        filename = fallback;
        argv[0] = (char *)fallback;
        fallback = NULL;
        extra_args = loaderArg != NULL ? 1 : 0;
    }
    if (diag)
        launchDiagMark(10); // ELF probe open OK -- the elfldr child handoff runs next

    // The parent can promote the fallback to primary after the probes. The
    // boundary must report the FINAL option count, not the count before that
    // promotion, or the child will misinterpret target arguments.
    optionMarker[7] = '0' + extra_args;

    // Kernel args-area budget, the last line of defense for EVERY handoff (Neutrino,
    // POPSTARTER, Apps): SetArg copies at most 15 strings into ONE 256-byte pool (NULs included) and
    // ExecPS2 forwards the UNCLAMPED count -- exceeding either limit corrupts rather than
    // truncates. Callers are expected to fit (sysLaunchNeutrino budgets itself); refuse loudly
    // here rather than hand the kernel a mangled argv.
    // HDD Apps: target argv[0] "hddN:<partition>:pfs:/x" ends in the load path's own "/x". Sending both
    // in full halves the longest name that fits the pool, so the child gets "pfsN:" and joins the two.
    const char *loadArg = filename;
    char loadDev[8];
    const char *colon = strchr(filename, ':');
    const char *tail = cleanupHdd ? strstr(argv[0], ":pfs:") : NULL;
    if (tail != NULL && colon != NULL && colon - filename + 2 <= (int)sizeof(loadDev) && !strcmp(tail + 5, colon + 1)) {
        memcpy(loadDev, filename, colon - filename + 1);
        loadDev[colon - filename + 1] = '\0';
        loadArg = loadDev;
    }

    if (!elfldrArgsFit(loadArg, argc, argv, loaderArg, fallback != NULL ? fallbackArg : NULL)) {
        LOG("[ELFLDR] invalid argv or kernel argument budget exceeded\n");
        if (diag)
            launchDiagRefuse(LAUNCHDIAG_REFUSE_CHILD_BUDGET);
        return -1;
    }

    // Child contract: argv[0] = load path (SifLoadElf'd; "pfsN:" alone = take the file from argv[1]),
    // argv[1..argc] = the target's full argv;
    // trailing options are "-reset-iop" and, when supplied, "-fallback=<second load path>",
    // followed by the mandatory "-rlopt=N" boundary marker (including N=0).
    // The ExecPS2 syscall marshals the strings across the jump.
    char *new_argv[argc + 2 + extra_args];
    new_argv[0] = (char *)loadArg;
    for (i = 0; i < argc; i++)
        new_argv[i + 1] = argv[i];
    int extra = 0;
    if (loaderArg != NULL)
        new_argv[argc + 1 + extra++] = (char *)loaderArg;
    if (fallback != NULL)
        new_argv[argc + 1 + extra] = fallbackArg;
    new_argv[argc + 1 + extra_args] = optionMarker;

    sysLaunchMark(LAUNCH_MARK_EECORE_COPY);
    wipeBramMem();

    eh = (elfldr_header_t *)elfldr_irx;
    if (_lw((u32)&eh->ident) != ELFLDR_ELF_MAGIC) {
        if (diag)
            launchDiagRefuse(LAUNCHDIAG_REFUSE_CHILD_MAGIC);
        return -1;
    }

    eph = (elfldr_pheader_t *)(elfldr_irx + eh->phoff);
    for (i = 0; i < eh->phnum; i++) {
        if (eph[i].type != ELFLDR_PT_LOAD)
            continue;

        pdata = (void *)(elfldr_irx + eph[i].offset);
        memcpy(eph[i].vaddr, pdata, eph[i].filesz);

        if (eph[i].memsz > eph[i].filesz)
            memset((void *)((u8 *)(eph[i].vaddr) + eph[i].filesz), 0, eph[i].memsz - eph[i].filesz);
    }

    sysLaunchMark(LAUNCH_MARK_RPC_EXIT);
    sceSifExitRpc();
    FlushCache(0);
    FlushCache(2);

    if (diag)
        launchDiagMark(11); // ExecPS2 into the elfldr child is the next (and last) step on this side

    sysLaunchMark(LAUNCH_MARK_EXEC);
    sysExecPS2((void *)eh->entry, argc + 2 + extra_args, new_argv);
    return 0; // not reached
}

static int sysLoadELF(const char *filename, const char *partition, int argc, char *argv[], int resetIop)
{
    return sysLoadELFCommon(filename, partition, argc, argv, resetIop, 0, NULL);
}

int sysLoadELFApp(const char *filename, const char *partition, int argc, char *argv[], int resetIop, int cleanupHdd)
{
    return sysLoadELFCommon(filename, partition, argc, argv, resetIop, cleanupHdd, NULL);
}

int sysLoadELFAppFallback(const char *filename, const char *fallback, const char *partition, int argc, char *argv[], int resetIop, int cleanupHdd)
{
    return sysLoadELFCommon(filename, partition, argc, argv, resetIop, cleanupHdd, fallback);
}

// The callers have torn the menu down, so a refused handoff must not come back: the launch screen would stay up
// for good. The loader can be gone by now, as on a memory card that has switched to the game's own card.
void sysLoadELFKeepIOP(const char *filename, const char *partition, int argc, char *argv[])
{
    sysLoadELF(filename, partition, argc, argv, 0);
    LOG("[ELFLDR] keep-IOP handoff refused for %s\n", filename);
    exit(0);
}
