# Controls reference

Every button RiptOPL responds to, in one place.

Two settings change what you read below, so check them first if the tables do not match your console:

* **Select Button** (*Settings → Controller*) swaps which face button confirms. The tables use
  **Cross = confirm, Circle = back**, which is the default everywhere except **Japanese consoles**,
  where RiptOPL starts with Circle as confirm to match the regional convention. If Circle is your
  select button, swap those two everywhere, including the Settings screens.
* **Coverflow (3), Coverflow (5), PSBBN Flow, Grid and Grid (7x2)** (*Settings → Theme & Artwork → Theme → Theme View*, or hold L3) change the navigation on
  the game list. The layouts are given below.

---

## Game list

| Button | Action |
|---|---|
| **D-pad Up / Down** | Move through the game list |
| **D-pad Left / Right** | Switch device page (USB, HDD, SMB, Apps, Favorites…). On the All Games page: go through its lists, as **L3** does |
| **Cross** | Launch the selected game *(or go up one folder level, if Circle is your select button)* |
| **Circle** | Go up one folder level *(or launch, if Circle is your select button)* |
| **Triangle** | Per-game settings for the selected title |
| **Square** | Game info page — cover, screenshots, size, disc type |
| **L1 / R1** | Back / on a whole page of the list (2 titles in Coverflow (3), 4 in Coverflow (5), 1 in PSBBN Flow); a jump past the first / last title stops on it, and the next press wraps around. When every game fits in one jump, they move one title, like the D-pad. Hold one for the [letter menu](#the-letter-menu) |
| **L2** | Jump to the first page |
| **R2** | Jump to the last page |
| **L3** | **View/Filter**. Tap to cycle this page's library filters. Supported devices offer PS2, PS1 and Mixed. All Games offers All, PS2, PS1, Apps, Favourites and Recent. Hold for half a second to switch to the next [theme view](THEME_ENGINE.md#views-multi-view-themes--this-fork) when the theme offers more than one. In that case, a tap acts on release. The **Hold for Theme** and **Tap for Filter** tips show the L3 icon when the other action is available. |
| **R3** | Star or un-star the selected title as a Favorite (also on All Games and Recent rows) |
| **Start** | Open the main menu |
| **Select** | Refresh the current device list |

### With Coverflow, PSBBN Flow or Grid selected

The flow views rotate the two navigation axes on the game list, and Grid moves by rows and columns —
**only there**. The info screen
and every menu keep the standard layout.

| Button | List view, such as `<OPL>` | Coverflow / PSBBN Flow | Grid |
|---|---|---|---|
| **Up / Down** | Move through the list | Switch device page, or go through the lists of the All Games page; Coverflow uses its left vertical device list | Move one row, keeping the column and wrapping between the first and last rows |
| **Left / Right** | Switch device page | Move through the covers | Move one cover; Left on the first column opens the device sidebar, when the theme shows one |
| **L1 / R1** | Back / on a whole page, keeping your row on screen; stops on the first / last title, then wraps | Move 2 titles in Coverflow (3), 4 in Coverflow (5), 1 in PSBBN Flow; stops on the first / last title, then wraps | Turn a whole page of covers, keeping your place on it (or the last cover, on a short last page); with no page that way, stops on the first / last cover, then wraps. When every game fits in one jump (or one page of covers), L1/R1 move one title, like the D-pad |
| **Right stick** | — | — | Hold to one side: turn the selected case over to its back cover, and back |

Coverflow shows devices in a left vertical list. **Up / Down** switches the active device immediately;
**Left / Right** stays with the covers. No focus change or Cross press is needed.

Grid uses a separate device sidebar because its covers need all four directions. **Up / Down** moves only
the device highlight. **Cross** or **Right** activates an inactive highlighted device and returns to the covers;
on the active device it only returns to the covers. **Circle** returns without activation. A theme can
drop the sidebar (`<block>_devices=0`); Up/Down then switch device page from the top and bottom rows (on All
Games they go through its lists first), and Left on the first column stays there.

Custom layouts that display one or two title rows (or hide the list) also jump 15 titles, including on the info screen. A jump stops at the first or last title if fewer than 15 remain. Press again to wrap. Multi-row lists page by their visible row count.

Every other button is unchanged, including **R3 = toggle Favorite**. While the Grid's device sidebar is open, only Up/Down, Right, Cross, Circle, START and R3 work; go back to the covers for the rest. In the sidebar, Up/Down pick a device and Right (or the confirm button) opens it, so the D-pad alone moves between the covers and the devices; the other face button goes back without changing device. With Circle set as the confirm button in Controller settings, Circle opens and Cross goes back.

### The letter menu

Hold **L1** or **R1** in a list sorted by title and a row of letters comes up: only those your titles start with, **#** for
digits and signs, **/** for folders and **\*** for the games played last. The selection runs back (L1) or on (R1) while you
hold the button, at [Letter Menu Speed](SETTINGS.md#controller). **Left / Right** stops it and moves one letter,
or runs on while held. Let go of L1 or R1, and the list jumps to the first title of that letter;
on the letter it started from, it stays where it is. A tag in front, such as the `[APP]` of an app, does not count. The list
is sorted by tag first, so the letters start again with each tag.

Turn on **Letter Menu Stays Open** under **Settings → Controller** to keep the letters on screen after releasing
L1 or R1. **L1 / R1** and **Left / Right** move one letter at a press and run on while held. Confirm jumps to the letter.
Cancel closes the menu.

It works in every view, with **Sort Games** on A to Z or Last played. In a list without that order, or with a single
letter, a held L1 or R1 keeps turning pages.

### Notes on individual buttons

**Triangle** adapts to what is selected. On a PS2 title it opens per-game settings; on a PS1 title it
opens the VCD menu, which offers **Global PS Emulation Settings** (straight to the global PS
emulation settings page, because the PS2 per-game options do not apply to PS1 games), **Ember Game Settings** on Ember
titles whose device can be written, **Rename** with **Write Operations** on, **Hide Game** / **Show Game Again** when available,
and RetroAchievements actions on POPSTARTER VCDs in RetroAchievements editions;
on an entry in Apps it opens the app menu. Folder rows have no settings screen, so Triangle does
nothing on them.

**Square** opens the info page. Folder rows have no info page. The built-in theme shows the game's ID,
such as `SLUS_213.17`, under the title. A PS1 title shows its name there until its ID has been read from
the image, and an app shows the path of its ELF. PS2, PS1 and direct HDD entries show their size on the info page (measured on demand for PS1 titles); the size field is left blank only when no size can be measured.

**R3** does nothing when both Favorites and All Games List are disabled, so it never writes silently. On the Favorites page
itself, R3 removes the selected entry. See [the Favorites docs](https://nathanneurotic.github.io/RiptOPL/favourites.html).
On the All Games page R3 stars or unstars the row in place, and on a Recent row it adds the game to
Favourites; see [Game library](GAME-LIBRARY.md).

**Start** opens the main menu, which holds **Settings**, **Launch PS2 Disc**, **Launch Disc with Neutrino**, **Random Game** (moves the cursor to a random game on this page; Cross launches it), [RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)) browser and disc actions (in [RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)) builds), **Start NBD Server** (in builds with NBD), **Manage Hidden Games** (when a writable game list is enabled), **Drive Status** (free space on every started drive, and **Save Diagnostics**; see [Launch diagnostics](LAUNCH-DIAGNOSTICS.md#drive-status-and-diagtxt)), **Load MMCE BootCard** (while the MMCE page or **Send GameID on Launch** is on: switches the cards chosen under **IGR Bootcard Slot(s)**, or both when that is off, back to their boot card), the **File Manager** (Square marks, Triangle shows the actions, L1/R1 turn pages, Circle goes up a folder; see [File Manager](FILE_MANAGER.md)), **Check for Updates** (in updater builds), **Date and Time**, **About and Credits**, **Exit**, and **Power Off**.

**Select / Refresh** is also the retry for a device page that failed to populate — a network share
that was not up when RiptOPL started, for example. A USB, MX4SIO, iLink, UDPBD or BDM HDD page whose
`CD` and `DVD` folders both fail to open says so once, naming where it looked and the error number
(for example `mass0:` and `5`). It is not retried in the background, so nothing else waits behind it;
press Select on that page to scan it again.

---

## Main menu and dialogs

Menus have two states, and the same buttons do different things in each.

**Moving around** (nothing is being edited):

| Button | Action |
|---|---|
| **Up / Down** | Move between lines |
| **Left / Right** | Move between controls |
| **Cross** | Activate the highlighted control — start editing it |
| **Circle** | Back / cancel |
| **Start** | Confirm and close (in Settings only; ignored in ordinary dialogs) |

**Editing a control** (after Cross):

| Button | Action |
|---|---|
| **Left / Right** | Cycle the value of a list or number |
| **Triangle** | Open the number pad on a numeric field (Confirm opens the keyboard on a text field) |
| **Cross** | Accept and stop editing |

This is why Left/Right sometimes moves the cursor and sometimes changes a setting: it depends on whether
a control is currently being edited.

A row that cannot be changed right now is drawn at half strength, label included, and a row whose
controls are all hidden takes no line. A page too long for the screen shows a scroll bar. The
**right stick** slides the page to look further down without moving the cursor; the D-pad or a
confirm brings the cursor back into view, and the confirm acts on its row at once. Backing out of a submenu lands on the button that
opened it. Credit: [akilluminati47](https://gitlab.com/akilluminati247).

### Settings screens

The settings screens use the configured **Select Button** setting for confirm and back. If you
change the browser's Select Button setting, the settings screens, their save prompt, and the
reboot-IOP prompt follow that choice too.

| Button | Action |
|---|---|
| **Up / Down** | On the category list: previous / next category. In the rows: previous / next row |
| **L1 / R1** | Previous / next tab of the category, keeping what you changed |
| **Configured confirm button**, or **Right** on the category list | Into the category's rows; on a row, change it |
| **Configured cancel/back button** | From the rows back to the category list, keeping what you changed; on the category list, leave Settings |
| **START** | Save Changes |

Every way off a settings screen keeps your changes, so flipping pages and backing out behave the same.
Nothing is written until you press **START** (Save Changes) or leave Settings: on leaving with unsaved changes RiptOPL asks whether to **Save**, **Exit without
saving** (the changes last until you restart, but are not saved), or **Continue editing**. A box opened from a settings screen (for example the VCD list options)
is not a screen of its own — Circle still cancels that box.

### On-screen keyboard

Opened with the confirm button from any text field.

| Button | Action |
|---|---|
| **D-pad** | Move around the key grid (Up/Down wrap; Left/Right cross into the right-hand command column) |
| **Select button** | Type the highlighted character |
| **Square** | Backspace — deletes to the left of the caret |
| **Triangle** | Insert a **space** |
| **Select** | Toggle between the two layouts (digits/lowercase/symbols and shifted symbols/uppercase) |
| **L1 / R1** | Move the caret left / right |
| **Start** | Accept and close |
| **Cancel button** | Discard and close |

Numeric fields use a separate number pad rather than this keyboard. **L1 / R1** move its caret too, and
Square or the on-screen backspace key delete to its left. The first digit normally replaces the old
value; move the caret first to edit the existing number instead. Triangle clears the field, and the
minus key toggles the leading sign when negative values are allowed.

---

## In-game

These are the default combinations inside a running game. Hold all four shoulder buttons, then press the second half. You can record your own **IGR Combo** and **IGR Power-Off Combo** (at least 3 buttons held for 3 seconds) under *Settings → PS2 Games → In-game reset*; setting a custom IGR Combo disables the default combos (and pad power-off stays off unless you set an IGR Power-Off Combo). Turning on **In-Game Menu (Beta)** in the same tab makes the reset combo pause an OPL-core game under a menu instead of leaving at once, though some games or launches without room for the menu overlay still reset immediately (see [IGR.md](IGR.md#the-in-game-menu-beta) for limits).

| Hold | Then press | Result |
|---|---|---|
| L1 + L2 + R1 + R2 | **Start + Select** | Reset — quit to the PS2 browser, or to the `IGR Path` ELF |
| L1 + L2 + R1 + R2 | **L3 + R3** | Power off the console |
| L1 + L2 + R1 + R2 | **Up** | In-game screenshot *(needs GSM on and an IGS-enabled build)* |

The console's own power button also works: **one press** powers off, **two presses** reset.

This is In-Game Reset. Under the Neutrino core it works in RetroAchievements editions only and restarts the console
(no screenshot, no `IGR Path`). It can be turned off per game
with compatibility Mode 6. Full detail, including the limitations, is in [IGR.md](IGR.md).

---

## At boot

| Hold at boot | Result |
|---|---|
| **Start** | Skip loading the config — boot with defaults |
| **Triangle + Cross** | Force the menu to 480p progressive (recovery) |
| **Triangle + Circle** | Force the menu to Auto, the region's interlaced mode (recovery) |

### Start — skip the config

Hold **Start** while RiptOPL boots and it does not read your settings file at all, starting from
built-in defaults instead. This is the recovery path for a configuration that hangs or crashes the
loader on startup.

> Your settings file is **not erased**, only ignored for this boot, and none of your saved options
> are loaded. If you change anything and save, you save the *defaults* over your old configuration.
> Do not save while booted this way if you want to keep your old settings: edit `settings_riptopl.cfg`
> on another device, or fix a bad video mode with Triangle + Cross or Triangle + Circle instead.

### Triangle + Cross — force 480p

Hold both while RiptOPL starts and it ignores the saved video mode, forcing **480p progressive**
(640×448p60) for this boot (until you save settings). This is the recovery path for a blank screen after
setting a video mode the display cannot sync.

Two things to know: it forces 480p specifically, not Auto — Auto resolves to the region-default
interlaced mode, which is exactly what some upscalers fail to sync, so it would leave you no better
off. And it affects **the RiptOPL menu only**, not games; a game that loses the picture needs its GSM
override changed instead. Your display and cable must be able to do 480p progressive (component,
VGA, or a capable HDMI adapter) for this to help.

### Triangle + Circle — force Auto (interlaced)

The recovery for the displays 480p cannot help: a TV that only takes interlaced signals, such as a
CRT on composite or S-Video. Hold both while RiptOPL starts and it forces the video mode to **Auto**,
the region's standard interlaced mode (NTSC 640×448i or PAL 640×512i), for this boot (until you save settings).
Like Triangle + Cross, it affects the RiptOPL menu only.

### Keeping a new video mode

After you change **Video Mode** in the settings, RiptOPL asks whether to keep it. To keep it, **hold**
Accept for about 2 seconds: a bar grows along the line at the bottom of the prompt, reaches its
right-hand end, and a moment later the mode is kept. A quick tap does nothing. Back, or no answer
for 10 seconds, goes back to the previous mode; the prompt counts those seconds down ("Reverting in
7 s"). The count is hidden while you hold Accept, but the 10 seconds keep running: a hold you started
always gets to finish, while letting go early after the time is up goes straight back. A mode your TV
can't show leaves you looking at a black screen, so pressing buttons blind can't keep it by accident.

---

## Rumble

RiptOPL can give a short vibration when you move the cursor, confirm, or go back. It is controlled by
**Controller Vibration in Menus** in *Settings → Controller*, and is off on a fresh install.

It needs a **DualShock in analog mode** — with the analog light off, the controller has no motors
available and the setting does nothing. Third-party pads and most adapters vary in whether they
report vibration support correctly.

This is menu rumble only, and is independent of in-game vibration, which is the game's business (or
[PADEMU](PADEMU.md)'s, when emulating a pad).

---

## See also

* [IGR.md](IGR.md) — In-Game Reset in full
* [PADEMU.md](PADEMU.md) — using a DualShock 3/4 in games
* [INTERFACE.md](INTERFACE.md) — folder browsing, parental lock, audio
* [THEME_ENGINE.md](THEME_ENGINE.md) — themes can relabel on-screen button prompts
