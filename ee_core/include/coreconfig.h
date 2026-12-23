#ifndef EE_CORE_CONFIG_H_
#define EE_CORE_CONFIG_H_

#include <osd_config.h>
#define CORE_EXIT_PATH_MAX_LEN      (256)
#define CORE_GAME_MODE_DESC_MAX_LEN (16)
#define CORE_GAME_ID_MAX_LEN        (16)

// Do not use "EE" as it might catch a string.
#define EE_CORE_MAGIC_0 (0x4D614730)
#define EE_CORE_MAGIC_1 (0x4D616731)
// #include "ee_core.h"

// Shared loader-to-EE-core mode values. The launcher's source IDs have
// different values, so keep the two enums in separate scopes there.
#ifdef __cplusplus
namespace eeCore
{
#endif
enum GAME_MODE {
    BDM_ILK_MODE,
    BDM_M4S_MODE,
    BDM_USB_MODE,
    BDM_HDD_MODE,
    ETH_MODE,
    HDD_MODE,
    MMCE_MODE,
    HTTP_MODE,
#if defined(RETROACHIEVEMENTS) || defined(PADEMU)
    DISC_MODE,
#endif
    BDM_CF_MODE = 32,
    BDM_UDP_MODE,    // OPL-core UDPBD game: smap_udpbd after the reset
    BDM_UFS_MODE,    // OPL-core UDPFS (block) game: udpfs_smap + udpfs_ministack + udpfs_bd after the reset
    UDPFS_FILE_MODE, // OPL-core UDPFS Files game: udpfs_smap + udpfs_ministack + udpfs_fhi after the reset
};
#ifdef __cplusplus
}
#endif

// How the GSM engine fits a game's picture into the forced mode (gsm_engine.S, have_DISPLAY_write). It has always
// picked the largest whole number of VCK per game pixel that fits, 16 at most: {16, 0, 0, 0, 0}. "Pixel perfect"
// (src/core/gsm.cpp) limits or replaces its choice.
struct GsmScale_t
{
    u8 max;       // the most VCK per game pixel the engine may pick
    u8 vck;       // the player's own VCK per pixel, DW and DX; 0 leaves one to the engine
    s16 dx_shift; // added to DX when the engine picks `max`
    u16 dw;
    u16 dx;
};

struct GsmConfig_t
{
    s16 interlace;
    s16 mode;
    s16 ffmd;
    u32 dx_offset;
    u32 dy_offset;
    u64 display;
    u64 syncv;
    u64 smode2;
    int k576P_fix;
    int kGsDxDyOffsetSupported;
    int FIELD_fix;
    struct GsmScale_t scale;
};


struct EECoreConfig_t
{
    u32 magic[2];

    char GameMode;
    char GameModeDesc[CORE_GAME_MODE_DESC_MAX_LEN];

    int EnableDebug;

    char ExitPath[CORE_EXIT_PATH_MAX_LEN];

    int HDDSpindown;

    char g_ps2_ip[16];
    char g_ps2_netmask[16];
    char g_ps2_gateway[16];
    unsigned char g_ps2_ETHOpMode;

    // const: the producer hands over a const buffer (GetCheatsList) and ee_core only READS this --
    // cheat_api.c indexes it, main.c and padhook.c NULL-test it. Without the qualifier the
    // assignment in sysLaunchLoaderElf silently discarded it (-Wdiscarded-qualifiers).
    const u32 *gCheatList; // Store hooks/codes addr+val pairs
    u32 *gImage;           // Prebuilt PS2RD cheat image (.img) patch words, or NULL

    void *eeloadCopy;
    void *initUserMemory;

    void *ModStorageStart;
    void *ModStorageEnd;

    char GameID[CORE_GAME_ID_MAX_LEN];

    u32 _CompatMask;

    ConfigParam CustomOSDConfigParam;
    int enforceLanguage;

    // Keep them eitherway.
    int EnablePadEmuOp;
    int PadEmuSettings;
    int PadMacroSettings;

    int EnableGSMOp;
    struct GsmConfig_t GsmConfig;

    int MMCEIGRSettings;

#ifdef RETROACHIEVEMENTS
    /* RetroAchievements watch list: the memory addresses sampled once per
       frame, packed one per word (see modules/network/common/ra_watch.h), and
       the size of one snapshot. The pointer leads into loader memory, which
       the game overwrites, so ee_core copies the list during init -- the same
       trick SetupCheats() uses (see ra.c).

       APPENDED, never inserted: an out-of-date .o that still holds the old
       layout would otherwise read these through the wrong offsets. const for
       the same reason gCheatList is -- the producer hands over a const buffer
       and ee_core only ever reads it, and without the qualifier the
       assignment in sysLaunchLoaderElf silently discards it. */
    const u32 *raWatchList;
    int raWatchCount;
    int raSnapBytes;
    /* Pointer chains: the address to read is held in memory and moves,
       so ee_core resolves them each frame. Same story, same copy. */
    const void *raNodeList;
    int raNodeCount;
    /* Where the snapshot buffer and the watch list copy live (RA_EE_WORK_BYTES,
       64-byte aligned), or NULL when there is nothing to watch. It is carved
       out of module storage by the launcher instead of sitting in ee_core's
       .bss: ee_core's stack is whatever ram84 leaves above .bss (see
       ee_core/linkfile), and these 8 KB left it under 2 KB -- the first IOP
       reset then ran the stack into libkernel's SIF data and hung, on every
       device. Module storage is kept for the whole game: the kernel wipes
       user memory only from ModuleStorageEnd up. */
    void *raWorkArea;
    u32 raWorkBytes;  /* Actual reserved capacity, including node scratch words. */
    int raClientMode; /* RA_MODE_*: 1 selects the Caduceus bridge */
    int raHostPinned; /* a companion IP was configured: discovery asks only it */
    /* raudp's host argument, copied as it is: the companion's IPv4, dotted (its passive and
       pinned target), then ',' and the watch list's 32-digit image hash when it carries one, then
       ',' and the hardcore mods (2 hex digits) and proof (32) in a build with a key. */
    char raHost[16 + 1 + 32 + 1 + 2 + 32];
    void *raOverlayBuf; /* RA_CARD_PACKET_BYTES in the work area for Caduceus cards, or NULL */
#endif
    /* The in-game menu (igrmenu.c; RIPPS2's, by akilluminati47). APPENDED, like the above.
       IgrMenu: the IGR combo pauses the game under the menu (0: it leaves at once, as before).
       IgrConfirmCircle: the launcher's confirm button is Circle (Cross otherwise).
       IgrCheats: every cheat of the game's file for the menu's CHEATS page (igrcheats.h), after the IOP modules,
       or NULL (no page). */
    int IgrMenu;
    int IgrConfirmCircle;
    void *IgrCheats;
    /* IgrAltCombo: the user's own IGR combo, as libpad PAD_* bits (at least 3 buttons). Holding exactly these
       buttons leaves the game; the usual combos are then left to the game and the pad has no power off.
       0: the usual combos. */
    int IgrAltCombo;
    /* IgrPowerCombo: the user's own power-off combo, PAD_* bits like IgrAltCombo; 0: none (the default). */
    int IgrPowerCombo;
#ifdef RETROACHIEVEMENTS
    /* The menu's ACHIEVEMENTS page (RIPPS2 build 94), RA editions: RA/<startup>.ach as the launch found it.
       IgrRaTotal achievements, IgrRaUnlocked of them unlocked (0 total: no list). IgrRaHunt: IgrRaHuntCount of the
       locked ones, after the IOP modules, packed in the menu's lines by raHuntBlob (src/sources/rahunt.cpp): for each
       its points, its title lines, its description lines (a byte each), then those lines NUL ended; or NULL. */
    const u8 *IgrRaHunt;
    int IgrRaHuntCount;
    int IgrRaTotal;
    int IgrRaUnlocked;
    /* IgrMenuNoRoom: In-Game Menu on (and not Mode 6), but this launch had no room for igrovl.elf (the modules ran
       past IGROVL_BASE or were moved elsewhere), so IgrMenu is 0 and the combo leaves the game. With Debug Colors on
       it blinks grey first, as for a menu that was not there to run (padhook.c IGR_Thread, docs/IGR.md). */
    int IgrMenuNoRoom;
#endif
    /* The launcher's module-storage stack, or NULL. Before the first SetupThread,
       the EE core resolves NULL to its own fallback unless Mode 6 disables IGR. */
    void *igrStack;
#ifdef RETROACHIEVEMENTS
    const struct ra_patch *raPatches;
    u32 raPatchCount;
    u32 raPatchOffset;
    /* RA exact memory read (xeRAbora 2.5.0's ra_flush): write the data cache back before each snapshot. */
    int raFlush;
#endif
    /* Packed per-ELF .pnach place=0/2 patch blob copied into ModuleStorage (#454), or NULL. */
    const void *pnachBlob;
#ifdef RETROACHIEVEMENTS
    /* Network gamepad active (PADEMU_SOURCE_NET): load raudp/raudp_ms even with no watch list. */
    int raNetPad;
#endif
    /* Lazy internal-HDD IGR exit trampoline entry in ModuleStorage, or NULL. */
    void *igrExitEntry;
};

#define EECORE_IGR_STACK_BYTES (4 * 1024)

#define USE_LOCAL_EECORE_CONFIG struct EECoreConfig_t *config = &g_ee_core_config;
extern struct EECoreConfig_t g_ee_core_config;
#endif
