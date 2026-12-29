#ifndef __HDD_SUPPORT_H
#define __HDD_SUPPORT_H

#include "include/iosupport.h"
#include "include/hdd.h"

int hddEquipPopstarterBdmaFromCommon(int mode, char *diag, int diagSize);
// Hand visit() __common/POPS/, read only, when the HDD stack is already up (nothing is started for it).
// Returns what visit() returned, 0 when the folder could not be reached.
int hddVisitCommonPops(int (*visit)(const char *folder, void *arg), void *arg);
// Exact APA owner of a published PS1 row (string work under the GUI frame lock).
int hddPs1IdPartition(item_list_t *itemList, int id, char *out, int outSize);
// IO worker only: read a PS1 ID on its recorded partition using a read-only scratch mount.
int hddReadPs1RowId(const char *partition, const char *name, int kind, char *out, int outSize);

#define HDD_MODE_UPDATE_DELAY MENU_UPD_DELAY_NOUPDATE

#define HDL_GAME_NAME_MAX 64

// APA Partition
#define APA_IOCTL2_GETHEADER 0x6836

typedef struct
{
    char partition_name[APA_IDMAX + 1];
    char name[HDL_GAME_NAME_MAX + 1];
    char startup[8 + 1 + 3 + 1];
    u8 hdl_compat_flags;
    u8 ops2l_compat_flags;
    u8 dma_type;
    u8 dma_mode;
    u8 disctype;
    u32 layer_break;
    u32 start_sector;
    u32 total_size_in_kb;
} hdl_game_info_t;

#ifdef RETROACHIEVEMENTS
const hdl_game_info_t *hddRaHdlGame(item_list_t *itemList, int id);
#endif

typedef struct
{
    u32 count;
    hdl_game_info_t *games;
} hdl_games_list_t;

// HDD PS1/VCD sources: exact __.POPS / __.POPS0..9 containers (many named .VCD files) plus
// partition-installed PP.<name> / __.<name> games (one root IMAGE0.VCD). This is the sorted,
// deduped list of matching main PFS partitions enumerated from the APA partition table.
typedef struct
{
    int count;
    char (*names)[APA_IDMAX + 1]; // malloc'd labels, e.g. "__.POPS3", "PP.Game", "__.Hidden"
} hdd_pops_list_t;

typedef struct
{
    u32 start;
    u32 length;
} apa_subs;

#include "include/mcemu.h"
typedef struct
{
    int active;                 /* Activation flag */
    apa_subs parts[5];          /* Vmc file Apa partitions */
    pfs_blockinfo_t blocks[10]; /* Vmc file Pfs inode */
    int flags;                  /* Card flag */
    vmc_spec_t specs;           /* Card specifications */
} hdd_vmc_infos_t;

// hddGetFileBlockInfo() bound for a VMC: the inode's own segment plus the data segments copied
// into hdd_vmc_infos_t.blocks (number_data must stay below it).
#define HDD_VMC_MAP_ENTRIES 11

// Does a just-created card at this HDD path fit native mcemu's PFS block map, by the launch check's
// own test? 1 yes, 0 no (more pieces than the map holds), -1 cannot tell.
int hddVMCMapFits(const char *path);

typedef enum {
    HDD_LOADMODULES_STATUS_ERROR = -2,
    HDD_LOADMODULES_STATUS_UNK = -1,
    HDD_LOADMODULES_STATUS_NOERROR,
    HDD_LOADMODULES_STATUS_ALREADYLOADED,
    HDD_LOADMODULES_STATUS_BUSYLOADING,
    HDD_LOADMODULES_STATUS_COUNT,
} hdd_loadmodules_status;

// See hddLoadModulesReady() below the prototypes -- the single evaluate-once way to ask "is the ATA
// stack actually resident?". Callers used to test `hddLoadModules() >= 0`, which also accepted
// BUSYLOADING(2) -- returned for the whole session after a FAILED first load consumed the one-shot
// count -- so "nothing is loaded" read as success and the APA page sat silently empty under both
// Auto and Manual (Vapor). Pair with the retryable-failure change in hddLoadModules.

int hddCheck(void);
int hddGetSpace(u32 *totalSectors, u32 *freeSectors); // Drive Status: 0 when no formatted APA drive answers
void hddIopWasReset(void);                            // forget the module latches after an in-menu IOP reset
int hddIs48bit(void);
int hddSetTransferMode(int type, int mode);
void hddSetIdleTimeout(int timeout);
void hddSetIdleImmediate(void);
void hddFlushCache(void);
int hddGetHDLGamelist(hdl_games_list_t *game_list);
void hddFreeHDLGamelist(hdl_games_list_t *game_list);
// True for a one-game PP.<name> / __.<name> partition label, excluding the exact __.POPS[0-9]?
// container names. Matching is case-sensitive, like POPSTARTER's partition selector.
int hddIsPopsPartitionGame(const char *name);
// Enumerate the present classic-container and one-game APA/PFS partitions. Fills a sorted, deduped
// list; returns the count, 0 on a complete walk with none, or a negative error for an incomplete walk.
// Free via hddFreePopsPartitionList.
int hddGetPopsPartitionList(hdd_pops_list_t *list);
// Enumerate the APA/PFS partitions that may hold an Ember install: __.EMBER[0-9]? and nothing else.
// NOT __common -- that is the OPL data home and the partition POPSTARTER.ELF is loaded from, not a
// place any PS1 library lives. Same walk, same return contract and the same
// hddFreePopsPartitionList as the POPS list above -- the list type is a plain name array, not a
// POPS-specific one.
int hddGetEmberPartitionList(hdd_pops_list_t *list);
// Both lists above from ONE APA walk (each walk seeks to every partition header on the disk).
// Returns the POPS count, or a negative error (then neither list is filled).
int hddGetPs1PartitionLists(hdd_pops_list_t *pops, hdd_pops_list_t *ember);
void hddFreePopsPartitionList(hdd_pops_list_t *list);

// Drop the once-per-session HDD VCD list cache so the next VCD-view update re-walks the partitions.
// Needed only when a SCAN-TIME filter changes (gVcdFirstDiscOnly); view flips reuse the built list.
void hddVcdInvalidateCache(void);
// Explicit Refresh: the next PS2-list update walks the APA table instead of reusing the live list.
void hddRequestHdlRescan(void);

void hddInit(item_list_t *itemList);
item_list_t *hddGetObject(int initOnly);
int hddLoadModules(void);
// Non-acquiring residency check for short-lived probes. Unlike hddLoadModulesReady(), this does
// not increment the HDD module-use count.
int hddModulesAreLoaded(void);
// 1 for an APA+MBR hybrid ("APA-Jail", e.g. PSBBN Definitive): valid APA header plus a FAT/exFAT MBR
// partition beyond the APA reserved area. Read-only two-sector probe; needs the ATA stack loaded.
int hddIsApaMbrHybrid(void);

// Load (or confirm) the ATA stack and report residency, evaluating hddLoadModules EXACTLY ONCE.
// A function, not a macro taking the call as its argument: the earlier HDD_LOADMODULES_OK(
// hddLoadModules()) macro double-evaluated on any non-NOERROR first result -- and with the
// retryable-failure change, a FAILED load would have immediately re-run the whole load (second
// dev9 init + second error toast) inside one condition (CodeRabbit review of #241; vetted).
static inline int hddLoadModulesReady(void)
{
    int r = hddLoadModules();
    return r == HDD_LOADMODULES_STATUS_NOERROR || r == HDD_LOADMODULES_STATUS_ALREADYLOADED;
}
// Diagnostic wrapper used by the visible DEV9/ATAD/XHDD boot bracket. It preserves the exact
// hddLoadModulesReady() decision while enabling nested, source-level startup stages beneath it.
int hddDiagLoadModulesReady(void);
void hddLoadSupportModules(void);
// Mount the EXISTING APA data home only to read it: never creates __common/OPL/. For a look that may
// end in "not needed", such as the APA+exFAT hybrid boot deciding its settings home.
void hddInspectSupportHome(void);
// Unmount a data home that turned out not to be needed and forget it, so nothing reports it as OPL's
// partition. The next hddLoadSupportModules() rediscovers and mounts it as usual.
void hddReleaseSupportHome(void);
// Before an Ember handoff: when Ember's settings.txt sends Exit Game to an APA path, make sure ps2hdd
// and PS2FS are resident (no mount), so Ember can read that ELF through the IOP it inherits.
void hddPrepareEmberHandoff(const char *emberElf);

// Normal APA data-home choices surfaced by Settings -> Game Sources. POPS loose files remain
// separately owned by __common/POPS; this selector only controls OPL's regular data home.
enum {
    HDD_OPL_HOME_COMMON = 0,
    HDD_OPL_HOME_PLUS = 1,
};
int hddGetOplHomeSelection(void);
// Current live pfs0: data-home identity only; unlike hddGetOplHomeSelection(), this ignores a
// staged/committed next-boot selection. Returns HDD_OPL_HOME_* or -1 for a legacy/custom redirect.
int hddGetLiveOplHomeSelection(void);
// Resolve a relative file path inside the already-selected live APA data home. This may load/mount
// the normal HDD support stack, but never selects or mounts an arbitrary partition.
int hddResolveLiveOplDataPath(const char *relativePath, char *out, int outSize);
// A successfully saved selector applies on the next boot, while pfs0: intentionally remains on
// the current live data home. These helpers expose that next-home write target through pfs1:.
int hddOplHomeSelectionNeedsTargetSave(void);
int hddMountSelectedOplHome(char *prefix, int prefixLen);
void hddUnmountSelectedOplHome(void);
int hddCommitOplHomeSelection(void);
void hddDiscardOplHomeSelection(void);
int hddOplHomeSelectionPending(void);


void hddLaunchGame(item_list_t *itemList, int id, config_set_t *configSet);
int hddIsPresent();
int hddGetArtArchivePath(item_list_t *itemList, char *out, int outSize);

#endif
