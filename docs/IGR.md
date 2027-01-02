# In-Game Reset (IGR)

**In-Game Reset lets you leave a running game — or power the console off — without touching the
console's own Reset button.** It is a controller shortcut that works from inside the game.

RiptOPL installs a small hook into the running game that watches the controller for a reserved
button combination. When it sees one, it tears the game down and either leaves for the PS2 browser
(or the ELF set in **IGR Path**) or shuts the console down.

---

## The button combinations

Every combination starts the same way: **hold all four shoulder buttons — L1 + L2 + R1 + R2 —** and
then, while still holding them, press the second half. For a reset a short press is enough: it comes at once,
and holding the buttons for long can keep it from working. Only with the [in-game menu](#the-in-game-menu-beta) on,
hold them until the menu shows.

| Hold | Then press | Result |
|---|---|---|
| L1 + L2 + R1 + R2 | **Start + Select** | **Reset** — quit the game; see [Where a reset takes you](#where-a-reset-takes-you) |
| L1 + L2 + R1 + R2 | **L3 + R3** | **Power off** the console |
| L1 + L2 + R1 + R2 | **Up** | **In-Game Screenshot** — see [Screenshots](#in-game-screenshots-igs) |

L3 and R3 are the analog-stick *clicks*, so the power-off combination needs a DualShock with the
analog light on.

### The console power button

The power button on the front of the console is hooked too, and does not need a controller:

| Power button | Result |
|---|---|
| Press **once** | Power off |
| Press **twice** | Reset — the same as Start + Select |

The second press has to land within **about a second** — RiptOPL waits ~50 vertical blanks after the
first press to see whether another arrives, then acts on the count. One press is counted once, however
long the console takes to clear its power-off signal.

This is the fallback worth remembering when a game has stopped responding to the pad entirely.

---

## Where a reset takes you

With the **IGR Path** setting (*Settings → System → General*) left blank, a reset exits to the **PS2
browser**, the same place the menu's own **Exit** goes. It does not come back to RiptOPL by itself.

Point IGR Path at an ELF and that ELF is booted on reset instead: another launcher, a homebrew menu,
or RiptOPL itself. To come straight back to RiptOPL, give it RiptOPL's own ELF —
`mc0:/APP_RIPTOPL/RIPTOPL.ELF` if you imported `APP_RIPTOPL.psu` to the first memory card. RiptOPL
then starts fresh. It does not restore what you had selected: **Remember Last Played Game**
(*Settings → Library → Start-up*) is a separate setting, off by default, and it is what re-selects the
last game you ran.

The ELF can live **on a memory card** (`mc0:` or `mc1:`), on a **FAT32 USB drive** (`mass:/…`), or on an **internal HDD**:

* **APA / PFS internal HDD:** `hdd0:<partition>:pfs:/<path>` (for example `hdd0:__system:pfs:/launcher/RIPTOPL.ELF` or `hdd0:+OPL:pfs:/APPS/RIPTOPL.ELF`; `hdd0:/<partition>/<path>` is also accepted).
* **exFAT / FAT32 internal HDD:** `ata0:/<path>` (for example `ata0:/APPS/APP_RIPTOPL/RIPTOPL.ELF`).

For internal HDD IGR paths, RiptOPL packs a compressed exit helper into core module storage only when `IGR Path` starts with `hdd0:` or `ata0:`. No extra IOP drivers are loaded while the game runs, and non-HDD IGR paths pay zero memory overhead. If a specific launch does not have enough free core storage below `0xD0000` (or below the In-Game Menu overlay in RetroAchievements editions), or if a RiptOPLite build omits the required internal HDD drivers, RiptOPL skips the helper and IGR falls back cleanly to the PS2 browser / HDDOSD. Compatibility Mode 6 disables IGR entirely; RiptOPL does not install IGR in that mode, so the reset combination does not start the IGR exit path.

Two Capcom collections go to the PS2 browser with every internal HDD path: **Street Fighter Alpha Anthology**
(*Street Fighter Zero: Fighters' Generation* in Japan) and **Vampire: Darkstalkers Collection**. They hang
unless a certain place in memory stays empty, and the exit helper would lie on it. A path on a memory card or a
USB drive works with them.

For **USB** (`mass:/…`), after a reset the console can only reach USB through `USBD.IRX` and `USBHDFSD.IRX` in the memory
card's `SYS-CONF` folder, the files FMCB installs; without them the reset drops to the PS2 browser
instead. If they are missing, RiptOPL offers to copy its own there the first time you launch a game on
the OPL core with a USB IGR Path (a Neutrino launch never uses IGR Path, so it never asks). It never replaces
files that are already there. Games started by **Auto Loading** skip the offer, because nobody is at
the menu to answer it: launch a game on the OPL core from the menu once, or copy the two files
yourself, before relying on a USB IGR Path there.

If you use MMCE cards, **IGR Bootcard Slot(s)** (*Settings → Devices → Start modes → MMCE Settings*) additionally sends a
"switch to bootcard" command to Slot 1, Slot 2, both, or neither as the reset happens, so the card is
already back on its boot image by the time the next thing loads. **Load MMCE BootCard** in the Start menu does it
without a reset.

---

## When IGR is not available

IGR is not universal. It is worth knowing the three cases where the combinations will do nothing, so
you do not spend time hunting a fault that is not there.

**Before the game opens a controller.** The hook attaches by patching the game's own
`scePadPortOpen` / `scePad2CreateSocket` call. Until the game asks for a pad, there is nothing
hooked — so IGR does not respond during very early boot logos on some titles. The console power
button still works.

**When the game is incompatible.** A few games handle input in a way the hook disturbs. Per-game
compatibility **Mode 6 — Disable IGR** turns the hook off for that title. If a game misbehaves in a
way that started when you launched it through RiptOPL, this is the mode to try — at the cost of
losing IGR for that game.

Fatal Fury: Battle Archives Volume 2 (USA, `SLUS_217.23`) black-screens with the hook installed
(upstream OPL #1762), so it starts with Mode 6 already set, and so does Jak and Daxter. Clearing the mode in
the game's settings and saving brings IGR back for that game.

**Under the Neutrino core.** Official Neutrino, the one in the standard kits, has no IGR: Mode 6 is greyed out,
and the console's power or reset button is the way out of a game. The Neutrino in the RetroAchievements kit
([NULD](https://github.com/danielnuld/nuld)'s, by danielnuld) has one, and RetroAchievements editions switch it on
for every start with it. The reset and power-off combinations are the ones above or your own, and the console's
power button works as above. It restarts the console at once; **IGR Path**, the screenshot and **In-Game Menu (Beta)**
are not available, and an MMCE card stays on the game's card (**IGR Bootcard Slot(s)** is for the OPL core). Mode 6
switches it off for a game, and an `-igr=` typed in the launch arguments replaces RiptOPL's. It is left out for
physical discs, and when the start has no room left for its arguments.

That Neutrino also has a small menu of its own (`-igrmenu=`), which RiptOPL doesn't use. In kits from before RiptOPL
1.0.9, games that switch to progressive scan turn black with it ([NULD #85](https://github.com/danielnuld/nuld/issues/85)).

PS1 titles are a separate case again: they run under POPSTARTER or Ember, each of which has its own
independent IGR behaviour built into that binary. RiptOPL's hook is not involved. See
[VCD.md](VCD.md).

---

## In-Game Screenshots (IGS)

The **L1+L2+R1+R2 + Up** combination captures the current frame to a bitmap on **memory card slot 2**,
named from the game's ID with a zero-padded sequence number starting at 001 — for example
`mc1:/SLUS_012.34_GS(001).bmp`. The number increments to a maximum of 255 per game.

Two conditions gate it, and both catch people out:

1. **GSM must be enabled** for the running game. The capture is gated on the game's GSM setting, so
   with GSM off the combination does nothing at all.
2. **The build must include IGS.** The main release loader, the one most people run, does not have it, and
   the Up combination does nothing there.

You do not have to build it yourself. `RIPTOPL-VARIANTS-<version>.zip` on the release page has two loaders with
IGS: `APP_RIPTOPL-EXTRAS/RIPTOPL-EXTRAS.ELF`, and `APP_RIPTOPL-EXTRAS-DS5/RIPTOPL-EXTRAS-DS5.ELF` with DualSense
support as well. From source: `python3 tools/build_edition.py riptopl --configuration extras`.

One combination is not available: the **[RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/))** loader (`RIPTOPL-RetroAchievements-*.zip`) is
deliberately built without it, because GSM 1080p plus IGS and RA cannot both fit in
the `ram84` region — you can have achievements or in-game screenshots, not both.

---

## The in-game menu (beta)

**Settings → PS2 Games → In-game reset → In-Game Menu (Beta)**, off by default. With it on, **L1 + L2 + R1 + R2 +
Start + Select** no longer leaves the game at once: it **pauses** the game under a small panel.

| Item | What it does |
|---|---|
| **Resume** | Back to the game, exactly where it stopped. Start or the back button also resume. |
| **Cheats** | Only when the game was started with cheats on. Every cheat of the game's `.cht` file, **ON** or **OFF**; the confirm button switches one, the back button returns. Changes apply when you resume. |
| **Achievements** | [RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)) editions only. How many of the game's achievements you have unlocked and how many are left. The confirm button opens **Left To Hunt**: the locked ones one at a time, with points and how to earn each; Up and Down page through them. |
| **Screen Position** | [RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)) editions only, and only when the game runs with **GSM** on, GSM's breakpoint is on and the game has set its picture's position (otherwise the row is not listed). The confirm button starts moving the picture: the D-pad moves it (4 units across, 2 lines down per press) and you see it move at once; Square puts it back where it launched; confirm or back ends. Up to 160 units each way. The change lasts until the game ends and is **not saved**; set it for good in the game's GSM settings. |
| **Exit Game** | What the combo always did: leave for the **IGR Path** (or the PS2 browser). Press confirm twice. |
| **Power Off** | Turns the console off. Press confirm twice. |

Up and Down move; the confirm and back buttons are the ones RiptOPL's own menus use.
The console's power button still works while the menu is open: once powers off, twice exits.
In [RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)) editions the PC's reset (**RAR1**, see [RetroAchievements](RETROACHIEVEMENTS.md)) leaves the
game at once, as before, and does not open the menu.

**Cheats, live.** The game's `.cht` file is read when the game starts (*Cheats* on in the game's
settings, as before); every cheat comes along, ticked or not, and the menu turns them on and off while
you play, without a restart. Things to know:

* **OFF stops a cheat writing; it does not undo it.** A value it wrote (health, money) stays until the
  game changes it, and a cheat that patches the game's code (widescreen, "always run") stays patched
  until the game reloads that code.
* The **master code** (the `9…` hook line) is always in, ticked or not: the cheat engine can only plant
  its hook when the game starts, so a cheat that is nothing but a hook cannot be switched.
* The ticked cheats must fit the engine's 250 codes. A cheat that would not fit stays OFF and the page
  says *FULL: TURN ONE OFF FIRST*. The page lists up to 64 cheats (512 codes in all).
* *The cheat engine has not run in this game yet* means the master code's hook never matched: no cheat
  is being applied, ticked or not. Check the master code for your version of the game.
* *Not applied yet* means the engine was in the middle of applying codes when you paused; resume and
  open the menu again.

**Achievements, Left To Hunt.** [RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)) editions, *xeRAbora* mode. The menu cannot ask the PC while
the game is paused, so it shows the list as the loader last saw it: open the game's achievements in the
loader (*View achievements* in the game's menu) and the set it reads from the xeRAbora PC is also saved as
`RA/<game ID>.ach` beside the game's watch list. The next launch of that game takes it into the menu.

* Open the page again after a session to bring the list up to date. Unlocks earned since are not in it.
* No list yet: the page says *No list for this game* and how to get one. Caduceus mode, HDLoader (APA)
  games and PS1 games have no image the page can read, so they have no list either.
* Up to 8 KB of descriptions travel with the game (several hundred achievements); a set bigger than that
  shows the counts without *Left To Hunt*. Titles and descriptions are shown in capitals, wrapped to the panel.

**Screen Position** (issue 722, suggested by septo, with TnA's lead on GSM). GSM adds its X and Y offset each time the
game sets the picture's position, and most games set it once, so the menu sets it again for the game, with the
game's own last values, and GSM moves it by the new offset. Only the position: GSM's field flip and the video mode
itself stay as launched (switching modes live needs a new timing setup and can lose the signal). The standard
editions have no room left in `ee_core` for this item; it is in the editions that run the menu as `igrovl.elf`.

**Where it works.** Games on the **OPL core** only (USB, MX4SIO, iLink, exFAT and APA HDD, SMB, NFS, HTTP, MMCE,
UDPBD/UDPFS). PS1 games use POPStarter's or Ember's own. The menu draws
into the picture the game is showing, which it finds through the same GS write breakpoint GSM uses:

* When the breakpoint saw no picture (a game that flips its buffers from an interrupt handler, or one that
  turns the breakpoint off), the menu shows the game's first buffer instead and draws a smaller panel on it,
  sized to fit even a narrow picture. The background behind the panel may look wrong until you resume. The
  game's own picture comes back only when the game sets it again, which a game that flips its buffers does
  every frame. The menu sets both of the GS's two picture circuits, so a game that shows both but flips only
  one gets back only that one. The old setting cannot be read back, so a game that never sets its picture again (one that set
  it only once, from an interrupt handler or with the breakpoint off) keeps the menu's picture after you
  resume, possibly at the wrong width or colours, until you leave the game. The menu keeps a copy of what its
  panel covers in a buffer it borrows from the IOP while it is open. When there is none to spare (a game that
  uses all of the IOP's memory), the menu still opens, and after RESUME the panel's area shows what the menu
  drew there until the game draws that part of the picture again.
* A game whose picture is in a format the menu cannot draw leaves at once, as before. Nothing is lost
  compared with the menu off.
* **Known game where the menu does not open: Dirge of Cerberus.** On a console the screen blinks mint green
  three times and the combination does the plain reset back to the loader, so IGR still works there. Why the
  menu cannot draw in it is not known: test builds that also waited for VIF1 and the GIF to be at rest before
  drawing changed nothing. Other games may do the same; report them with the blink's colour (see
  [Troubleshooting](#troubleshooting)).
* **The game goes quiet while the menu is open** and its sound goes on where it stopped when you resume:
  a small IOP module (`igrmbox.irx`) turns the SPU2's volume down and holds every voice. It cannot hold a
  game that streams PCM straight to the sound cores; that stream keeps running, silently, while you are paused.
* **Resume gives back the exact picture.** The pixels under the panel are kept in IOP memory while the menu
  is open and drawn back before the game runs again, so a still screen does not keep the panel. A game
  that leaves the IOP too little free memory (up to 315 KB for a 640-wide picture) gets the old behaviour:
  the panel stays until the game draws over it. If the IOP has no room for `igrmbox.irx` itself, the
  menu still opens, but with neither the silent pause nor the exact picture.
* With *In-Game Menu* off, `igrmbox.irx` is left out of the game's module set.
* In the **[RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/))** editions `ee_core` has no room for the menu beside RA, so there the menu is a
  small program of its own, `igrovl.elf`, that the loader copies into the top 16 KB of the module area
  (0xCC000 to 0xD0000) only for a launch with *In-Game Menu* on. A game whose modules are moved elsewhere
  (`mod_storage_location_list`), or whose launch data runs past 0xCC000, gets the plain combo in those
  editions. With **Debug Colors** on, the combo blinks grey first.
* Not in the IGS (`EXTRAS`), freeze-report and EE SIO debug builds: `ee_core` has no room for both. Those
  keep the plain combo and have no *In-Game Menu* row.
* The CHEATS page needs a game whose modules sit at the usual address. The games moved elsewhere
  (`mod_storage_location_list`) get the menu without this page in editions that embed it in the EE core.
  Their cheats run as ticked before launch.

Credit for the menu, silent pause, framebuffer restore (implemented here as its own module instead of inside CDVDMAN) and Achievements with Left To Hunt belongs to **[akilluminati47](https://gitlab.com/akilluminati247)**, building on ORBIT's [Neutrino](https://github.com/ps2max32/neutrino) in-game menu (danielnuld/ps2-launcher, AFL-3.0); the Cheats page is new here. Please report games where pausing misbehaves.

---

## Troubleshooting

**Nothing happens when I press the combination.** Check, in order: the game has actually started
(past the early boot logos); the Loader Core is OPL, or the RA kit's Neutrino in an RA edition; Mode 6 is not set for this
game; the controller is in port 1, the only one watched; and — for the power-off combination specifically — it is in
analog mode, since L3 and R3 are the stick clicks. The screenshot combination uses **Up**, so it needs no analog mode.

Try the console power button as a cross-check: if that resets and the pad combination does not, the
hook is fine and the problem is in the pad half.

**The game has frozen.** Try the combination or the power button all the same, and give the reset 10 seconds: when the
game is stuck in a read from its device, the reset waits that long before it goes on without it. If nothing has
happened by then, the console's own reset button is the way out.

**Reset takes me somewhere unexpected.** Check **IGR Path** in *Settings → System → General*. A stale path
left over from an earlier setup will boot that ELF instead of exiting to the PS2 browser. A USB path that
lands in the PS2 browser anyway is missing its memory-card drivers, and an internal HDD path (`hdd0:` or
`ata0:`) that lands in the PS2 browser / HDDOSD either has a typo, lacks core storage room on that heavy
launch, is running on a RiptOPLite build that omits the required internal HDD drivers, or belongs to one of
two Capcom collections that cannot use it; see [Where a reset takes you](#where-a-reset-takes-you).

**A game works after power-on, but stays black when I start it again after a reset.** *Vampire: Darkstalkers
Collection* did this ([#434](https://github.com/NathanNeurotic/RiptOPL/issues/434)). The reset used to start the
next program in a thread of its own, and every program after it got the same thread until the console was
switched off. Some games only run when their main thread is the console's first one. RiptOPL now uses that thread
for whatever starts after a reset, and for the games and apps you start from the menu. If the console does not give
it out, the next program still starts, in the thread it got before. If a game still stays black, switch the console
off and on, and report the game's ID, its Loader Core and your IGR Path.

**The game resets on its own during play.** A game that uses all four shoulders plus Start or Select
in normal play can trigger IGR by accident. Set **Mode 6 — Disable IGR** for that title.

**In-Game Menu is on, but the combination leaves the game instead of pausing it.** The menu only opens
when it can draw into the picture the game is showing; when it cannot, the combination falls back to the
plain reset, as described above. The screen blinks the reason (three times) near the end of that reset, just
before the loader comes back. Every colour but grey shows with or without **Debug Colors**:

| Blink | Meaning |
|---|---|
| **Purple** | The game's picture is in a format or size the panel cannot use |
| **Mint green** | The first page was composed but VIF1 did not take it |
| **Yellow** | A transfer of the game's on channel 1 (VIF1) or channel 2 (GIF) did not finish while it was paused, or its MFIFO did not empty |
| **Red** | Both channels finished, but VIF1's status alone refused the menu |
| **Grey** | The menu itself was not there to run ([RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)) editions: this launch had no room for it, see *Where it works* above). Only with **Debug Colors** on, and before the reset, not at its end |

**In-Game Menu is on, the picture freezes for a moment and the game resets (yellow or red blinks).**
The game's channel 1 or 2 transfers did not finish while it was paused, or its VIF1 stayed stopped (on a VIF
code's interrupt bit, a stop or a break) or reading back, so the menu will not draw over them and the combination
does what it does with In-Game Menu off. This check is made once per press, inside the menu.
One case is treated apart: a game that sends its drawing through a MFIFO (Dirge of Cerberus does) keeps the
channel that empties it started for as long as it runs, so that channel never "finishes". It passes the check once
the MFIFO is empty. The menu then borrows channel 1 for its own lines (stopped with the DMAC suspended, the MFIFO
taken out of `D_CTRL`) and puts the channel, `D_CTRL` and the two interrupt flags it raised back as they were before
the game goes on.
Every interrupt of the game is held for the pause (its GS, VIF1, DMA completion and MFIFO-empty interrupts), so a
transfer that needs one of them to go on cannot end once the game is paused. The pause is therefore taken, with the
game still running and the combination held, on a frame at which channels 1 and 2 are stopped, after 2 seconds at most (a MFIFO's emptying channel is not waited for, the other one is);
a game that is never idle in that time is paused anyway and the check decides. Keep the combination held until the
menu shows.

Report the colour with the game's ID and the device it runs from. No blink at all means the combination
never reached the menu: the launch had In-Game Menu off (or Mode 6 set) for that game, or, in a [RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/))
edition with **Debug Colors** off, had no room for the menu.

---

## Where this lives in the source

| File | Role |
|---|---|
| `ee_core/src/padhook.c` | The hook itself: pad pattern matching, the VBLANK interrupt handler, combo dispatch, the IGR thread |
| `ee_core/include/padhook.h` | The combo constants (`IGR_COMBO_R1_L1_R2_L2`, `IGR_COMBO_START_SELECT`, `IGR_COMBO_R3_L3`, `IGR_COMBO_UP`) |
| `ee_core/include/thread1.h` | Starts the next program in the console's first thread. The menu does it through `include/sysexec.h` |
| `ee_core/src/cd_igr_rpc.c` | IOP-side reset RPC |
| `ee_core/src/igs_api.c` | Screenshot capture and BMP writing |
| `ee_core/src/igrmenu.c` | The in-game menu: finding the shown frame, drawing the panel, the pages, the pad loop |
| `ee_core/include/igrcheats.h` | The cheat list the launcher hands the menu, and how a code set is built from it |
| `ee_core/src/igrmbox.c`, `modules/iopcore/igrmbox/` | The menu's IOP mailbox: the silent pause and the pixels held under the panel |
| `ee_core/src/cheat_engine.S`, `cheat_api.c` | The cheat engine; `CheatLiveApply` swaps in the menu's code set |
| `src/core/cheatman.cpp` | `igrCheatsPack` / `set_cheats_list_live`: the launcher's side of live cheats |
| `include/iosupport.h` | `COMPAT_MODE_6` — the Disable IGR flag |

With Mode 6 off, the launcher places the 4 KiB IGR worker stack after the game
modules, the [RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)) work area and the menu's page data. It uses only
spare room below 0xD0000 or below a loaded menu overlay. When that space is full
or the modules have moved, as in Virtua Quest and Virtua Fighter Cyber
Generation, the EE core gives the worker the bottom 4 KiB of its own stack
region at startup. Its linker keeps at least 3 KiB for the main stack in that
case. The Exit ELF entry switches to the main stack before wiping module storage.
When a game quits by itself, the entry shuts down and restarts the IOP first, like the
reset: the game's drivers are still running, and with a virtual card in slot 1 `mc0:` is
that card. A physical disc has no virtual cards and skips this.

IOP-reset interception in `ee_core/src/syshook.c` ensures the IGR worker and
handler are installed whenever Mode 6 is off. In Mode 6, a tracked
[RetroAchievements](https://retroachievements.org/) ([XeRAbora](https://hacan359.github.io/xerabora/)) game gets a VBLANK handler of its own for snapshots. A retained PadOpen patch
is not proof that those kernel objects survived. The installer is idempotent;
the pad-memory scan still runs only when the patch is missing. This follows
original `dc04f59c`; migration console verification remains separate.

## See also

* [CONTROLS.md](CONTROLS.md) — the full button reference
* [NEUTRINO.md](NEUTRINO.md) — the alternative core
* [VCD.md](VCD.md) — PS1 titles and their own IGR behaviour
