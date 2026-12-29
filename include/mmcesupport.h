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
// 1 when the pass just run on this MMCE page only read again lists that had failed to read, and they
// still failed on a card that is still in: it cannot have changed APPS (menuDeferredUpdate).
int mmceLastPassWasRetry(item_list_t *itemList);
void mmceEnumerateDevices(int forceReinit);
// Manual page activation queues the potentially blocking module load and card probe on the IO
// worker instead of running them on the menu thread.
int mmceQueueManualInit(item_list_t *itemList);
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
// neutrinoPath: on a Neutrino launch, its neutrino.elf. A card that holds it, its working directory or a
// VMC file on mcN: is not switched: Neutrino could not load them any more.
// vmcSlotMask bit N = "a -mcN Neutrino VMC arg is set for this launch": that slot's MC comes from
// the VMC FILE, so its physical card is NOT switched (pass 0 on OPL-core paths -- mcemu, unchanged).
// Neutrino image launches pass their extra arguments (even an empty string) so manual
// -mcN settings in either scope preserve explicit virtual-card ownership.
void mmceSendGameID(const char *startup, const char *neutrinoPath, int vmcSlotMask, const char *extraArgs = nullptr);
// Word offsets of the two VMC slots in mmce_mcemu_irx (nativeVmcSlotWord cache). MMCE and UDPFS share
// that image, so they share this cache: a launch writes over a slot's marker, and a later launch from
// the other device must still find the slot.
extern int mmceMcemuSlots[2];
// Arm the MMCE transport at menu/settings time for GameID.
void mmceArmGameIDTransport(void);
// Switch the MMCE cards back to their BootCard. Returns at once; a message on screen says how it went.
void mmceLoadBootCard(void);

#endif
