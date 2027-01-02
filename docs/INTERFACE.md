# Interface behaviours

Menu behaviours that are configured from *Settings* but need more than a one-line description:
the language page, theme views, menu video modes, folder browsing, the parental lock, and the audio system.

For the button map, see [CONTROLS.md](CONTROLS.md).

---

## Language

**Settings → System → Language** holds the one menu-language picker and the **OSD Defaults** action. The picker
changes RiptOPL's interface. OSD Defaults opens the editor for the console language, screen size and
video mode the OPL core passes to games; it changes neither the menu language nor the console's own
OSDSYS settings. Per-game overrides stay in each game's settings, and leaving the global editor no longer
hides them. Back and L1/R1 keep edits for the session; **Save Changes** keeps them after a restart. See
[Languages](LANGUAGES.md) for installing translation files and fonts.

---

## Theme selection

**Settings → Theme & Artwork → Theme → Theme** picks the theme: `<OPL>` or a disk theme from `THM/`, a `thm_<Name>` folder
or one `thm_<Name>.tar` file (see [Theme engine](THEME_ENGINE.md), one-file themes).
**Theme View** picks how it draws your games: **List**, **Coverflow (3)** or **Coverflow (5)** (the
centered carousel with 3 or 5 covers), **PSBBN Flow** (the PSBBN Definitive Project Game Collection look) or **Grid** (rows and columns of
covers; Up/Down move one row). `<OPL>` offers all of them; a disk
theme offers the views its author declared (both Coverflow entries when it has a Coverflow view), and shows its default view for any other pick. **Default**
uses the theme's own default. Holding **L3** for half a second on the main page switches to the next
view the theme offers, in the order List, Coverflow (3), Coverflow (5), PSBBN Flow, Grid, Grid (7x2), without
opening the settings. Apply and save to retain the choice. Fresh
configurations start with `<OPL>` in the List view, 4:3 and Auto video mode; theme, view and aspect are
separate settings. A configuration that saved the former `<Coverflow>` or `<PSBBN Flow>` theme loads
`<OPL>` with that view, and the next save writes `<OPL>` plus `theme_view=`. The two Coverflow entries are saved as `theme_view=coverflow` plus
`coverflow_count=3` or `5`, the keys earlier builds used, so an older configuration keeps its count
and the Layout Settings page no longer has a Cover Count row.

**Settings → Library → Lists → Library** picks **Pages** (every device keeps its own tab) or **All Games
List** (one page with the games of every started device; see [Game library](GAME-LIBRARY.md#all-games-list)).
It works with every view and is saved as `all_games`.

**Alternate Background** shows the theme's second background when its author gave one
(`alt=` in `conf_theme.cfg`; idea: [KrahJohlito](https://github.com/KrahJohlito)), so one theme can ship two looks. It is Off on fresh
configurations and saved as `theme_alt_bg=1`. A theme without `alt=` looks the same either way, and only
a theme with `alt=` is reloaded when the setting changes. Per-game background art still wins over the
theme's picture while a game is selected. See
[THEME_ENGINE.md, Alternate background](THEME_ENGINE.md#alternate-background-alt--this-fork).

**Boot Theme Wait** (Settings → Theme & Artwork → Theme) is how many seconds (0 to 10) the start-up screen waits
for your saved theme while the drive that holds it is still starting up, so the built-in theme does not show
for a moment first. It is Off (0) on fresh configurations: the menu opens right away and the saved theme
replaces the built-in one as soon as its drive is up. Saved as `boot_theme_wait`; 6 is the old fixed wait.

**User Wallpaper** draws your own picture behind the main pages (games, apps,
PS1 and Favourites) in any theme, the built-in one included (requested by Berion). Put it beside
`settings_riptopl.cfg`, in the folder your settings are saved in, named `wallpaper.png` (for example
`mc0:/OPL/wallpaper.png`). It must be a PNG of at most 512 x 512 pixels with an 8-bit (256 colour) palette; it is
stretched to the screen like a theme background. The built-in theme uses the wallpaper in place of
its default PSBBN background. Disk themes keep all their pictures, so one that lays an
opaque full-screen picture over its background still hides the wallpaper. Anything else, or no file, keeps the theme's background
and a message says why. The info pages keep the theme's own background, and per-game background art
(Background Art) still wins while a game is selected. It is Off on fresh configurations and saved as
`wallpaper=1`; changing it reloads the theme. *Not yet tested on hardware.*

**Ambient Effects** (Settings → Theme & Artwork → Background) draws a seamless 24-second crystal light
scene over the built-in PSBBN backdrop and per-game background art, and over the Start menu, settings
and dialog plasma. Foreground elements stay above the effect. Launching a game or app adds a 0.7-second
convergence before the fade. **Off** keeps the static backdrops and original fade. On by default and
saved as `ambient_effects=1`.

In the flow views, Left/Right browse covers. Coverflow shows devices in a left vertical list and
Up/Down switches them immediately; PSBBN Flow keeps its existing device navigation. Grid wraps between
its first and last rows, and its device sidebar separates the highlighted device from the active page:
Up/Down highlights, Cross or Right activates an inactive device, and Circle returns without activating it.
L1/R1 move 2 titles in Coverflow (3), 4 in Coverflow (5) and 1 in PSBBN Flow; List and Grid use page jumps. R3 toggles Favorite. See [Controls](CONTROLS.md).
**Layout Settings** tunes the `Coverflow` renderer; PSBBN Flow uses its fixed layout and
25-frame glide. All four views share the editable palette, artwork and audio settings.
Theme authors declare views with `views=` and `<view>.` blocks; see the
[Theme Engine reference](THEME_ENGINE.md#views-multi-view-themes--this-fork). Idea and design: [KrahJohlito](https://github.com/KrahJohlito).

---

## Menu font size

**Settings → Display → Text → Font Size.** Choose from **50% through 150% in 5% increments**
(21 settings). **100%** is the default, based on 17-pixel menu text. Each percentage scales the
standard size to the nearest whole pixel; adjacent percentages may therefore render identically
where both round to the same pixel size.

The change previews immediately and is saved as a percentage (`font_size=105`, for example).
Older saved values are migrated automatically: **Small (0) → 90%** (15px),
**Default (1) → 100%** (17px), **Large (2) → 110%** (19px). Standard menu text,
translated UI, and the `font_CJK.ttf` fallback follow the setting, with list-row and dialog
spacing recalculated. Explicit custom-theme point sizes stay unchanged.

---

## Button glyphs

**Settings → Theme & Artwork → Theme → Button Glyphs.** Choose **Theme**, **Built-in**, **Standard** or **White**. A fresh install starts on **White**; a choice already saved is kept.

These are the button pictures in the hint bar. **Theme** uses the theme's own glyphs, or the set its
`glyph_set` key names. Each of the other choices replaces the glyphs on every theme. **Built-in** is the
built-in set. **Standard** and **White** are additional built-in glyph sets (credit: [akilluminati47](https://gitlab.com/akilluminati247)). The change shows on the next frame and is saved with your settings. Theme authors can find the
`glyph_set` key and the hint bar keys in the [Theme Engine reference](THEME_ENGINE.md#button-hints-and-glyphs).

*Not yet tested on hardware.*

---

## Show Legend

**Settings → Display → Text → Show Legend** (requested by Berion). **Off** hides the button
legend at the bottom of the menu and of the game info page in every theme; the buttons keep working. **On**,
the default, draws it as the theme lays it out (its `hints_*` keys). The change shows on the next frame and is
saved as `show_legend=0`. *Not yet tested on hardware.*

---

## List Title and Description

**Settings → Theme & Artwork → Theme → List Title and Description.** Choose **Theme**, **On** or **Off**.

Some themes show the `Title` and `Description` from each game's CFG beside the game list. **Theme**, the
default, shows them the way the theme sets them, and a theme can leave them off its list pages with
`list_cfg_text=0`. **On** shows them even then. **Off** hides them on every theme. The game info page shows
them either way. The names in the list itself follow [Show CFG Titles in Game Lists](CFG-TITLES.md)
instead. The change shows on the next frame and is saved with your settings (`list_cfg_text` in
`settings_riptopl.cfg`). Use **On** to show CFG text on layouts that support it.

Credit: [akilluminati47](https://gitlab.com/akilluminati247). Theme authors can find the `list_cfg_text` key in the
[Theme Engine reference](THEME_ENGINE.md#other-global-keys).

*Not yet tested on hardware.*

---

## Menu video modes

**Settings → Display → Screen → Video Mode** sets the signal the **menu** uses. Games are not affected; they
use their own mode, or GSM, described in [GSM.md](GSM.md). After a change, **hold** Accept to keep the new
mode; a tap does nothing, and Back or 10 seconds goes back to the old one (see
[Keeping a new video mode](CONTROLS.md#keeping-a-new-video-mode)). Holding **Triangle + Cross** at
boot forces 480p and **Triangle + Circle** forces Auto, for a screen that shows nothing.

| Entries | What they are |
| --- | --- |
| **Auto** | The console's own region mode (NTSC 640x448i or PAL 640x512i). The default. |
| PAL 640x512i, NTSC 640x448i | The standard interlaced modes. |
| EDTV 640x448p, EDTV 640x512p, VGA 640x480p | Progressive modes; they need component or VGA (composite shows no picture). |
| PAL 704x576i, NTSC 704x480i, EDTV 704x480p, EDTV 704x576p (HIRES) | Sharper 704-wide modes. The interlaced ones draw the menu inside a 4:3 safe area with the same margins as the 640-wide modes, so a 4:3 CRT does not cut it off. |
| HDTV 1280x720p, HDTV 1920x1080i (HIRES) | HD modes for component or HDMI; always drawn as 16:9, whatever the Widescreen setting. |
| PAL 640x256p, NTSC 640x224p | Low-resolution progressive (240p-style) modes, for CRTs and scalers that prefer them. |
| PAL 640x512i, NTSC 640x448i (FLICKER-FREE) | The same interlaced signal, but both fields show the same lines, so thin lines and font edges stop flickering on a CRT, at the cost of half the vertical detail. |
| NTSC 704x480i (HIRES, 448 lines) | NTSC 704x480i with the menu kept in the 640x448 area, for a CRT that still hides the top or bottom of the 480-line mode. |
| PAL 704x576i, NTSC 704x480i, NTSC 704x480i 448 lines (HIRES, FLICKER FILTER) | The three interlaced HIRES modes with each line shown half-and-half with the line below it, which calms interlace flicker while keeping the full vertical resolution. |

The list keeps its order across versions (new modes are added at the end), so a saved mode stays
the same mode after an update. **H-POS**, **V-POS** and **Overscan** are remembered for each video
mode separately. When the settings are on a memory card, the menu starts directly in the saved mode
instead of starting in Auto and switching. The FLICKER FILTER and 448-line modes are new and
**NOT TESTED on hardware**.

---

## Folder browsing

**Settings → Library → Start-up → Browse Folders in Game List.** Off by default.

With it on, subfolders of `CD/` and `DVD/` appear in the game list as browsable entries instead of
the loader flattening everything into one long list.

* Folder rows sort to the **top** of the list, ahead of games, and are drawn with a trailing `/`.
  Within each group, entries sort by title.
* **Select** opens a folder; the **cancel** button goes back up a level. Which face button that is
  depends on your Select button setting.
* A folder row has no info page and no per-game settings, so Square and Triangle do nothing on one.

### Supported devices only

Folder browsing works on **BDM devices** (USB, MX4SIO, iLink, exFAT HDD), **MMCE**, and **UDPFS in
Files mode**.

It does **not** apply to:

| Device | Why |
|---|---|
| APA/PFS HDD | Stores games as HDLoader partitions; there is no `CD`/`DVD` directory tree to scan |
| PS1 / VCD list | Same — the VCD view is not a directory scan |
| UDPFS block device | Block transport, not a file tree |
| SMB / ETH | **Deferred, not yet supported.** SMB paths use a different separator (`\`) from the loose-file scanners |

Turning the setting on simply has no effect on those pages.

---

## Parental lock

**Parental Lock Password**, on **Settings → System → General**. Sets a password that must be entered
before configuration can be changed. Leave it blank to disable the lock.

### What it actually gates

The parental lock guards **configuration and destructive actions globally**, and can also lock
individual PS2 games from launching when per-game **Parental Lock** is turned on in **Game Settings**
(see [PARENTAL-LOCK.md](PARENTAL-LOCK.md)). Behind the password:

* **Settings**, and the per-game / per-app settings screens (Triangle on a title)
* **Rename**, **Delete**, and **Manage Hidden Games**
* **Check for Updates**, **Date and Time**, **File Manager**, and **Start NBD Server**
* Launching any PS2 game with per-game **Parental Lock** enabled

> Unlocked games remain playable without a password; enable **Parental Lock** on each game you want to gate.

### Setting, using and clearing it

**To set one**, enter a password and save. **To remove one**, clear the field and save — RiptOPL
confirms with *"Parental lock disabled."*

**Entering the correct password** unlocks for the rest of the session: RiptOPL stops asking until the
next restart, so you are not re-prompted between one settings screen and the next.

**A master override password exists** for a forgotten lock. Two things about it are worth knowing:

1. It does not grant one-time access — it **deletes the stored password and saves immediately**,
   showing *"Parental lock disabled."* After that there is no lock until you set a new one.
2. It **cannot be chosen as your own password**. Trying is rejected with *"Error - this password
   cannot be used."*

The value itself is not printed here, matching the documentation site's convention of pointing people
at the community forums for it.

---

## Background music and sound effects

**Settings → Sound.**

### Background music

**BGM is Ogg Vorbis** (`.ogg`). RiptOPL streams it rather than loading it into memory, so a long
track costs no extra RAM.

#### Per-game background music

With **Background Music** enabled, RiptOPL first checks for a loose track in the selected game's
source `ART/` folder:

`<source-prefix>ART/<startup-key>_BGM.ogg`

For example, with a source prefix of `mass0:/` and a startup key of `SLUS_203.12`, the full
path is `mass0:/ART/SLUS_203.12_BGM.ogg`.

The key is the exact source startup/name key RiptOPL gets for the selected row, not the displayed
CFG title. PS2 games normally use their startup ID. PS1 VCD/Ember games use the source's VCD name
key rather than the disc serial, even when PS1 cover art is configured to use disc IDs. Use the
`_BGM.ogg` suffix and extension exactly as shown, especially on case-sensitive sources.

Place the track as a standalone file in the source's `ART/` folder. Per-game BGM does not read
`.ogg` entries from `ART/art.tar`; that archive is for artwork images. Where a source exposes an
alternate ART root, such as an NFS Ember export, RiptOPL checks that root as a fallback. Favorites,
Apps and HTTP lists do not have a per-game ART path and use theme music instead.

RiptOPL waits until the selected game has stayed highlighted for at least 45 GUI frames (about 0.75
seconds at 60 fps) before switching, so scrolling does not restart the music on every row. The
existence check and the switch run on the I/O worker, so the menu keeps drawing.

The music follows the game artwork: **Cover Art** must be on and the active theme must show game
artwork. A PS1 game's track is also picked up whenever the screen shows that game's details, as the
info page does, even with Cover Art off.

If the game has no track, or the file is not valid Ogg Vorbis, RiptOPL plays the first of these that
opens:

1. `<theme>/sound/bgm.ogg` — a disk theme's own music.
2. The **Default Theme Music** path from Settings → Sound.
3. `bgm.ogg` in RiptOPL's own folder — **the built-in `<OPL>` theme only**, in every view. On an APA
   hard disk home (`__common/OPL` or `+OPL`) the file is `THM/bgm.ogg`; on every other device it sits
   directly in the folder RiptOPL started from. A disk theme never falls through to this.

That order is why a disk theme with its own `sound/bgm.ogg` ignores your Default Theme Music setting:
when the game has no track of its own, the theme wins. To hear your own track with every game, pick a
theme that ships no music of its own and add no per-game tracks.

The track plays through the console's `audsrv`, which only has converters for some sample rates:
44.1 kHz, 48 kHz, 32 kHz, 22.05 kHz and 11.025 kHz in mono or stereo, and 24 kHz or 12 kHz in stereo
only. A file at any other rate, such as 16 kHz, plays no music at all; the menu carries on silently.
That goes for a per-game track too: nothing from the list above is played in its place. Re-encode the
file at 44.1 kHz if in doubt.

### Sound effects

**SFX are PS2 ADPCM** (`.adp`, 44.1 kHz), supplied by the theme in its `sound/` folder. There are
eight:

| File | Played when |
|---|---|
| `boot.adp` | RiptOPL starts (the Boot Sound setting) |
| `cursor.adp` | Moving the cursor |
| `confirm.adp` | Confirming |
| `cancel.adp` | Going back |
| `message.adp` | A message or dialog appears |
| `transition.adp` | Changing screen |
| `bd_connect.adp` | A block device is connected |
| `bd_disconnect.adp` | A block device is removed |

The built-in `<OPL>` theme uses effects embedded in the ELF and reads nothing from the card. A disk theme
supplying only some of the eight falls back to the built-in sound for the rest.

Sound effects, the boot sound, and background music each have their own on/off switch and their own
volume. See [THEME_ENGINE.md](THEME_ENGINE.md) for packaging audio with a theme.

---

## See also

* [CONTROLS.md](CONTROLS.md) — the button map, including menu rumble
* [THEME_ENGINE.md](THEME_ENGINE.md) — theme-supplied audio
