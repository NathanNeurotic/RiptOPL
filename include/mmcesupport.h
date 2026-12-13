#ifndef __MMCE_SUPPORT_H
#define __MMCE_SUPPORT_H

#include "include/iosupport.h"
#include "include/mcemu.h"

#define MMCE_MODE_UPDATE_DELAY MENU_UPD_DELAY_GENREFRESH

#define MMCE_GAMEID_OFF   0
#define MMCE_GAMEID_SLOT0 1
#define MMCE_GAMEID_SLOT1 2
#define MMCE_GAMEID_BOTH  3

typedef struct
{
    int active;       /* Activation flag */
    int fd;           /* VMC fd */
    int flags;        /* Card flag */
    vmc_spec_t specs; /* Card specifications */
} mmce_vmc_infos_t;

item_list_t *mmceGetObject(int initOnly);
item_list_t *mmceGetSlotObject(int slot, int initOnly);
int mmceEnsurePs1List(item_list_t *itemList);
void mmceEnumerateDevices(int forceReinit);
static inline const char *mmceGameIdModeLabel(int mode)
{
    switch (mode) {
        case MMCE_GAMEID_SLOT0:
            return "Slot 1";
        case MMCE_GAMEID_SLOT1:
            return "Slot 2";
        case MMCE_GAMEID_BOTH:
            return "both";
        default:
            return "off";
    }
}
void mmceLoadModules(void);
// 1 once mmceman is resident (mmceN:/ can be opened without loading anything)
int mmceModulesLoaded(void);
void mmceIopWasReset(void); // forget the module latch after an in-menu IOP reset
// Push the selected game's disc id to a present MMCE card (SD2PSX/MemCard PRO2) for per-game folder
// switching. Self-probes mmce0:/mmce1: when no MMCE-tab prefix is set, so it works on ALL launch
// paths (USB/HDD/SMB), not just the MMCE tab. No-ops if the feature is off or no card answers (#261).
// protectMcPath: on a Neutrino launch, the resolved neutrino.elf path. If it lives on the emulated
// memory card (mcN:) of the slot we would switch, the switch is skipped so it can't yank the loader
// out from under sysLaunchNeutrino (NHDDL parity, issue #51). Pass NULL when nothing needs protecting.
// vmcSlotMask bit N = "a -mcN Neutrino VMC arg is set for this launch": that slot's MC comes from
// the VMC FILE, so its physical card is NOT switched (pass 0 on OPL-core paths -- mcemu, unchanged).
// Neutrino image launches pass their extra arguments (even an empty string) so manual
// -mcN and -cwd settings in either scope protect the same cards as the ELF and VMCs.
int mmceSendGameID(const char *startup, const char *protectMcPath, int vmcSlotMask, const char *extraArgs = nullptr);
// Word offsets of the two VMC slots in mmce_mcemu_irx (nativeVmcSlotWord cache). MMCE and UDPFS share
// that image, so they share this cache: a launch writes over a slot's marker, and a later launch from
// the other device must still find the slot.
extern int mmceMcemuSlots[2];
// Bounded post-GameID settle for cross-device launches sharing SIO2 with the MMCE (MX4SIO, batch S7).
// Polls the device the last send targeted; 0 = settled, -1 = expired. Caller warns + proceeds.
int mmceGameIdSettle(int timeoutMs);
// Arm the GameID transport at menu/settings time (idempotent; no-op when the feature is off).
void mmceArmGameIDTransport(void);
// Reset present MMCE cards (SD2PSX/MemCard PRO2) to default channel (Card 1 / Channel 1) and clear GameID.
// Called on non-game launches (Apps / Favorites) so homebrew doesn't inherit a per-game VMC.
int mmceReset(void);

#endif
