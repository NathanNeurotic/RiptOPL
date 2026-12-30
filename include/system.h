#ifndef __SYSTEM_H
#define __SYSTEM_H

#include "include/mcemu.h"

#define SYS_LOAD_MC_MODULES   0x01
#define SYS_LOAD_USB_MODULES  0x02
#define SYS_LOAD_ISOFS_MODULE 0x04

unsigned int USBA_crc32(const char *string);
int sysGetDiscID(char *discID);
// Takes a DEV9 reference even on failure; pair with sysShutdownDev9. Returns 1 when usable.
int sysInitDev9(void);
// PC CARD CF owns DEV9 exclusively: claim only while DEV9 holds no reference.
int sysTryClaimPccf(void);
int sysIsPccfOwned(void);
void sysReleasePccf(void);
void sysShutdownDev9(void);
void sysReset(int modload_mask);
int sysLoadGenVmcModule(void);
int sysLoadIsofsModule(void);
int sysLoadAudioModules(void);
// toMenuChoice 1: the main menu's Exit, which honours Settings > Exit To (gExitMenu). Restarts pass 0.
void sysExecExit(int toMenuChoice);
// Boot the physical PS2 disc in the drive; <0 (stays in OPL) on failure. `progress` is called once
// per poll while waiting on the drive -- pass guiRenderProbeFrame from the GUI thread so the menu
// keeps drawing, or NULL to sleep instead. Bounded by SYS_DISC_DETECT_MS + SYS_DISC_REDETECT_MS.
// A progress callback that returns non-zero ABANDONS the wait and yields SYS_DISC_CANCELLED, so a
// slow or unresponsive drive can always be escaped by the user rather than only by the budget.
#define SYS_DISC_CANCELLED (-4)
#ifdef __cplusplus
// Launchstation may pass disc,<enabled>,<pad settings>,<macro settings> for this launch.
int sysLaunchDisc(int (*progress)(void), const char *discArg = nullptr);
int sysProbeNeutrinoDisc(int (*progress)(void), bool esr, char *gameid, int gameidSize);
bool sysNeutrinoDiscRuntimeReady(const char *elf, bool esr);
int sysNeutrinoDiscArgsPreflight(const char *elf, bool esr);
#endif
int sysGetDiscBootPath(char *path, int pathSize, int (*progress)(void));

#define NEUTRINO_PATH     "mc0:NEUTRINO/neutrino.elf"
#define NEUTRINO_ALT_PATH "mc1:NEUTRINO/neutrino.elf"

#define POPS_FOLDER "POPS" // per-device PS1/POPSTARTER folder: <dev>/POPS/POPSTARTER.ELF + *.VCD

#define NEUTRINO_VMC_SLOTS 2

// Fully-formed Neutrino "-mcN=<prefix>VMC/<name>.bin" args, one per VMC slot, resolved by the
// device support layer BEFORE deinit frees the per-game config. Carried into sysLaunchNeutrino
// and emitted as DISCRETE argv[] entries -- never whitespace-tokenized -- so a VMC whose name
// contains a space survives intact.
typedef struct neutrino_vmc_args
{
    // "-mcN=<prefix>VMC/<name>.bin"; "" => slot unconfigured / skipped.
    char arg[NEUTRINO_VMC_SLOTS][160];
} neutrino_vmc_args_t;

// neutrinoBsdfs: per-game -bsdfs override, 0=Auto (per-device default), 1=exfat, 2=hdl, 3=bd.
void sysLaunchNeutrino(const char *driver, const char *path, const char *startup, int compatmask, int EnablePS2Logo, const char *neutrinoPath, const char *extraArgs, int neutrinoVideo, int neutrinoGsmComp, int neutrinoBsdfs, int bdDevNr, const neutrino_vmc_args_t *vmcArgs);

// Pre-deinit launch pre-flight: validates the driver token (and a -bsdfs=bd device number) while
// every mount is up and the GUI can still toast. Call BEFORE deinit in every Neutrino leg, with the
// same neutrinoBsdfs/extraArgs/bdDevNr it will pass to sysLaunchNeutrino. Returns 0 = proceed;
// <0 = abort the launch (a toast has already been shown).
int sysNeutrinoPreflight(const char *driver, const char *neutrinoPath, int neutrinoBsdfs, const char *extraArgs, int bdDevNr);

// Neutrino over SMB (-bsd=smb, ps2max32/neutrino PR #236 by Ronnie Sahlberg): smb_ioman.irx and
// smb_fhi.irx take the network and the login as module arguments in <neutrino>/config/bsd-smb.toml,
// so the launch writes this game's values there first. The limits are the driver's: user and pass
// are cut at 31 characters, share at 63, srv is a dotted address (no name lookup) and the port is 445.
#define NEUTRINO_SMB_USER_MAX   31
#define NEUTRINO_SMB_PASS_MAX   31
#define NEUTRINO_SMB_SHARE_MAX  63
#define NEUTRINO_SMB_PATH_MAX   127 // FHI_SMB_PATH_MAX (128) with its NUL: the path on the share
#define NEUTRINO_SMB_PORT       445
#define NEUTRINO_NFS_EXPORT_MAX 127 // nfs_args' export[128] with its NUL; the path in it is FHI_NFS_PATH_MAX too
typedef struct neutrino_smb_args
{
    unsigned char ip[4], mask[4], gw[4], srv[4];
    char user[NEUTRINO_SMB_USER_MAX + 1];
    char pass[NEUTRINO_SMB_PASS_MAX + 1];
    char share[NEUTRINO_SMB_SHARE_MAX + 1];
} neutrino_smb_args_t;
// Before teardown. 0 = bsd-smb.toml holds these values; -1 = this Neutrino has no SMB support
// (no config/bsd-smb.toml, or no modules/smb_ioman.irx / smb_fhi.irx); -2 = bsd-smb.toml is not
// in the stock shape, or could not be written. No toast: the SMB leg falls back to the OPL core.
// With nfsExport (Network Protocol NFS, ps2max32/neutrino PR #240): the same for config/bsd-nfs.toml
// and nfs_ioman.irx / nfs_fhi.irx, which take export= in place of the login; args' login is unused.
// Check the active -cwd= directory unless teardown would drop its PFS mount. Otherwise check beside neutrino.elf.
int sysNeutrinoSmbPreflight(const char *neutrinoPath, const char *extraArgs, const neutrino_smb_args_t *args, const char *nfsExport);
// 1 = Neutrino can save to this VMC on the SMB share: it writes over SMB, and the card opens for writing.
int sysNeutrinoSmbVmcWritable(const char *neutrinoPath, const char *extraArgs, const char *card);

// Compose the exact launch argv while the GUI is still live. Refuses a launch that would exceed
// the 14-entry or 256-byte ExecPS2 budget, with a visible warning instead of dropping arguments.
// Neutrino cheats: write `pairs` address/value code pairs where Neutrino resolves -cfg=riptopl-cheats and
// add that flag to its argv. Every call clears the last hand-over first; NULL startup or no pairs hands
// over nothing. 0 = launch; <0 = the user chose to stay in the menu. Callers go through
// sbNeutrinoHandCheats, which reads the codes from the cheat engine.
int sysNeutrinoHandCheats(const char *startup, const char *neutrinoPath, const char *extraArgs, const u32 *list, int pairs);
// Return virtual slots and collect physical card dependencies of active -cwd and -mcN paths.
int sysNeutrinoCardArgs(const char *extraArgs, int *mcMask, int *mmceMask);
// The folder Neutrino runs in and loads its modules from: the effective -cwd= (global, then the per-game
// args), else the folder holding neutrino.elf. 0 = dir is set, -1 = none.
int sysNeutrinoWorkDir(const char *neutrinoPath, const char *extraArgs, char *dir, int size);
#ifdef RETROACHIEVEMENTS
/* RA through the RA kit's ORBIT Neutrino (sbNeutrinoPrepareRA decides). 1 when the effective -cwd holds
   that runtime. HandRA writes the watch file and ript-ra.toml beside the cheats file and arms
   -cfg=ript-ra -ra=... for startup's launch: 0 = armed, -1 = could not; NULL startup only disarms. */
int sysNeutrinoRARuntime(const char *neutrinoPath, const char *extraArgs);
int sysNeutrinoHandRA(const char *startup, const char *neutrinoPath, const char *extraArgs, int networkGame, int hddGame,
                      const unsigned char *ip, const unsigned char *peer, const void *watch, int size, const char *imageHash);
/* The menu network shutdown an RA launch runs right before the Neutrino handoff (NULD parity). */
void sysNeutrinoSetRANetDown(void (*netDown)(void));
#endif
int sysNeutrinoArgsPreflight(const char *driver, const char *path, const char *startup, int compatmask, int EnablePS2Logo, const char *neutrinoPath, const char *extraArgs, int neutrinoVideo, int neutrinoGsmComp, int neutrinoBsdfs, int bdDevNr, const neutrino_vmc_args_t *vmcArgs);

// Launch an external POPSTARTER.ELF for a PS1 VCD. selector = the target's argv[0]
// "<POPS>/<prefix><name>.ELF" token. Caller deinit()s with UNMOUNT_EXCEPTION first.
#ifdef __cplusplus
void sysLaunchPopstarter(const char *popstarterElf, const char *selector, int resetIop = 0);
#endif

#ifdef __cplusplus
// Launch an external ember.elf for a PS1 CUE title (the second PS1 core; see include/cuesupport.h).
//   emberElf   full path of ember.elf. It is ALSO the target's argv[0], and that is load-bearing:
//              ps2sdk's __init_cwd derives Ember's working directory from argv[0], so everything
//              Ember opens -- bios.bin, settings.txt, games/ -- resolves relative to it.
//   gameFolder the BARE game-folder name under <emberdir>/games/. Ember refuses '/', ':' and '\\'
//              anywhere in it, so validate with cueNameLaunchable() first. NULL or "" passes no
//              game argument at all, which is Ember's own default: it then looks for games/default
//              and otherwise runs the PS1 BIOS shell.
// Caller deinit()s with UNMOUNT_EXCEPTION first and MUST leave the game's device mounted -- Ember
// performs no IOP reset of its own and cannot bring a device back up.
void sysLaunchEmber(const char *emberElf, const char *gameFolder, int exitOnPfs0 = 0);
#endif
// 1 when Ember's exit path, as set in RiptOPL, is on an APA partition: the partition, as it is mounted, goes to part and
// the path of the file inside it to file (either may be NULL).
int sysEmberExitOnApa(char *part, int partSize, char *file, int fileSize);

// Ordinary APPS variant. cleanupHdd requests the wLaunchELF_R3Z post-load PFS/HDD/DEV9 teardown;
// dedicated Ember/Neutrino/POPSTARTER paths keep using their existing handoff functions.
// resetIop: 0 keeps the IOP, 1 resets it after the load, SYS_LOAD_ELF_RESET_ROM0_MC also loads
// rom0:SIO2MAN/MCMAN/MCSERV after that reset (the SDK elf-loader's behaviour, kept for POPSTARTER Apps rows).
#define SYS_LOAD_ELF_RESET_ROM0_MC 2
int sysLoadELFApp(const char *filename, const char *partition, int argc, char *argv[], int resetIop, int cleanupHdd);
int sysLoadELFAppFallback(const char *filename, const char *fallback, const char *partition, int argc, char *argv[], int resetIop, int cleanupHdd);
void sysLoadELFKeepIOP(const char *filename, const char *partition, int argc, char *argv[]); // never returns
void sysPowerOff(void);
#ifdef __DECI2_DEBUG
int sysInitDECI2(void);
#endif

#ifdef __cplusplus
// Launch markers, shown only with Debug Colors on (GS background, 0xBBGGRR).
enum {
    LAUNCH_MARK_AUDIO_END = 0x800000,    // dark blue: audioEnd returned
    LAUNCH_MARK_MENU_END = 0x008000,     // dark green: io/gui/menu/lang/font/theme teardown returned
    LAUNCH_MARK_RENDER_END = 0x000080,   // dark red: rmEnd (gsKit HIRES deinit) returned
    LAUNCH_MARK_DEINIT_END = 0x808000,   // teal: OPL teardown finished
    LAUNCH_MARK_LOADER = 0x800080,       // purple: sysLaunchLoaderElf entered (cleareffects next)
    LAUNCH_MARK_CLEAREFFECTS = 0x0040C0, // orange: cleareffects returned, placing ee_core's data
    LAUNCH_MARK_EECORE_COPY = 0x008080,  // olive: ee_core is being copied into place
    LAUNCH_MARK_RPC_EXIT = 0x808080,     // grey: closing the IOP RPC links
    LAUNCH_MARK_EXEC = 0xC0C0C0,         // light grey: ExecPS2 into ee_core is next
};
void sysLaunchMark(unsigned int bgr);
void sysSetOnlinePlay(int enable);  // pack smap_inet and smap_eenet for the next UDPFS launch (the game's own SMAP must then not be faked)
void sysSetUdpfsBdServerIp(u32 ip); // server IP (IP_ADDR order, 0 = any) patched into udpfs_bd_irx for BDM_UFS_MODE
void sysLaunchLoaderElf(const char *filename, const char *mode_str, int size_cdvdman_irx, void **cdvdman_irx, int size_mcemu_irx, void **mcemu_irx, int EnablePS2Logo, unsigned int compatflags, const char *discBootPath = nullptr);
#endif
// Write the OSD history record now instead of in sysLaunchLoaderElf (a launch path whose device reacts to the write).
void sysAddHistoryRecord(const char *filename);

int sysLoadModuleBuffer(void *buffer, int size, int argc, char *argv);
int sysCheckMC(void);
/* Existing images require explicit, confirmed Delete before replacement. */
#define SYS_VMC_REPLACE_REQUIRES_DELETE (-2)
#define SYS_VMC_CREATE_FAILED           (-3)
/* Read-only automatic-assignment probe: require a complete format header and
 * matching geometry. Valid non-integral MB sizes return 0 (Neutrino only);
 * invalid opened images return SYS_VMC_CREATE_FAILED. An open failure still
 * requires the creation path's directory proof of absence before any job. */
#define SYS_VMC_PROBE_FORMAT            (-4)
int sysCheckVMC(const char *prefix, const char *sep, char *name, int createSize, vmc_superblock_t *vmc_superblock);
// sysCheckVMC with genvmc creation flags (VMC_CREATE_*).
int sysCheckVMCEx(const char *prefix, const char *sep, char *name, int createSize, vmc_superblock_t *vmc_superblock, int createFlags);
// Can the native core map the VMC whose creation was last STARTED? 1 yes, 0 too many fragments, -1 unknown.
// Only meaningful once genvmc reports the job finished. -1 means "this backing store cannot say"
// (mmce, APA/pfs, SMB, udpfs) and must be treated as silence -- never as a pass or a failure.
int sysVMCMapFits(void);
// Path of the VMC whose creation was last started, or "" when none.
const char *sysVMCCreatePath(void);

#endif
