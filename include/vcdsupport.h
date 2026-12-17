/*
  Copyright 2024, Open-PS2-Loader contributors
  Licenced under Academic Free License version 3.0
  Review OpenUsbLd README & LICENSE files for further details.

  VCD (PS1-via-POPSTARTER) support. Scans a device's POPS/ folder for *.VCD images and resolves
  the per-device POPSTARTER.ELF + the boot selector. RiptOPL surfaces these as a per-device
  "VCD view" (no separate page; no "PS1"/"POPS" wording in our UI). POPSTARTER.ELF is the only
  externally-named tool. Launch + the BDMA-module equip live elsewhere (system.c / opl.c).
*/

#ifndef __VCDSUPPORT_H
#define __VCDSUPPORT_H

#include "include/iosupport.h"
#include "include/supportbase.h" // base_game_info_t (for vcdFillGameList)
#include "include/opl.h"         // gPopstarterPath (sizes VcdSupport::customPopsFor_)

constexpr int VCD_NAME_MAX = 256; // VCD basename without ".VCD" (incl NUL); becomes the selector game name
constexpr int VCD_ID_MAX = 16;    // optional extracted PS1 disc ID, e.g. "SCUS_123.45"

// POPStarter access-type prefix, prepended to the selector .ELF token per device class.
#define VCD_PREFIX_MASS "XX." // USB / MX4SIO / iLink (local block devices)
#define VCD_PREFIX_SMB  "SB." // SMB / ETH (network)
#define VCD_PREFIX_HDD  ""    // HDD / pfs (deferred)

typedef struct
{
    char name[VCD_NAME_MAX]; // VCD basename WITHOUT ".VCD" (the POPSTARTER selector game name)
    u32 sizeMB;              // vcdScanDirRoot only (0 otherwise): the file size, read while mounted
    unsigned char folder;    // filesystem VCD: 0 = POPS, 1..10 = POPS0..9
    unsigned char cue;       // 1: listed from a UDPFS POPS/<name>.cue with no real .VCD beside it (#Format CUE)
} vcd_entry_t;


// Like vcdScanDir but scans `dirPath` DIRECTLY (no POPS/ subfolder) -- for the APA/PFS HDD where each
// __.POPS* partition holds its .VCD at the mounted root (e.g. dirPath = "pfs1:/"). Also fills each
// entry's sizeMB: the container is only mounted during the scan, so the info screen cannot stat later.
int vcdScanDirRoot(const char *dirPath, vcd_entry_t **outList);

// Extract a strict leading PS1 ID from "SXXX_NNN.NN.Title", "XX.SXXX_NNN.NN.Title" or the Lightspan
// "LSPNNNNN.NNN.Title" for same-folder CFG/art fallback. Returns the ID's length (11, or 12 for
// Lightspan) and writes it on success; otherwise returns 0 and writes an empty string.
int vcdExtractGameId(const char *name, char *idOut, int idSize);

// Strict one-game POPS HDD partition label PP.<DISC-ID>.POPS.<NAME>: returns the offset of <NAME>
// inside the label, or 0 when the label is not a strict PP-POPS partition. Pure string parsing.
int vcdPopsPartitionTitleOffset(const char *label);



// Which PS1 core a memo row belongs to (original #1049). The two libraries can hold the same display
// name (one game kept for both cores is the expected case), so the memo keys on name AND kind.
enum {
    PS1_ROW_VCD = 0, // POPSTARTER disc image, scanned from its POPS directory
    PS1_ROW_CUE      // Ember game folder, scanned from a device root (dir = devPrefix)
};

// METADATA key for art and CFG Title, for BOTH cores. Row identity does NOT change: launch, rename,
// Favourites and settings keys stay the row name.
//   ps1RowIdCached -- best id WITHOUT device IO: the disc-verified id when resolved, else the strict
//     filename parse (a PSBBN/BatchKit-style name supplies the id for free). 0 = unknown.
//   ps1RowIdRequest -- queue a background disc verify (the caption's one-slot worker). Call on the
//     render path; the answer lands in the memo and the next lookup upgrades. Never opens the image
//     synchronously, and verifies a parsed name too, so art matches the id the barcode reports.
int ps1RowIdCached(const char *name, int kind, char *idOut, int idSize, const char *sourceRoot = NULL);
void ps1RowIdRequest(const char *name, int kind, const char *sourceRoot = NULL, bool foreground = false);
//   ps1RowIdResolve -- read the disc id NOW for a row whose name carries none (memoised, hit and miss).
//     I/O thread only: the opt-in CFG Titles pass, so a CFG/<id>.cfg title shows from the first build.
//   Returns true if a tracked ID is still eligible for retry. A filesystem scanDir can restore a
//   missing memo for an already listed row without evicting another game's ID.
bool ps1RowIdResolve(const char *name, int kind, const char *sourceRoot = NULL, const char *scanDir = NULL);

// Ask for a settled PS1 row's id (kind: PS1_ROW_*) to be resolved off-thread for the caption (one
// queued resolve per row per session, memo-deduped, only under explicit ItemText demand; a name that
// already parses as an id costs nothing). Called per frame from the menu render path; the caption
// reads the answer back with ps1RowIdCached. sourceRoot keeps same-named rows on separate devices apart.
void vcdRequestDisplayId(const char *name, int kind, const char *sourceRoot = NULL);

// Forget every remembered id and scan directory, so swapped media is not described by the previous
// disc. Cheap: ids re-resolve lazily as rows are settled on.
void vcdInvalidateGameIds(void);
void vcdInvalidateBdmGameIds(void);

// Resolve only the final memory-card POPSTARTER.ELF tier. This performs no custom-path or
// game-device probing, so callers that already attempted those tiers can fall back without
// re-entering device/module bring-up under a teardown lock.
int vcdResolvePopstarterMcElf(char *out, int outSize);

// Resolve POPSTARTER.ELF in the normal order: custom path -> game device -> memory card.
int vcdResolvePopstarter(const char *devPrefix, char *out, int outSize);
// Describe the first intended lookup location for a failed launch diagnostic.
void vcdDescribePopstarterLookup(const char *devPrefix, char *out, int outSize);

// Build the POPSTARTER argv[0] selector "<devPrefix>POPS/<prefix><name>.ELF" into out.
void vcdBuildSelector(const char *devPrefix, const char *prefix, const char *name, char *out, int outSize);


// ---- PS1 list display --------------------------------------------------------------
// The view state itself lives in libview.h; ask libViewActive(mode) == LIB_VIEW_PS1. Note that one
// PS1 list holds BOTH cores' titles, so "is this page showing PS1" and "is this row a .VCD" are
// different questions -- the second is a property of the ROW (cueIsCueEntry, cuesupport.h).
//
// Sort/display key for a PS1 row's name: skips the leading game-ID prefix while gVcdHideGameId is
// on, so the visible order matches the visible text. Returns a pointer INTO `name`. Exported so the
// merged PS1 list sorts by exactly the rule the VCD-only scan always used -- one definition of it,
// not two that can drift apart.
const char *vcdSortKey(const char *name);
//
// Display-only: strip a leading PS1 game-ID prefix from a VCD list name when the gVcdHideGameId
// setting is on and `mode` is showing its VCD list; returns `text` unchanged otherwise. COSMETIC --
// the result is for on-screen text only, never for launch/art/favourites/config lookups.
const char *vcdDisplayName(int mode, const char *text);

// Mixed lists cannot infer a row's kind from the page mode. This row-aware form applies the same
// cosmetic prefix rule only when the selected/visible row resolves to LIB_VIEW_PS1. It leaves
// PS2, APPS, PS1ELF and folder rows unchanged; callers remain responsible for passing only
// launchable rows.
const char *vcdDisplayNameForRow(item_list_t *itemList, int id, const char *text);

// Fill a base_game_info_t list (memalign'd like sbReadList; frees *outGames first) from
// <devPrefix>POPS and POPS0..9. Returns the count. name/startup = VCD basename without extension.
// knownPops is a complete same-pass root listing (bit 0 POPS, bits 1..10 POPS0..9), or -1 to discover.
int vcdFillGameList(const char *devPrefix, base_game_info_t **outGames, int knownPops = -1);
// Rename one VCD in a device's POPS/ directory. The old entry is matched with the exact filename
// spelling returned by the scan, so case-sensitive PFS/SMB filesystems retain their extension case.
// Returns 0 on success; no list ownership is changed here.
int vcdRenameFile(const char *devPrefix, const char *oldName, const char *newName, int folder = 0);
// Compose the exact POPS/POPS0..9 directory for a scanned row. No device IO.
int vcdBuildPopsDir(const char *root, int folder, char *out, int outSize);
// Build a path to a scanned VCD (or its save directory, with ext = ""). No device IO.
int vcdBuildGamePath(const char *root, const char *name, int folder, const char *ext, char *out, int outSize);
// Find the scanned row on its PS1 source, or -1 if the row is unavailable.
int vcdFolderForGame(item_list_t *source, const char *name);
// On-demand fallback for name-addressed launches/checks without a scanned row. No runtime changes.
int vcdLocateGameFolder(const char *root, const char *name);
int vcdLaunchGameFolder(item_list_t *source, const char *root, const char *name);
// As vcdRenameFile, but `dirPath` is already the directory containing the VCD (APA/PFS pooled
// partitions use their mounted root, rather than a POPS/ child).
int vcdRenameFileInDir(const char *dirPath, const char *oldName, const char *newName);
// #118: 1 if a .VCD filename is disc 2+ of a multi-disc PS1 set ("(Disc N)"/"(CD N)"/"(Disk N)", N>=2,
// case-insensitive). Callers hide it from the device lists when gVcdFirstDiscOnly is on.
int vcdIsHiddenDisc(const char *name);

// ---- safe memory-card copy (free-space gated) -------------------------------------
// Used by the BDMA/SMB module equip + the POPSTARTER config writers so a full or interrupted
// write can never wreck the card. Every write onto mc?:/POPSTARTER/ must go through these.

// Room for `needBytes` (+ safety margin) on `path`'s card? 1 = yes, 0 = no, -1 = not an MC / can't tell.
int vcdMcHasSpace(const char *path, int needBytes);
// Write a buffer to dstPath under the same gate: 0 ok, -2 MC too full, -3 IO error (partial removed).
int vcdSafeWriteFile(const char *dstPath, const void *buf, int len);

// ---- BDMA (BDMAssault exFAT driver) equip -----------------------------------------
// "BDMA MODE": which block-device driver variant POPStarter loads from mc?:/POPSTARTER/.
enum {
    VCD_BDMA_FAT32 = 0, // none -- remove the exFAT modules (POPStarter's built-in FAT32 driver)
    VCD_BDMA_USBEXFAT,  // USB exFAT
    VCD_BDMA_MX4SIO,    // MX4SIO exFAT
    VCD_BDMA_MMCE,      // MMCE exFAT
    VCD_BDMA_ATA,       // internal ATA HDD exFAT (BDMAssault)
    VCD_BDMA_ILINK,     // iLink / IEEE 1394 (appended so persisted mode values stay stable)
    VCD_BDMA_UDPFS,     // UDPFS serves all mass: files, including VMC writes
    VCD_BDMA_MODE_COUNT
};
// "BDMA SOURCE": which device holds the user-provided variant files in its POPS/ folder. The equip
// resolves each BDM source to the mounted device whose DRIVER matches (USB / MX4SIO / internal-ATA-HDD / iLink),
// reading from that device's mounted filesystem root -- so they are differentiated, not blindly scanned. New values
// are APPENDED so persisted gBdmaSource ints stay stable.
enum {
    VCD_BDMA_SRC_USB = 0, // BDM "usb" driver
    VCD_BDMA_SRC_MX4SIO,  // BDM "mx4sio"/sdc driver
    VCD_BDMA_SRC_MMCE,    // mmce0-1
    VCD_BDMA_SRC_HDD,     // internal exFAT HDD, BDM "ata" driver
    VCD_BDMA_SRC_ILINK,   // BDM "ilink" driver (appended so persisted source values stay stable)
    VCD_BDMA_SRC_COUNT
};
// Equip the chosen variant (copy from SOURCE's POPS/, or remove for FAT32) + write the marker.
//   0 ok, -1 bad args, -2 MC too full, -3 IO error, -4 = no source variant files in any seek-path
//   device's POPS/ folder. BDMA pairs are loose release/device files and are never embedded in the ELF.
// On -4, if diag != NULL it is filled with a human-readable summary (needed files + which source
// devices were actually mounted) so the failure can be shown on screen / screenshotted to diagnose.
// This is the Settings page's manual equip: it installs the first pair it finds, whatever its size.
// A launch equip installs only the pair this release ships, and returns -5 (copying nothing) when
// the seek path holds only another release's pair.
int vcdEquipBdma(int source, int mode, char *diag, int diagSize);
// Read the equipped variant from mc?:/POPSTARTER/bdma_config.txt (VCD_BDMA_FAT32 if absent).
int vcdReadBdmaMode(void);
// Marked or matching unmarked driver pair, required for network VCD handoff.
int vcdBdmaLaunchReady(int mode);
// Auto-equip the BDMA variant matching the game's device (source/mode) before a VCD launch.
// Local launches keep best-effort preparation; UDPFS callers require vcdBdmaLaunchReady before handoff.
void vcdEnsureBdmaForLaunch(int source, int mode);
// Explicit per-launch USB mode pick (the fat32/exFAT dialog on USB VCD launches).
// BDMA prep is card preparation, never a POPSTARTER launch gate: failure toasts in passing, never blocks.
void vcdApplyUsbModeForLaunch(int mode);

// Install POPSTARTER's missing MC-side externals from the VCD device's direct POPS/ folder.
// Existing card files always win. This copies only the SMB/utility IRX, .icn and icon.sys files;
// IPCONFIG.DAT, SMBCONFIG.DAT and bdma_config.txt remain owned by their dedicated settings flows.
// Returns 0 when every file was already present or copied, otherwise the first copy error (-1/-2/-3).
int vcdInstallPopstarterMc(const char *devPrefix);


// ---- POPStarter network files (IPCONFIG.DAT / SMBCONFIG.DAT) --------------------------------
// POPSLoader-parity flow: READ existing values when available, otherwise stay blank until the
// user explicitly enters or imports values. Absence means "unknown/unconfigured", never "use
// OPL defaults". The resolver evaluates mc0:/POPSTARTER and mc1:/POPSTARTER as complete homes:
// a valid complete home wins (mc0 then mc1), then an existing partial or invalid home (so it can
// be repaired rather than shadowed), then an available card for first setup. Callers keep the
// selected home for validation, generation and launch preparation.
//
// Formats (POPStarter):
//   IPCONFIG.DAT: one line "<PS2 IP> <NETMASK> <GATEWAY>"; a BLANK file = DHCP. The file should
//                 exist even for DHCP -- it is never deleted, only overwritten/created.
//   SMBCONFIG.DAT: line 1 "<SERVER IP>[:PORT] <SHARE NAME>" (port optional, default 445),
//                 line 2 username, line 3 plain-text password; empty lines 2/3 = guest.
typedef struct
{
    int smbExists; // SMBCONFIG.DAT was found (smbDir names where)
    int ipExists;  // IPCONFIG.DAT was found (ipDir names where)
    int ipDhcp;    // 1 = DHCP (file blank or absent); 0 = static triple below is valid
    int smbInvalid;
    int ipInvalid;
    int homeAvailable;
    int ps2Ip[4];
    int ps2Mask[4];
    int ps2Gw[4];
    int smbIp[4];
    int smbPort; // 0 or 445 = default (written bare, no ":PORT")
    char smbShare[32];
    char smbUser[32];
    char smbPass[32];
    char smbDir[96];    // dir SMBCONFIG.DAT was read from ("" when absent)
    char ipDir[96];     // dir IPCONFIG.DAT was read from ("" when absent)
    char createDir[96]; // selected home where files that do not exist yet get created
    char home[96];      // resolved POPSTARTER home used by this configuration
} vcd_popsnet_t;

// Scan the candidate dirs and fill *out. Absence of both files is DATA (all fields blank, the
// exists-flags 0, ipDhcp 1), not an error. Invalid file contents set ipInvalid/smbInvalid and
// remain user-editable. Returns 0, or -3 on a genuine mid-read IO error.
int vcdReadPopstarterNet(vcd_popsnet_t *out);

typedef enum {
    VCD_POPSNET_SMB_IMPORT_OK = 0,
    VCD_POPSNET_SMB_IMPORT_NOT_CONNECTED = 1,
    VCD_POPSNET_SMB_IMPORT_NOT_FOUND = 2,
} vcd_popsnet_smb_import_t;

// Read (never write) POPS/IPCONFIG.DAT and POPS/SMBCONFIG.DAT from the active mounted SMB share.
// This does not connect SMB or use OPL's own saved network fields. Both files must pass the same
// strict parser/validation as local POPSTARTER configuration before values are returned.
vcd_popsnet_smb_import_t vcdReadPopstarterNetFromSmb(vcd_popsnet_t *out);

// Change detection vs the read-time snapshot, for the save matrix: bit 0 = SMB fields differ,
// bit 1 = IP fields differ. Compares semantic content only (never the dirs/exists flags).
int vcdPopsNetChanged(const vcd_popsnet_t *orig, const vcd_popsnet_t *cur);

// Validate values before a Settings-editor replacement. DHCP is a valid IPCONFIG.DAT value; a
// non-DHCP write requires a complete static triple and SMB requires a usable numeric host/share.
int vcdPopsNetValuesValid(const vcd_popsnet_t *cfg, int validateSmb, int validateIp);

// Write SMBCONFIG.DAT (writeSmb) and/or IPCONFIG.DAT (writeIp) at the resolved home. A DHCP
// ipconfig is written BLANK -- the file must exist either way. Returns 0, -2/-3 for card/IO
// failure, or -4 when the requested values are invalid.
int vcdWritePopstarterNetFiles(const vcd_popsnet_t *cfg, int writeSmb, int writeIp);

// Explicit readable POPS folder (including a temporarily mounted APA __common).
// A launch equip: only the pair this release ships is installed (-5 when that folder holds another
// release's).
int vcdEquipBdmaFromPops(const char *popsDir, int mode, char *diag, int diagSize);

// UDPFS Assault reads optional DAT files from mc0:/SYS-CONF/, then mc1:/SYS-CONF/.
typedef struct
{
    int ps2Ip[4], mask[4], gateway[4], server[4]; // server 0.0.0.0 = broadcast discovery
    int ipExists, serverExists, invalid;
    char home[96];
} vcd_pops_udpfs_t;
int vcdReadPopsUdpfsNet(vcd_pops_udpfs_t *out);
int vcdPopsUdpfsNetValid(const vcd_pops_udpfs_t *cfg);
int vcdWritePopsUdpfsNet(const vcd_pops_udpfs_t *cfg);
// UDPFS Assault's optional mc?:/POPSTARTER/PATHMAP.INI: bit 0 GAMEID_DIR, 1 DISCS_DIR, 2 CHEATS_WS.
// Read returns the bits the driver would see (0 without the file) or -3; write changes only those
// keys' lines, keeps the rest, writes nothing when the bits are already set, and returns 0, -2 card
// full, -3 IO / unreadable file / no POPSTARTER folder, or -4 when the file would pass 512 bytes.
#define VCD_PATHMAP_KEYS 3
#define VCD_PATHMAP_MAX  512
int vcdReadPopsPathmap(void);
int vcdWritePopsPathmap(int bits);
// Copy optional game-device POPS/*.DAT only when absent from both cards.
int vcdInstallPopsUdpfsNet(const char *popsDir);
// Before a UDPFS launch: the files above must suit the network RiptOPL is on (its own PS2 address, netmask and
// gateway) and not name another server than the one it is connected to (0.0.0.0 = unknown, not compared), or the
// driver never reaches the server. Asks before changing them; 0 stops the launch.
int vcdConfirmPopsUdpfsNet(const int ip[4], const int mask[4], const int gateway[4], const int server[4]);

// ---- POPStarter SMB auto-provisioning (RiptOPL launch helper) ----
// Ensures the two required network files for SMB VCD launches exist at the validated resolved
// POPSTARTER home. Existing valid files are preserved; only a missing peer is generated from the
// current RiptOPL network/SMB globals when derivable. DHCP / missing static PS2 triple ->
// NEED_STATIC (no bogus file). Malformed/unusable existing files -> INVALID.
typedef enum {
    VCD_POPSNET_READY = 0,       // both DAT files exist, or were successfully created
    VCD_POPSNET_NEED_STATIC = 1, // missing file requires static PS2 IP / mask / gateway or resolved SMB IP
    VCD_POPSNET_IO_ERROR = 2,    // MC full (-2) or IO error (-3) - partial removed
    VCD_POPSNET_INVALID = 3,     // SMB share/IP etc invalid and not derivable
    VCD_POPSNET_SMB_MISSING = 4, // required SMB IRX modules not present on MC
    VCD_POPSNET_CANCELLED = 5    // the user backed out of the SMBv1 notice; no launch, no further box
} vcd_popsnet_ensure_t;

// Shared SMB POPSTARTER preparation for both ETH VCD and APPS SB.*.ELF launches.
// Resolves one MC home, installs missing MC support there from smbPrefix (ethPrefix), verifies
// the SMB modules there, and ensures its *.DAT files. Returns VCD_POPSNET_READY on success.
vcd_popsnet_ensure_t vcdPreparePopstarterSmbLaunch(const char *smbPrefix);

// Render the RetroGEM Game ID optical barcode immediately prior to a POPStarter VCD launch.
void vcdPrepareRetroGemBarcode(const char *vcdPath);

// POPS/MODULE_9.IRX left by an RA launch (rapops): 0 absent or removed, -1 the user's own module
// (never touched), -2 cannot tell or cannot remove. vcdConfirmCleanLaunch asks before an ordinary
// launch whether to delete RiptOPL's; 0 means the user cancelled the launch.
int vcdRemoveRaModule(const char *root);
int vcdConfirmCleanLaunch(const char *root);
// POPSTARTER needs Sony's emulator beside the game in <root>POPS/: POPS_IOX.PAK, plus POPS.PAK or
// POPS.ELF (with IOPRP252.IMG). Without them the launch is a black screen and then the browser, so ask
// first, naming what is missing. Returns 1 to go on (files present, or the user launches anyway).
int vcdConfirmPopsFiles(const char *root);

// ---- module runtime state -------------------------------------------------------------
// The one VcdSupport instance (src/sources/vcdsupport.cpp) owns the mutable state this module keeps
// between calls: the session disc-id memo + the single async resolve-request slot (issue #380) and
// the remembered tier-1 custom POPSTARTER.ELF resolution. Everything else here is stateless
// scanning/parsing/equip work and stays behind the free functions above, reaching the state
// through gVcdSupport.
struct vcd_id_memo; // memo entry node, defined in vcdsupport.cpp (flexible-array name)

class VcdSupport
{
public:
    // ---- disc-id memo + async resolve slot (#380) ----
    // Scan-side hook: remember which directory a scanned PS1 row lives in (STRING WORK ONLY -- the
    // scan path must never touch the device). A .VCD row passes its directory, a .CUE row the device
    // root (PS1_ROW_CUE).
    void noteScanDir(const char *name, const char *dirPath, int kind = PS1_ROW_VCD, bool recoverSelected = false, unsigned int recoveryEpoch = 0);
    // Forget every remembered id and scan directory, so swapped media is not described by the
    // previous disc. Cheap: ids re-resolve lazily as rows are settled on.
    void invalidateGameIds(bool bdmOnly = false);
    // Render-thread half: returns the ALREADY-resolved id from the memo, 0 if not yet resolved.
    // Never touches the device, never queues -- safe to call every frame.
    // Ask for a row's id to be resolved off-thread (one queued resolve per row per session,
    // memo-deduped). A cold memo with a request already in flight is a no-op. verifyParsedName=0
    // keeps the caption's zero-IO contract for well-named rows; the metadata path passes 1.
    bool requestRowId(const char *name, int kind, int verifyParsedName, const char *sourceRoot = NULL, bool foreground = false, const char *selectedDir = NULL);
    // Memo hit or free filename parse, never device IO. Detailed art status: -2 untracked
    // (eligible for selected recovery), -1 terminal absence, 0 pending, 1 known.
    // Existing metadata callers retain the 0/1 result.
    int rowIdCached(const char *name, int kind, char *idOut, int idSize, const char *sourceRoot = NULL, bool reportUnavailable = false);
    // The device IO behind the memo: resolves one row's disc id, memoizing hit AND miss. I/O thread
    // only (the queued resolve, and ps1RowIdResolve for the CFG Titles pass).
    int resolveRowId(const char *name, int kind, char *idOut, int idSize, const char *sourceRoot = NULL);

    // ---- tier-1 custom POPSTARTER.ELF cache ----
    // Resolve gPopstarterPath to a file, remembering the value last resolved and the file it
    // resolved to ("" on a miss). vcdEquipBdma's pre-probe reads the cache beside this.
    const char *resolveCustomPopstarter();

    // Equip the chosen BDMA variant (copy from SOURCE's POPS/, or remove for FAT32) + write the
    // marker. Reads the custom cache above for the adaptive seek-order pre-probe.
    int equipBdma(int source, int mode, char *diag, int diagSize, const char *popsDir = NULL, int shippedOnly = 0);

private:
    // The io-worker body behind requestDisplayId; ioPutRequest(IO_CUSTOM_SIMPLEACTION, ...) takes
    // a plain function pointer, so the request is handed in through this static thunk.
    static void resolveQueuedDisplayIdThunk();
    void resolveQueuedDisplayId();
    struct vcd_id_memo *idMemoFind(const char *name, int kind, const char *sourceRoot = NULL);

    static constexpr unsigned int MemoBuckets = 128;
    static unsigned int memoBucket(const char *name);
    // Separate massN: media so hotplug can detach its whole list in constant
    // time under the interrupt guard. Both tables share one 512-row budget.
    struct IdTable
    {
        struct vcd_id_memo *buckets[MemoBuckets] = {};
        struct vcd_id_memo *head = NULL;
        struct vcd_id_memo **append = &head;
        unsigned int epoch = 0;
        int count = 0;
    };
    IdTable massIds_, otherIds_;
    unsigned int insertionOrder_ = 0;
    IdTable &idsFor(const char *root);
    unsigned int recoverRetryFrame_ = 0;               // allocation/enqueue failure backoff
    unsigned int bgmDeferredFocus_ = 0;                // selection whose ID read already yielded to BGM once
    bool idReqRecover_ = false;                        // selected row supplied its own exact scan directory
    char idReqName_[256] = {};                         // one-slot request: the GUI writes it, the io worker reads + clears
    char idReqRoot_[256] = {};                         // the queued row's source root: same names on two cards stay apart
    volatile int idReqPending_ = 0;                    // DIntr/EIntr-guarded, like the SFX dispatch ring
    unsigned int idReqForegroundEpoch_ = 0;            // nonzero only for the selected artwork dependency
    volatile unsigned char idReqKind_ = PS1_ROW_VCD;   // the queued row's core: same-named rows never cross
    char customPopsFor_[sizeof(gPopstarterPath)] = {}; // gPopstarterPath value the cache resolved for
    char customPopsElf_[256] = {};                     // the file it resolved to ("" on a miss)
};

extern VcdSupport gVcdSupport;

#endif
