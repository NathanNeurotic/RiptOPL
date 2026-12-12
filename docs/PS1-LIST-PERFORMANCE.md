# PS1 list performance

The PS1 page (POPSTARTER `.VCD` and Ember game folders) now loads the way the PS2 page does.

## What the PS2 list does

The PS2 scan reads the `DVD/` and `CD/` folders once. Each file is a row. A new image is opened once to
read its game ID from `SYSTEM.CNF`, and the ID is kept in `games.bin`. Browsing never reads a disc.

An interrupted scan saves disc metadata in `games.part`. Even with Remember Game List enabled,
the next scan reads the directory and reuses those IDs. A complete scan updates `games.bin`
and removes the checkpoint after the write succeeds.

## What the PS1 list does now

- **`ps1ids.bin`.** Each device keeps `ps1ids.bin` at its root for POPS rows, and
  `EMBER/ps1ids.bin` for Ember rows. Each record holds the row name, the disc ID (or "none"), and for
  Ember the image kind (CUE, EXE or BIN). The scan uses cached IDs and publishes the rows before
  reading unknown discs. The file is written only when something changed, and a row
  that is gone from the folder is dropped. A missing or damaged file is simply rebuilt. A failed write
  costs nothing but a re-read next session. The separate filename preserves the rolling
  game list snapshot in `ps1games.bin` when switching between builds.
- **Numbered POPS folders** share the device cache during an idle slice. Each row keeps its own
  source folder so that a sorted list can alternate folders without reopening the cache.
- **Names that carry an ID are trusted**, as PS2 file names are: `SLUS_005.94.Crash.VCD` never reads
  its disc.
- **A disc with no ID** (homebrew, demos) is read on three scans, in case the device was busy, and then
  recorded as having none.
- **Ember folders are listed from the games folder listing.** A folder already in `EMBER/ps1ids.bin`
  is not opened again to check that it holds an image.
- **Artwork uses the ID cache.** Art (with PS1 Art Naming = GameID, the default), the caption and the CFG
  Titles pass use the IDs the scan settled. The selected row still asks for its ID once if the scan
  could not read it.
- **CFG Titles** lists the `CFG` folder once per pass and skips the rows that have no CFG file, instead
  of a failed open per row (two for a PS1 row with an ID).
- **Large libraries**: merging `POPS`, `POPS0`..`POPS9`, merging a UDPFS `.cue` with its `.VCD`, and
  hiding POPS/Ember duplicates each take one sort instead of a pairwise search.
- **Device folders** (`CFG`, `ART`, `THM`...) are created after one root listing, only where missing.

A new Ember folder still needs a directory probe to identify its image. Unknown IDs are queued
for idle time, up to 4096 at once. The worker checks for input, artwork, foreground work and
launches between reads. Each batch aims for 400 ms, though an individual read or cache write
can take longer. IDs and artwork can appear after the list. The APA HDD keeps its partition-based IDs and has no cache file.

## PS1 Art Naming

Settings > PS1 Art Naming: **GameID** (default) reads `ART/<ID>_COV.png` like a PS2 title, and the row
name only for a game whose ID is not known. **File/Folder Name** reads only the name. **Both** tries the
ID, then the name.
