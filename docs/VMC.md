# VMC creation and recovery

Virtual memory cards are file-backed PS2 save cards. Per-game VMC settings select the card name and slot; an existing card should be preserved rather than recreated as a first diagnostic. See [the VMC guide](https://nathanneurotic.github.io/RiptOPL/vmc.html) for configuration and supported devices.

## Failed creation versus layout warnings

Back up VMC/<name>.bin before deleting, resizing or recreating a card. Deletion removes its saves. A format/write error, unfinished progress or missing file is different from a completed card with a layout warning. Check destination path, write permission, free space and the device/server connection.

Changing the size of an existing VMC is refused without modifying the image. Back up its saves, then use the explicitly confirmed **Delete** action before creating a card of another size. An existing image with an invalid size is protected too. New card creation and reuse of a card at the requested size keep their existing behavior.

A full console restart can clear a stuck creation session, but does not change a file's disk fragmentation. A card in more pieces than the native core can map is not repaired by restarting; use **Rebuild** (below) instead. The native BDM creation path described below reserves one extent for a new card or reports failure; a new HDD (APA/PFS) card requests all of its space up front, and other creation paths still allocate incrementally.

Every build compiles the BDM filesystem module from `modules/bdm/bdmfs_fatfs` (`bdmfs_fatfs_fork` in `ps2.yaml`; provenance in its `ORIGIN.txt`) with a bounded FAT-chain walker, so there is no separate installer step. Failed reads, invalid links, early chain termination and cycles are refused rather than reported as a usable contiguous layout. The guarded walker validates mappings without relocating existing VMCs. The same rebuilt driver also provides the versioned reservation API used for new native BDM cards below.

Native OPL on FAT32/exFAT BDM storage maps a card in up to 64 pieces ([below](#fragmented-cards-on-bdm-storage)); do not bypass launch-time write guards. Native APA/PFS uses bounded inode/block mapping. MMCE uses a separate file-backed contract; unsupported layout queries are unknown, not proof of fragmentation.

Native launch warnings distinguish a card in too many pieces from a disk address the core cannot reach (past 128 GiB on an internal drive whose 48-bit support is not confirmed; no other limit), a layout that cannot be read or verified, and a PFS mapping that exceeds the native block-table limit. A read or mapping error is not proof of fragmentation. Rejected cards stay inactive; accepting the prompt uses the physical memory card in the named slot, and declining returns to the menu. Existing VMC files and saves are not modified by these checks.

Neutrino's BDM mapper supports multiple extents and shares a 64-fragment budget across the game and cards in the bundled runtime. If that combined count exceeds the limit, the prompt reports the current count and asks whether to skip the named VMC and use the physical memory card in that slot. Even a contiguous VMC can exceed the budget when the game already uses all 64 entries. Declining returns to the menu. Native OPL counts differently: the game and each card have a table of 64 pieces of their own. APA/PFS VMC backing is not available under bundled Neutrino. Record the selected core and exact failure stage.

Report card size/path, PS2 model, exact build, device, filesystem, VMC/PADEMU state, error text, and whether the same unchanged file works after restart. An already expanded Custom ELF path from older config save behavior must be re-entered after updating; repeated save/reload should preserve it after #885.

For historical source defects and validation limits, see the [creation/cancellation audit](VMC-AUDIT-2026-10-08.md). The Open-PS2-Loader fixes in [PR #889](https://github.com/NathanNeurotic/Open-PS2-Loader/pull/889) for a semaphore leak and core-aware creation warnings are merged. Console and device-specific validation remains separate from build and host-test results.

## Fragmented cards on BDM storage

*(From official Open-PS2-Loader [PR #1819](https://github.com/ps2homebrew/Open-PS2-Loader/pull/1819) by [darkladark (dnunezx)](https://github.com/dnunezx).)*

On FAT32 and exFAT the native core used to accept a card only when its file was one unbroken run of sectors. It now takes a list of up to 64 pieces for each card, so a card that was copied to a used drive normally works as it is. This covers every BDM device that takes a VMC: USB, MX4SIO, i.LINK, internal exFAT, UDPBD and UDPFS Image.

The memory-card emulator writes wherever that list says, so a launch checks it first. Each piece must hold sectors, lie where the core can reach, and share no sector with another piece, the other card or the game itself; together they must cover the whole card; and the file must be on the drive the game starts from. A card that fails is left out with one of the warnings above; Auto Loading shows none and starts the game with the physical memory card in that slot. In the game a page is looked up in the list, a write that crosses into the next piece is split there, and a page outside the card is refused. The same VMC chosen for both slots is used in slot 1 only.

The check knows only the files of that launch. On a damaged file system two files can share sectors, and then a save on the card, whether in one piece or many, can overwrite part of a file the launch never looked at. If a drive was unplugged or lost power during a write, let a PC check and repair it before you use a VMC on it.

The emulator takes about 1.8 KB more of the game's IOP memory than before whenever a BDM VMC is in use, fragmented or not.

[`test_vmc_fragments.py`](../.github/scripts/test_vmc_fragments.py) runs the real launch check and emulator code. It lays cards in 1, 7 and 64 pieces on FAT32 and exFAT images, reads, writes and erases pages through the emulator and checks that no other sector of the image changes; a card in 65 pieces is refused. The author of the original reports it working on a PS2. RiptOPL's version was tried in PCSX2: a game saved to a card in 64 pieces, and the saves came out right, byte for byte ([PR #884](https://github.com/NathanNeurotic/RiptOPL/pull/884)). **It is NOT TESTED on PS2 hardware.**

## New native BDM cards: contiguous reservation

Native BDM creation requests a private versioned capability from the bundled FAT driver before opening a destination. The driver must return the exact positive version token; an old driver's zero/default response is not success. The destination is opened exclusively as a new file, without truncation. A file that appears after the menu's absence check is preserved.

The driver enables FatFs `f_expand` and reserves the complete card allocation before formatting. Reservation does not initialize data: genvmc still writes every cluster and the complete card structures. Successful creation requires a synchronized, single-extent mapping; a failed final verification or close is reported as failure. Only this job's newly created incomplete file is removed on failure or cancellation.

This policy applies to native BDM card creation, including Favorites and automatic creation. Neutrino and non-BDM sources retain their existing allocation behavior. Existing cards are reused or rejected by the existing checks and are never relocated/reformatted by the allocation request. Unsupported drivers, unsupported sector sizes and unavailable contiguous space fail explicitly. Reservation and filesystem I/O can delay cancellation; power-loss recovery and damaged-media behavior require separate validation.

This allocation path was merged in Open-PS2-Loader [PR #994](https://github.com/NathanNeurotic/Open-PS2-Loader/pull/994). Host fault injection, disposable FAT32/exFAT image tests and native builds do not establish real-console save, reboot and load acceptance. The image fixture uses the pinned FatFs, runs the actual genvmc formatter and verifies its superblock/root directory across remount, also writes and reads every byte of a synthetic card, verifies create-new collision refusal, and rejects reservation when fragmented free space has no large enough contiguous run.

## New HDD cards: PFS reservation and map check

Native OPL maps a card on the HDD through a short PFS block table: the file's inode plus at most nine data segments. PFS grows a file one write at a time from small free runs, so on a used OPL partition a new card could land in more pieces than that table holds. A new HDD card (VMC dialog, Favorites, or automatic creation) therefore asks PFS for every zone of the card in one request before formatting, which takes the largest free runs first. The request is best effort: if PFS refuses it, the card is formatted as before. genvmc still writes every cluster; the reservation does not change the card's contents.

When creation finishes, the loader reads the new card's block map exactly as the launch check does. If it has more pieces than the native table holds, the message says so at once instead of at launch; the card is still kept, and Neutrino is unaffected. Free space on the OPL partition and create the card again, or copy a card in.

pfs0: is mounted write-back, so before either check reads a card's inode from the disk the loader commits the PFS cache. The inode must carry PFS's own magic and checksum; a sector PFS has not committed, or any read or sync failure, is reported as a layout that cannot be verified, and the card stays inactive. Nothing in these checks writes to APA; they read the inode and flush PFS metadata only. These checks never relocate a card; only the opt-in **Rebuild** below does, by copying it.

Host tests run the real formatter over a fake PFS file (one whole-card request before the first write, identical card bytes, refusal tolerated), the real inode reader against committed, uncommitted, foreign and edited sectors, and the launch and completion checks together. They do not establish real-console acceptance on a fragmented PFS partition.

## Rebuilding a card the native core cannot map

A card that already holds saves but is too fragmented for the native core (on BDM: more than 64 pieces; on the HDD: a PFS map longer than native mcemu holds) is skipped at launch. The per-game VMC dialog shows such a card as **Too fragmented for the native core** and offers a **Rebuild** button. It appears only for a valid 8/16/32/64 MB card on a BDM (FAT32/exFAT) or HDD source whose game uses the native core, and only when the layout check gives a definite answer; Neutrino maps cards its own way, and other stores cannot say how a card lies.

Rebuild asks for confirmation, then:

1. With the card in place, a `VMC/<name>.new` left beside it by an interrupted rebuild is deleted. No `.bak` is ever made; one left by an older build is not touched and does not block the rebuild.
2. genvmc creates `VMC/<name>.new` exclusively, with the same reservation a new card gets: on BDM the whole card as one extent through the versioned driver API (no room means the job stops at once); on the HDD every zone in one PIOCALLOC request, and here a refusal also stops the job.
3. genvmc copies every byte of the card into the copy, then reads both back and compares them byte for byte. On BDM the driver then confirms one extent.
4. The loader runs the launch's own layout check on the copy (BDM: its pieces fit the map and cover the card; HDD: the PFS map fits).
5. Only then does the copy take the card's name. On the HDD one rename replaces the card, and the PFS cache is committed after it. On FAT32 and exFAT a rename cannot replace a file, so the card is deleted and the copy renamed right after.

Until that last step the card is only ever opened read-only. On any failure or cancellation before it, only the `.new` file this rebuild created is removed, and the card is left as it was. Not enough unbroken free space for the temporary copy is reported as such, with nothing changed. The rebuild needs free space for one copy of the card while it runs and leaves nothing behind. A copy is removed only while the card is confirmed under its own name. If the rename fails after the card was deleted, the verified copy is kept as `VMC/<name>.new` and the dialog says so. If power is lost between the delete and the rename, `VMC/<name>.new` holds every save, and the loader gives it the card's name the next time it looks for the card. On the HDD, if PFS cannot commit the swap, the dialog says the change was not confirmed instead of reporting success.

Host tests run genvmc's real request, worker, copy and verify code and the loader's real start, layout check and swap over an in-memory filesystem with a fault at every step: reservation refusal, card read error, short copy write, copy reading back different, failed close, driver layout failure, a copy whose layout fails or cannot be checked, the card's removal and the rename each failing or reporting failure after it happened, a `.bak` or `.new` already present, an unreadable folder, and an abort during the copy and during the verify, on both BDM and PFS. A second test writes a card interleaved with other files on disposable FAT32 and exFAT images (pinned FatFs, the shipped fragment walker and allocation patch), confirms the launch check calls it fragmented, gets "not enough unbroken free space" with nothing changed while no 8 MiB run is free, then rebuilds it to one extent with identical bytes and no `.bak` left behind after a remount. None of this establishes real-console behaviour; the rebuild has not been run on hardware.

## Saves on a card

*(Credit: [akilluminati47](https://gitlab.com/akilluminati247). NOT TESTED on hardware yet.)*

The per-game VMC dialog has a **Saves** button for a card that exists. It opens a page that treats the card like a
folder:

- **On the card** lists the saves on the card by their titles, read from each save's `icon.sys`. A save without
  one is listed by its folder name. **Free** shows the card's free space.
- **In the folder** lists the save folders and `.psu` files in `SAVES/`, beside the card (for example
  `mass0:/VMC/SAVES/`). A `.psu` is listed by the save inside it, with **(PSU)** after its title.
- **Copy out** copies the picked save into `SAVES/<save folder>/` as plain files. The card is not changed. A
  folder of that name already in `SAVES/` is never overwritten.
- **Copy out as PSU** copies the picked save into one file, `SAVES/<save folder>.psu`, the single-file save
  that uLaunchELF, EMS and Apollo read and write. It is written to a `.tmp` file first and renamed only once
  whole. A `.psu` of that name already in `SAVES/` is never overwritten.
- **Copy in** copies the picked folder or `.psu` file from `SAVES/` onto the card as a new save. A save of that
  name already on the card is never overwritten. A save that does not fit is refused before anything is
  written, and so is a `.psu` that is cut short, names a file twice or uses a name a card cannot hold.
- **Delete** removes the picked save from the card after you confirm it.

Because `SAVES/` is shared by every card in that `VMC` folder, this is also how to move a save from one card to
another.

The card file is edited in place. Its size and its place on the drive never change, so a card the native core
can map stays mappable. The order of writes is chosen so an interrupted change can only leave unused space
marked as used, never a save that points at freed space:

- **Copy in** writes the save's data and its folder first, then the card's allocation table, and only then
  the entry that makes the save appear.
- **Delete** hides the save's entry first, and only then frees its space.

On the internal HDD each action is synced before the page reports it done.

A card image with ECC data, such as a PCSX2 `.ps2` file, can be listed and copied out, but it is never
changed here. With writes disabled in Settings, only listing is offered.

## Fragment-count diagnostics

When a native BDM VMC is in more than 64 pieces, the launch warning shows its
fragment count and asks whether to continue with the physical memory card in that
slot. The VMC remains disabled. Cancel stops the launch and shows recovery
advice: back up the VMC to a PC before removing and copying it back. Never delete
the only copy; recopying is not guaranteed to make a file contiguous.

Unknown layouts and out-of-range LBAs keep their own warnings. This does not
change Neutrino's separate VMC mapping. Adapted from belomaxorka/YAOPL
[c19eed08](https://github.com/yaopl/yaopl/commit/c19eed0850aed1ec30286f8448681043144b9d5c);
console validation remains pending.
