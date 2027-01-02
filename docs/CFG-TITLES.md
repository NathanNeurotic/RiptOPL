# CFG titles in game lists

Enable **Show CFG Titles in Game Lists** under **Settings → Library → Lists** to display each
game's `Title` from its per-game CFG. It is off by default. Save the setting to
retain it across restarts (`cfg_titles_in_lists=1` in `settings_riptopl.cfg`).

The setting changes list text, alphabetical sorting and the selected game's
title. It preserves the source filename, game ID, startup caption and launch
arguments. Missing, empty or invalid titles fall back to the existing name.
Apps, app Favorites and folder rows retain their names. Game Favorites resolve
the owning source's configuration; [RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)) badge prefixes remain.

**Rename** (Triangle, with Write Operations on) changes what the row shows. On a
row with a title it edits the `Title` in the game's CFG, and the file keeps its
name. On a row without one it renames the file, or gives the game a title where
the file cannot get another name: over UDPFS and HTTP, and for games on an APA
drive that are a partition of their own. To rename the file of a game with a
title, turn the setting off first or use the File Manager.

Titles must be valid UTF-8 without control characters. Leading/trailing spaces
and tabs are trimmed. Long titles are shortened at a character boundary to fit
the 128-byte title buffer. Glyph display depends on the selected font.

Title lookups run on the I/O worker. Rendering and sorting use cached results.
Large libraries can take longer to refresh.

On UDPFS, the PS1 title pass lists the shared `CFG` directory once. It checks
name-based titles first and uses known disc IDs for serial-based titles. If
the directory is missing or contains no serial filenames, the title pass skips
disc reads. An incomplete listing falls back to direct CFG lookups.

When a serial-based title is possible and the ID is unknown, the row can show
its filename while you browse. The loader checks one such game at a time
while the UDPFS list is idle and artwork has no pending requests. If titles
change, automatic sorting runs once at the end and keeps the selected game.
Artwork, Info and launch can still request individual disc IDs.

Changing the setting queues fresh device, HTTP and Favorites lists even when
automatic refresh is disabled. Turning it off restores names immediately.

This adapts original Open-PS2-Loader PR #932 at
`dea980ef4549de41dd1ee5e1261238a22da2080b` to the C++ GameSource API.
FontSystem now includes the separate optional `font_CJK.ttf` fallback from #917,
allowing game titles with CJK glyphs to display correctly when an optional font
file is placed in the settings home directory.

Host regressions execute the actual standard/RA cache, allocation failures,
UTF-8 cleanup, list sorting and settings refresh order. PS2 native builds, CI
packages and physical-console acceptance are separate validation boundaries.
