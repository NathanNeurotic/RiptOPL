# GSM — forced video modes

**GSM makes a game output a video mode it was never written to output.** Most PS2 games render
480i (or 576i in PAL). GSM intercepts the game's video setup and substitutes a different raster, so
the same game can come out as 480p, 720p, 1080i, or one of a range of VGA modes — useful on modern
displays and upscalers that handle interlaced signals badly or not at all.

GSM does not re-render anything. The game still draws the same picture at the same internal
resolution; GSM changes how that picture is scanned out. Expect a cleaner, more stable signal, not
extra detail.

---

## Where to set it

GSM lives in two places:

* **Per game** — Triangle on a title → **Configure GSM**.
* **Globally** — **GSM Defaults (All Games)** on *Settings → PS2 Games → Starting*. This is what every
  game with no GSM settings of its own inherits.

The per-game page's first row, **Settings Mode** (stored as `$GSMSource`), decides which of those wins:

| Settings Mode | Meaning |
|---|---|
| **Global** | Ignore this game's GSM keys entirely and follow the global defaults. Selecting it also *removes* the game's stored GSM keys. |
| **Per Game** | This game's GSM settings apply, as a complete set. |
| **Per Game + Global** | Per-key inheritance: any GSM value this game sets is used, and anything it leaves unset falls through to the global default. |

**Per Game + Global** is the option to reach for when you want one game to differ from your global
setup in a single respect — a different video mode, say — while still tracking your global choices
for everything else.

---

## The options

| Option | What it does |
|---|---|
| **GSM Selector** | The on/off switch. With it off, the rows below are greyed out and GSM does nothing. |
| **Forced custom display mode** | The video mode to output. See the list below. |
| **H-POS** | Horizontal position offset, −100 to +100. Shifts the picture left/right. |
| **V-POS** | Vertical position offset, −100 to +100. Shifts the picture up/down. |
| **Emulate FIELD Flipping** | Compatibility fix for games that shake, tear, or judder under a progressive mode. Try this first when a game looks wrong *after* GSM is applied. |
| **Automatic pixel perfect** | For PS2-to-HDMI converters, in the NTSC and PAL modes only: a narrower game is centred instead of widened. See [Pixel perfect](#pixel-perfect-for-ps2-to-hdmi-converters). |
| **Manual pixel perfect** | The same with your own numbers, which are the four rows below it. Hidden while Automatic is on. |

On the per-game page the mode list ends with **Default**, which means "follow the global setting".
Picking it removes the key rather than storing a value, so the game genuinely tracks the global from
then on. That entry does not appear on the global page, where it would be meaningless.

### Available modes

Modes 0–5 are the standard console rasters; the rest are forced progressive, HDTV, or VGA modes.

| # | Mode | | # | Mode |
|---|---|---|---|---|
| 0 | NTSC | | 15 | VGA 640x480p @75Hz |
| 1 | NTSC Non Interlaced | | 16 | VGA 640x480p @85Hz |
| 2 | PAL | | 17 | VGA 640x960i @60Hz |
| 3 | PAL Non Interlaced | | 18 | VGA 800x600p @56Hz |
| 4 | PAL @60Hz | | 19 | VGA 800x600p @60Hz |
| 5 | PAL @60Hz Non Interlaced | | 20 | VGA 800x600p @72Hz |
| 6 | PS1 NTSC (HDTV 480p @60Hz) | | 21 | VGA 800x600p @75Hz |
| 7 | PS1 PAL (HDTV 576p @50Hz) | | 22 | VGA 800x600p @85Hz |
| 8 | HDTV 480p @60Hz | | 23 | VGA 1024x768p @60Hz |
| 9 | HDTV 576p @50Hz | | 24 | VGA 1024x768p @70Hz |
| 10 | HDTV 720p @60Hz | | 25 | VGA 1024x768p @75Hz |
| 11 | HDTV 1080i @60Hz | | 26 | VGA 1024x768p @85Hz |
| 12 | HDTV 1080i @60Hz Non Interlaced | | 27 | VGA 1280x1024p @60Hz |
| 13 | VGA 640x480p @60Hz | | 28 | VGA 1280x1024p @75Hz |
| 14 | VGA 640x480p @72Hz | | 29 | HDTV 1080p @60Hz (EXPERIMENTAL) |
| | | | 30 | HDTV 1080p @60Hz 4:3 (EXPERIMENTAL) |

**HDTV 480p @60Hz** (8) is the safe starting point on almost any modern display. **720p** (10) and
**1080i** (11) are the next most widely accepted. The VGA modes need a display fed over VGA or a
component/VGA-capable path; a plain HDMI adapter will usually not sync them.

---

## Pixel perfect, for PS2-to-HDMI converters

A game's pixel lasts a whole number of video clocks (VCK). In NTSC and PAL a game that is 640 pixels wide
gets 4 per pixel. GSM widens a narrower game to fill the same line, so a 512-pixel game gets 5. A
PS2-to-HDMI converter that takes one sample every 4 clocks then shows every fourth pixel of that game
twice, and the picture looks uneven.

**Automatic pixel perfect** keeps the 4 clocks for every game and puts the picture in the middle. A
512-pixel game gets narrower, with wider black borders, and each of its pixels comes out once. It follows
a game that changes its width while it runs. A game wider than 640 pixels is left as it is. A 320-pixel
game is better off without it: GSM gives it 8 per pixel, which is even already, and Automatic would make
its picture half as wide.

**Manual pixel perfect** does the same with numbers you can change. Turn Automatic off to see its rows:

| Row | Key | What it is |
|---|---|---|
| **Game Internal Width** | `$GSMWidth` | How many pixels wide the game draws, often 512 or 640. Changing it, or the video mode, fills in the three numbers below. Cancel brings yours back. |
| **VCK** | `$GSMVck` | Video clocks per pixel, 1 to 16. |
| **DW** | `$GSMDw` | Width of the picture in clocks: width × VCK − 1, at most 4095. |
| **DX** | `$GSMDx` | Where the picture starts, in clocks. A smaller number moves it to the left. |

A 0 in VCK, DW or DX leaves that one to GSM. The numbers for the usual widths (VCK / DW / DX):

| Game width | NTSC and PAL @60Hz (modes 0, 1, 4, 5) | PAL (modes 2, 3) |
|---|---|---|
| 512 | 4 / 2047 / 880 | 4 / 2047 / 900 |
| 640 | 4 / 2559 / 624 | 4 / 2559 / 644 |

Both options are off unless you turn them on, and both work in modes 0 to 5 only. In the other modes
their rows are greyed out and do nothing.

They come from official OPL ([pull request 1800](https://github.com/ps2homebrew/Open-PS2-Loader/pull/1800),
LeonardoDaLuz), whose author tried them on a PS2 in NTSC. They also move the picture 76 clocks (19 pixels of
a 640-pixel game) to the left, because the author's converter showed it centred there. If yours does not,
move it with **H-POS**. RiptOPL's own version of the code is host-tested; it has not run on a console yet.

---

## 1080p is experimental, and asks three times

Mode 29, **HDTV 1080p @60Hz (EXPERIMENTAL)**, is compiled into every shipped build. It is a
GSM-synthetic progressive raster — not a mode the PS2 hardware natively produces — and while it has
passed real-hardware testing, it is non-standard enough that some displays will not sync it at all.

Because a display that cannot sync leaves you with a black screen and no way to undo the choice from
the console, selecting 1080p **with GSM enabled** triggers a three-step confirmation before it is
written to disk. Decline at any of the three steps and the GSM switch and mode picker go back to what
the page opened with. The question is only asked when you pick a 1080p mode: a game that follows a
global already set to 1080p is not asked again when you save its other settings.

The same gate applies on the global page, which carries the wider blast radius of the two: it is what
every game without its own GSM settings inherits.

### 1080p 4:3

Mode 30, **HDTV 1080p @60Hz 4:3 (EXPERIMENTAL)**, is the same 1080p signal with the picture held to
a 1536-wide window in the middle of the 1920-wide frame, so 4:3 games get black bars at the sides
instead of being stretched to 16:9. It asks for the same three confirmations as mode 29.

The GS can only scale a game's picture by whole numbers, so the result depends on how wide the game
draws. A 640-wide game (most of them) is doubled to 1280 pixels, which is slightly narrower than true
4:3 (1440). A 512-wide game is tripled to 1536, which is slightly wider. Mode 29 triples a 640-wide
game to the full 1920, which is the stretch this mode avoids. Widescreen games should stay on mode 29.

### Widescreen cheats instead of bars

A 4:3 game can also fill a 16:9 picture with a widescreen cheat: a code that widens the game's own
field of view. The community pack for this is
[PS2-Widescreen/OPL-Widescreen-Cheats](https://github.com/PS2-Widescreen/OPL-Widescreen-Cheats)
(maintained by El_isra; its README says it is no longer maintained). RiptOPL reads the pack as it
is, with no conversion and nothing to install but the files:

1. Download the pack from that repository's **Latest** release and put its `CHT/` folder where your
   `ART/` and `CFG/` folders are: the root of a USB, MX4SIO, MMCE or SMB device, or the OPL data
   partition on an HDD. A `CHT/cht.tar` of the same files also works.
2. On any game, open **Cheat Settings**, set **Settings Mode** to Global, **PS2RD Cheat Engine** to
   On and **PS2RD Cheat Engine Mode** to **Auto Select Cheats**. Every game without its own cheat
   settings then loads its file when it has one, and launches normally when it has none.
3. If you use GSM 1080p, give these games mode 29, not mode 30: the cheat already makes the picture
   16:9, and mode 30 would add bars to it.

Things to know:

* Auto Select runs every cheat in the file. Almost every file holds only the master code and the
  widescreen code, but a few hold more (Midnight Club 3: Dub Edition `SLUS_213.55` also has a
  "Max Cash" cheat). To pick on one of those titles, set its own **Settings Mode** to Per Game
  first, then **PS2RD Cheat Engine** to On and **Select Game Cheats**; changing the mode while on
  Global changes it for every game.
* The cheat engine holds 250 codes at once. Two files in the pack have more, Ratchet & Clank
  `SCES_509.16` (337) and Ratchet & Clank 3 `SCES_524.56` (374), and the codes past the limit are
  dropped, so their widescreen fix may be incomplete there.
* The engine also holds at most 5 hook codes (the `9xxxxxxx` lines of a master code) and stops
  reading the list at the sixth. Sega Classics Collection `SLUS_210.09` has 9 in its master code,
  so with the in-game menu off (the default) none of its widescreen codes run, and picking cheats
  cannot help because all 9 are in that one entry. With the in-game menu on, RiptOPL keeps the
  first 5 hooks and adds the codes, so they may run, but with 4 hooks missing; that case is not
  tested. Either way, the reliable choice for this title is mode 30: set its own cheat
  **Settings Mode** to Per Game with **PS2RD Cheat Engine** Off, then use mode 30.
* Widescreen cheats change how the game draws, and some games misbehave with them: the 1080p 4:3
  report (issue #80) names Persona 3 FES battle animations. For such a game, set its own cheat
  **Settings Mode** to Per Game with **PS2RD Cheat Engine** Off, and use mode 30 above instead:
  mode 30 alone does not turn the cheat off.
* The pack has no licence file, so RiptOPL links to it rather than shipping it.

---

## When a game loses the picture

The RiptOPL menu never uses GSM, so whatever you set, **you can always get back to the browser and
undo it**. Which setting to undo depends on where you set it.

**If you set it for one game** (Settings Mode = Per Game), only that title is affected:

1. Return to the browser — reset the console if the game has no picture at all.
2. Triangle on the affected title → **Configure GSM**.
3. Either turn **GSM Selector** off, or pick a more conservative mode (480p, or the game's native
   NTSC/PAL).

**If you set it globally**, every game that has no GSM settings of its own inherits it — so they can
all lose the picture at once. That is the wider blast radius the 1080p confirmation warns about:

1. Return to the browser.
2. *Settings → PS2 Games → Starting → **GSM Defaults (All Games)***.
3. Turn **GSM Selector** off there, or pick a conservative mode, and save.

A game whose Settings Mode is **Per Game** keeps its own settings and is unaffected by the global one,
so fixing the global default will not repair a title you broke individually — check both if only
some games are affected.

If the **menu itself** has no picture, that is not GSM — that is the global video mode setting. Hold
**Triangle + Cross while RiptOPL boots** to force the menu to 480p progressive, or **Triangle +
Circle** to force Auto (interlaced) on a TV that can't take 480p. See [CONTROLS.md](CONTROLS.md).

### The game runs but looks wrong

**Shaking, tearing, or juddering under a progressive mode** — turn on **Emulate FIELD Flipping**.
This is what it exists for.

**Picture off-centre** — adjust **H-POS** and **V-POS**.

**Uneven columns through a PS2-to-HDMI converter**, in an NTSC or PAL mode — turn on **Automatic pixel
perfect**.

**Some scenes fine, others broken** — a few games switch video mode mid-run (typically for FMVs).
Those tend to be poor GSM candidates; try a less aggressive mode or leave GSM off for that title.

---

## GSM and the other cores

**Neutrino** does not use OPL's GSM, pixel perfect included. It has its own forced video mode handling, and the per-game
**Neutrino GSM Compatibility** option is the equivalent field-flipping fix — "for games that shake or
tear under a forced Neutrino video mode". Set it there rather than on the GSM page when the Loader
Core is Neutrino. See [NEUTRINO.md](NEUTRINO.md).

**PS1 titles** run under POPSTARTER or Ember and do not use OPL's GSM either. Modes 6 and 7 in the
list above are named "PS1 NTSC/PAL" because of the raster they produce, not because they apply to PS1
games. See [VCD.md](VCD.md).

---

## Related settings that are not GSM

Two settings are easy to mistake for GSM options:

* **Overscan** (*Settings → Display → Screen*) trims the edges of the **RiptOPL menu**, not of games. It is a
  UI setting and is unrelated to the GSM H-POS/V-POS offsets.
* **Video Mode** (*Settings → Display → Screen*) sets the mode the **menu** runs in. GSM never affects it.

---

## Notes for builders

`ps2.yaml` defines **`GSM_1080P`** for the menu (`riptopl`) and for the in-game core (`eecore`). Every shipped
build has it, so modes 29 and 30 are always there and the list has 31 entries. Taking the define out of both
targets drops the two 1080p rows and leaves 29.

`In-game screenshots (IGS) require GSM to be enabled` — see [IGR.md](IGR.md#in-game-screenshots-igs).

| File | Role |
|---|---|
| `ee_core/src/gsm_api.c`, `gsm_engine.S`, `gsm_engine_adv.S` | The GSM engine |
| `src/core/gsm.cpp` | The table of video modes and the pixel perfect numbers |
| `src/ui/guigame.cpp` | The GSM settings page, the mode list, and the 1080p confirmation gate |
| `src/ui/dialogs.cpp` | The GSM dialog rows |

## See also

* [CONTROLS.md](CONTROLS.md) — the boot recovery combo for a menu with no picture
* [IGR.md](IGR.md) — in-game screenshots depend on GSM
* [NEUTRINO.md](NEUTRINO.md) — the alternative core's own video handling
